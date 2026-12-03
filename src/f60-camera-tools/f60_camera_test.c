// SPDX-License-Identifier: GPL-2.0-only
/* Experimental raw capture client. Default execution never opens a device.
 * Sensor sequences are generated from stock binaries; ISP image processing
 * and Android HAL interfaces are not used. This client matches our port UAPI.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#include <time.h>
#include <sys/stat.h>
#include <math.h>
#include "f60_isp.h"
#include <linux/dma-buf.h>
#include <linux/dma-heap.h>
#define __user
#include "sprd_sensor.h"
#include "sprd_img.h"
#ifdef F60_HARDWARE_ISP_PROBE
#include "f60_hw_isp.h"
#define HW_ISP 1
#else
#define HW_ISP 0
#endif
#define ARRAY_SIZE(a) (sizeof(a)/sizeof((a)[0]))
struct sensor_op { unsigned long command; uint32_t value, extra; };
struct sensor_mode {
    unsigned index,width,height,bps,line_ns,frame_lines;
    const struct sensor_reg_tag *regs;
    size_t nregs;
};
struct sensor_model {
    const char *name;
    unsigned slot,address,bits,lanes,bpp,phy;
    const struct sensor_op *on; size_t non;
    const struct sensor_op *off; size_t noff;
    const struct sensor_op *stream_on; size_t nstream_on;
    const struct sensor_op *stream_off; size_t nstream_off;
    const struct sensor_reg_tag *ids; size_t nids;
    const struct sensor_mode *modes; size_t nmodes;
};
#include "stock_sensor_tables.h"
static volatile sig_atomic_t interrupted;
struct options {
    const char *jpeg,*video,*input,*bayer;
    unsigned frames, fps, settle, exposure, gain, black, quality, focus;
    bool ae,awb,af,focus_set,bars;
};
static struct options opt={.frames=30,.fps=5,.black=64,.quality=90};
static void usage(const char *name)
{
    printf("Usage: %s --model ov13b10|gc02m3 [--mode 1] [options]\n"
        "  --plan                           no device access (default)\n"
        "  --hardware --identify            read sensor identity\n"
        "  --hardware --capture FILE        %s\n"
        "  --hardware --jpeg FILE           half-resolution color JPEG\n"
        "  --hardware --video FILE          MJPEG AVI, no audio\n"
        "  --frames N --fps N               video frames (1..1000), target fps (1..30)\n"
        "  --ae --awb                       sensor exposure control, software gray-world WB\n"
        "  --af | --focus 0..1023            rear GT9772 only; parks and powers off on exit\n"
        "  --exposure LINES --gain N         manual controls, gain 128 = 1x\n"
        "  --settle N --black N --quality N  warmup, black level (default 64), JPEG quality\n"
        "  --bayer bggr|rggb|grbg|gbrg       override stock Bayer order\n"
        "  --input RAW --jpeg FILE          offline conversion, no hardware\n"
        "  --test-pattern                   OV13B10 generated bars, not optical image\n",
        name,HW_ISP?"full-resolution NV12 from hardware ISP":"unpacked RAW10 in LE16");
}
static double monotime(void)
{ struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return t.tv_sec+t.tv_nsec/1e9; }
static void stop(int sig) { (void)sig; interrupted=1; }
static int command(int fd,unsigned long op,void *arg,const char *name)
{
    int ret=ioctl(fd,op,arg);
    if (ret) {
        if (ret>0) errno=EIO;
        fprintf(stderr,"%s: %s (ioctl=%#lx)\n",name,strerror(errno),op);
        return -1;
    }
    return 0;
}
static int u32(int fd,unsigned long op,uint32_t value,const char *name)
{ return command(fd,op,&value,name); }
static int reg_write(int fd,const struct sensor_model *m,unsigned addr,unsigned value)
{
    if (addr==0xfffe || addr==0xffff) { usleep(value*1000); return 0; }
    struct sensor_reg_bits_tag reg={addr,value,m->bits};
    return command(fd,SENSOR_IO_I2C_WRITE,&reg,"sensor register write");
}
static int sequence(int fd,const struct sensor_model *m,const struct sensor_op *ops,size_t count,bool finish)
{
    int first=0;
    for (size_t i=0;i<count;i++) {
        int ret;
        if (!ops[i].command) { usleep(ops[i].value); continue; }
        if (ops[i].command==SENSOR_IO_I2C_WRITE)
            ret=reg_write(fd,m,ops[i].value,ops[i].extra);
        else ret=u32(fd,ops[i].command,ops[i].value,"sensor power/stream operation");
        /* Stock GC02M3 power_on ignores this rejected DVDD request and
         * continues; confirmed by ARM64 emulation with -EINVAL injected.
         * Keep the rejected rail off, without changing voltage constraints. */
        if (ret && errno==EINVAL && !strcmp(m->name,"gc02m3") && m->slot==1 &&
            ops[i].command==SENSOR_IO_SET_DVDD && ops[i].value==7) {
            fputs("GC02M3: DVDD request rejected; continue as stock power_on, rail remains off\n",stderr);
            ret=0;
        }
        if (ret) { first=-1; if (!finish) break; }
    }
    return first;
}
static int identify(int fd,const struct sensor_model *m)
{
    for (size_t i=0;i<m->nids;i++) {
        struct sensor_reg_bits_tag reg={m->ids[i].reg_addr,0,m->bits};
        if (command(fd,SENSOR_IO_I2C_READ,&reg,"sensor identify")) return -1;
        printf("ID[%#x]=%#x expected=%#x\n",reg.reg_addr,reg.reg_value,m->ids[i].reg_value);
        if (reg.reg_value!=m->ids[i].reg_value) { errno=ENODEV; return -1; }
    }
    puts("Sensor ID matched");
    return 0;
}
static int write_table(int fd,const struct sensor_model *m,const struct sensor_mode *mode)
{
    for (size_t i=0;i<mode->nregs;i++) {
        if (interrupted) return -1;
        if (reg_write(fd,m,mode->regs[i].reg_addr,mode->regs[i].reg_value)) return -1;
    }
    return 0;
}

/* Native units exposed to users: shutter lines and gain/128 (128 = 1x).
 * Register order/scaling recovered from the original ARM64 sensor libraries.
 * No VTS extension: AE stays within the selected stock frame period. */
static int controls(int fd,const struct sensor_model *m,const struct sensor_mode *sm,
                    unsigned *exposure,unsigned *gain,bool write)
{
    unsigned er,gr,base,margin;
    if (!strcmp(m->name,"ov13b10")) { er=0x3501;gr=0x3508;base=2;margin=8; }
    else if (!strcmp(m->name,"gc02m3")) { er=0x0202;gr=0x0204;base=8;margin=16; }
    else {fputs("Exposure controls not ported for this sensor\n",stderr);return -1;}
    unsigned values[2]={0},regs[2]={er,gr};
    for (int k=0;k<2;k++) for (int i=0;i<2;i++) {
        struct sensor_reg_bits_tag r={regs[k]+i,0,m->bits};
        if (command(fd,SENSOR_IO_I2C_READ,&r,"read exposure/gain")) return -1;
        values[k]=(values[k]<<8)|(r.reg_value&255);
    }
    if (!write) { *exposure=values[0];*gain=values[1]/base;return 0; }
    if (*exposure<4) *exposure=4;
    if (*exposure>sm->frame_lines-margin) *exposure=sm->frame_lines-margin;
    unsigned maxgain=base==2?1984:2048;
    if (*gain<128) *gain=128;
    if (*gain>maxgain) *gain=maxgain;
    /* OV13B10 group hold sequence matches stock gain table. */
    if (base==2 && reg_write(fd,m,0x3208,0)) return -1;
    int bad=0;
    if (base==2) {
        bad|=reg_write(fd,m,0x3502,*exposure&255);
        bad|=reg_write(fd,m,0x3501,*exposure>>8);
        bad|=reg_write(fd,m,0x3500,0);
    } else {
        bad|=reg_write(fd,m,er,*exposure>>8);
        bad|=reg_write(fd,m,er+1,*exposure&255);
    }
    unsigned code=*gain*base;
    bad|=reg_write(fd,m,gr,code>>8);bad|=reg_write(fd,m,gr+1,code&255);
    if (base==2) {bad|=reg_write(fd,m,0x3208,0x10);bad|=reg_write(fd,m,0x3208,0xa0);}
    return bad?-1:0;
}
static int save_file(const char *path,const void *data,size_t n)
{
    FILE *f=fopen(path,"wb");if (!f) {perror(path);return -1;}
    int bad=fwrite(data,1,n,f)!=n;if (fclose(f)) bad=1;return bad?-1:0;
}
static int vcm_write(int fd,unsigned reg,unsigned value)
{
    uint8_t bytes[2]={reg,value};
    struct sensor_i2c_tag t={.i2c_data=bytes,.i2c_count=2,.slave_addr=0x0c};
    return command(fd,SENSOR_IO_GRC_I2C_WRITE,&t,"GT9772 write");
}
static int focus_position(int fd,unsigned pos)
{
    if (pos>1023) return -1;
    if (vcm_write(fd,3,(pos>>8)&3) || vcm_write(fd,4,pos&255)) return -1;
    return 0;
}
static int focus_open(int fd)
{
    /* Original libvcm_gt9772.so: entry voltage=3 (2.8V), work mode=2. */
    if (u32(fd,SENSOR_IO_SET_CAMMOT,3,"GT9772 supply")) return -1;
    usleep(5000);
    return vcm_write(fd,0xed,0xab) || vcm_write(fd,6,0x84) ||
           vcm_write(fd,7,1) || vcm_write(fd,8,0x55) ? -1 : 0;
}
static double focus_score(const uint16_t *raw,unsigned w,unsigned h)
{
    double edges=0,total=0;size_t n=0;
    /* Central half of the scene; compare the same Bayer phase. */
    for (unsigned y=h/4;y<3*h/4;y+=4) for (unsigned x=w/4;x+2<3*w/4;x+=4) {
        double a=HW_ISP?((const uint8_t *)raw)[y*w+x]:fmax(0,(double)raw[y*w+x]-opt.black);
        double b=HW_ISP?((const uint8_t *)raw)[y*w+x+2]:fmax(0,(double)raw[y*w+x+2]-opt.black);
        edges+=(a-b)*(a-b);total+=a+b;n++;
    }
    double mean=total/(2*n);
    return edges/n/fmax(1,mean*mean);
}
static const char *bayer_order(const struct sensor_model *m)
{
    /* Stock module_cfg.image_pattern: rear=2(B), front=1(R).
     * Enum verified against the published vendor header, rear also with bars. */
    return opt.bayer?opt.bayer:!strcmp(m->name,"ov13b10")?"bggr":"rggb";
}
static int process(const uint16_t *raw,const struct sensor_mode *sm,
                   struct f60_isp *isp,struct f60_avi *avi,bool last)
{
    size_t size=(size_t)(sm->width/2)*(sm->height/2)*3;
    bool render=avi || (last && opt.jpeg);
    unsigned char *rgb=render?malloc(size):NULL,*jpg=NULL;unsigned long n=0;int ret=-1;
    if (render && !rgb) goto out;
    if (HW_ISP?f60_nv12_rgb(isp,(const uint8_t *)raw,rgb):f60_rgb(isp,raw,rgb)) goto out;
    if (avi || (last && opt.jpeg)) {
        if (f60_jpeg(rgb,sm->width/2,sm->height/2,opt.quality,&jpg,&n)) goto out;
        if (avi && f60_avi_frame(avi,jpg,n)) goto out;
        if (last && opt.jpeg && save_file(opt.jpeg,jpg,n)) goto out;
    }
    ret=0;
out:free(rgb);free(jpg);return ret;
}

static int capture(int sensor,const struct sensor_model *m,const struct sensor_mode *sm,const char *path)
{
    int image=-1,heap=-1,bufs[4]={-1,-1,-1,-1},result=-1;
    void *maps[3]={MAP_FAILED,MAP_FAILED,MAP_FAILED};
    bool resources=false,csi_open=false,streaming=false;
    struct f60_avi *avi=NULL;
    struct f60_isp isp={.width=sm->width,.height=sm->height,.black=opt.black,
        .bayer=bayer_order(m),.awb=opt.awb};
    bool color=opt.jpeg||opt.video||opt.ae||opt.af;
    unsigned exposure=0,gain=0,received=0,saved=0;
    unsigned wanted=opt.video?opt.frames:1,settle=opt.settle?opt.settle:opt.ae?24:2;
    double first=0,last=0,next=0,start=monotime();
    unsigned af_pos=64,af_best=64,af_wait=0,af_count=0,af_stage=0,af_end=960;
    double af_sum=0,af_score=-1;
    bool af_done=!opt.af;
    const size_t bytes=(size_t)sm->width*sm->height*2;
    uint32_t key=CAM_IOCTL_PRIVATE_KEY,mode=DCAM_CAPTURE_MODE_MULTIPLE,off=0;
    struct sprd_img_res res={.width=sm->width,.height=sm->height,.sensor_id=m->slot};
    struct sensor_if_cfg_tag csi={.if_type=1,.phy_id=m->phy,.lane_num=m->lanes,.bps_per_lane=sm->bps,.lane_seq=0x0123};
    struct sprd_img_parm output={0};
    image=open("/dev/sprd_image",O_RDWR|O_CLOEXEC);
    if (image<0) { perror("open image device"); goto out; }
    if (command(image,SPRD_IMG_IO_SET_KEY,&key,"camera handshake") ||
        command(image,SPRD_IMG_IO_GET_DCAM_RES,&res,"camera resources")) goto out;
    resources=true;
#ifdef F60_HARDWARE_ISP_PROBE
    /* Vendor query also initializes module->iommu_enable for shared frames. */
    uint32_t iommu=0;
    if (command(image,SPRD_IMG_IO_GET_IOMMU_STATUS,&iommu,"IOMMU mode") || iommu!=1) {
        fputs("Hardware ISP requires the verified camera IOMMU path\n",stderr);goto out;
    }
#endif
    /* GET_DCAM_RES returns capture/path bit pairs, not a boolean. */
    if (res.flag!=(DCAM_RES_DCAM0_CAP|DCAM_RES_DCAM0_PATH) &&
        res.flag!=(DCAM_RES_DCAM1_CAP|DCAM_RES_DCAM1_PATH) &&
        res.flag!=(DCAM_RES_DCAM2_CAP|DCAM_RES_DCAM2_PATH)) {
        fprintf(stderr,"Unexpected camera resources: %#x\n",res.flag); goto out;
    }
    struct sprd_img_size size={.w=sm->width,.h=sm->height};
    struct sprd_img_rect rect={.w=sm->width,.h=sm->height};
    struct sprd_img_sensor_if input={.if_type=DCAM_CAP_IF_CSI2,.img_fmt=DCAM_CAP_MODE_RAWRGB,
        .img_ptn=HW_ISP?(!strcmp(m->name,"ov13b10")?2:1):0,
        .if_spec.mipi={.bits_per_pxl=m->bpp,.lane_num=m->lanes}};
    output=(struct sprd_img_parm){.scene_mode=DCAM_SCENE_MODE_PREVIEW,.need_isp_tool=HW_ISP?0:1,
        .sensor_id=m->slot,.sn_fmt=IMG_PIX_FMT_GREY,.pixel_fmt=HW_ISP?IMG_PIX_FMT_NV12:IMG_PIX_FMT_GREY,
        .crop_rect=rect,.dst_size=size};
    uint32_t channel=UINT32_MAX;
    if (command(image,SPRD_IMG_IO_SET_MODE,&mode,"capture mode") ||
        command(image,SPRD_IMG_IO_SET_SENSOR_IF,&input,"sensor interface") ||
        command(image,SPRD_IMG_IO_SET_SENSOR_SIZE,&size,"sensor size") ||
        command(image,SPRD_IMG_IO_SET_SENSOR_TRIM,&rect,"sensor crop") ||
        command(image,SPRD_IMG_IO_SET_OUTPUT_SIZE,&output,"output size") ||
        command(image,SPRD_IMG_IO_GET_CH_ID,&channel,"RAW channel")) goto out;
    output.channel_id=channel;
    struct sprd_dcam_raw_fmt format={.ch_id=channel,.sensor_raw_fmt=1,.dcam_raw_fmt=1};
    if (command(image,SPRD_IMG_IO_SET_DCAM_RAW_FMT,&format,"RAW format") ||
        command(image,SPRD_IMG_IO_CHECK_FMT,&output,"pipeline")) goto out;
#ifdef F60_HARDWARE_ISP_PROBE
    if (f60_hw_isp_prepare(image,m->slot==1,opt.bars,opt.black)) goto out;
    output.frame_addr_array[0].u=(size_t)sm->width*sm->height;
#endif
    heap=open("/dev/sprd_camera_heap",O_RDWR|O_CLOEXEC);
    if (heap<0) { perror("open camera heap"); goto out; }
    output.buffer_count=1;
    for (int i=0;i<4;i++) {
        /* Reserve allocation is a full frame, so a DMA write cannot overrun it. */
        struct dma_heap_allocation_data alloc={.len=bytes,.fd_flags=O_RDWR|O_CLOEXEC};
        if (command(heap,DMA_HEAP_IOCTL_ALLOC,&alloc,"allocate frame")) goto out;
        bufs[i]=alloc.fd;
        if (i<3) {
            maps[i]=mmap(NULL,bytes,PROT_READ|PROT_WRITE,MAP_SHARED,bufs[i],0);
            if (maps[i]==MAP_FAILED) { perror("map frame"); goto out; }
            struct dma_buf_sync fill={.flags=DMA_BUF_SYNC_START|DMA_BUF_SYNC_WRITE};
            if (command(bufs[i],DMA_BUF_IOCTL_SYNC,&fill,"begin sentinel fill")) goto out;
            memset(maps[i],0xa5,bytes);
            fill.flags=DMA_BUF_SYNC_END|DMA_BUF_SYNC_WRITE;
            if (command(bufs[i],DMA_BUF_IOCTL_SYNC,&fill,"end sentinel fill")) goto out;
        }
        output.fd_array[0]=bufs[i]; output.is_reserved_buf=i==3;
        if (command(image,SPRD_IMG_IO_SET_FRAME_ADDR,&output,"queue frame")) goto out;
    }
    output.is_reserved_buf=0;
    if (opt.ae || opt.exposure || opt.gain) {
        if (controls(sensor,m,sm,&exposure,&gain,false)) goto out;
        if (opt.exposure) exposure=opt.exposure;
        if (opt.gain) gain=opt.gain;
        if (controls(sensor,m,sm,&exposure,&gain,true)) goto out;
    }
    if (opt.video) {
        avi=f60_avi_open(opt.video,sm->width/2,sm->height/2,opt.fps);
        if (!avi) {perror(opt.video);goto out;}
    }
    if (command(sensor,SENSOR_IO_IF_CFG,&csi,"open CSI")) goto out;
    csi_open=true;
    if (command(image,SPRD_IMG_IO_STREAM_ON,&mode,"start DCAM")) goto out;
    streaming=true;
    if (sequence(sensor,m,m->stream_on,m->nstream_on,false)) goto out;
    while (saved<wanted && !interrupted) {
        struct sprd_img_read_op event={.cmd=SPRD_IMG_GET_FRM_BUFFER};
        ssize_t n=read(image,&event,sizeof(event));
        if (n!=sizeof(event) || event.evt!=IMG_TX_DONE) { fputs("No valid frame received\n",stderr); goto out; }
        if (event.parm.frame.irq_type==CAMERA_IRQ_IMG && received<3)
          printf("event irq=%u property=%u channel=%u fd=%u size=%ux%u frame=%u\n",
            event.parm.frame.irq_type,event.parm.frame.irq_property,event.parm.frame.channel_id,
            event.parm.frame.mfd,event.parm.frame.length,event.parm.frame.height,event.parm.frame.frame_id);
        /* SOF/statistics/completion notifications carry no image DMA buffer. */
        if (event.parm.frame.irq_type!=CAMERA_IRQ_IMG) continue;
        int slot=0;
        while (slot<3 && (uint32_t)bufs[slot]!=event.parm.frame.mfd) slot++;
        if (slot==3) { fputs("Unknown DMA buffer\n",stderr); goto out; }
        double now=monotime();
        bool take=received>=settle && af_done && now>=next;
        if (color || take) {
            struct dma_buf_sync sync={.flags=DMA_BUF_SYNC_START|DMA_BUF_SYNC_READ};
            if (command(bufs[slot],DMA_BUF_IOCTL_SYNC,&sync,"begin CPU read")) goto out;
            int bad=0;
            if (take && !HW_ISP) {
                const uint16_t *raw=maps[slot];unsigned max=0;
                for (size_t j=0;j<bytes/2;j++) {if (raw[j]>1023) {bad=1;break;} if (raw[j]>max) max=raw[j];}
                if (!max) bad=1;
            }
            if (take && HW_ISP) {
                const unsigned char *p=maps[slot];size_t changed=0;
                for (size_t j=0;j<(size_t)sm->width*sm->height*3/2;j++) changed+=p[j]!=0xa5;
                if (!changed) bad=1;
            }
            if (color) bad|=process(maps[slot],sm,&isp,take?avi:NULL,take && saved+1==wanted);
            if (take && path && saved+1==wanted)
                bad|=save_file(path,maps[slot],HW_ISP?(size_t)sm->width*sm->height*3/2:bytes);
            if (take && path && saved+1==wanted && !bad)
                printf("Saved %s %ux%u to %s\n",HW_ISP?"NV12":"RAW10 LE16",sm->width,sm->height,path);
            if (opt.af && !af_done && received>=settle) {
                if (!af_stage) {
                    if (focus_position(sensor,af_pos)) bad=1;
                    af_stage=1;af_wait=3;
                } else if (af_wait) af_wait--;
                else if (af_stage==3) {af_done=true;puts("AF settled");}
                else {
                    af_sum+=focus_score(maps[slot],sm->width,sm->height);af_count++;
                    if (af_count==3) {
                        double score=af_sum/af_count;
                        printf("AF position=%u score=%.6f\n",af_pos,score);
                        if (score>af_score) {af_score=score;af_best=af_pos;}
                        af_sum=0;af_count=0;
                        unsigned step=af_stage==1?64:16;
                        if (af_pos+step<=af_end) af_pos+=step;
                        else if (af_stage==1) {
                            unsigned center=af_best;
                            af_pos=center>64?center-64:0;
                            af_end=center+64<1023?center+64:1023;
                            af_score=-1;af_stage=2;
                        } else {
                            af_pos=af_best;af_stage=3;
                            printf("AF selected=%u score=%.6f (contrast search; no PDAF)\n",af_best,af_score);
                        }
                        if (focus_position(sensor,af_pos)) bad=1;
                        af_wait=3;
                    }
                }
            }
            sync.flags=DMA_BUF_SYNC_END|DMA_BUF_SYNC_READ;
            if (command(bufs[slot],DMA_BUF_IOCTL_SYNC,&sync,"end CPU read")) goto out;
            if (bad) {fputs("Frame processing/write failed\n",stderr);goto out;}
            if (opt.ae && received%3==2 && (!opt.af || received<settle)) {
                double ratio=180.0/fmax(1.0,isp.mean);
                /* Smooth highlight constraint avoids the old threshold oscillation. */
                ratio=fmin(ratio,pow(0.02/fmax(0.0001,isp.clipped),0.25));
                ratio=fmin(1.5,fmax(0.67,ratio));
                unsigned maxexp=sm->frame_lines-(!strcmp(m->name,"ov13b10")?8:16);
                if (fabs(ratio-1)>0.08) {
                    double product=(double)exposure*gain*ratio;
                    unsigned e=(unsigned)fmin(maxexp,fmax(4,product/128));
                    unsigned g=(unsigned)fmax(128,product/e);
                    unsigned limit=!strcmp(m->name,"ov13b10")?1984:2048;
                    if (g>limit) g=limit;
                    if (e!=exposure || g!=gain) {
                        if (controls(sensor,m,sm,&e,&g,true)) goto out;
                        exposure=e;gain=g;
                    }
                }
                printf("AE frame=%u mean=%.2f clip=%.4f exposure=%u gain=%u/128 AWB=%.3f,%.3f,%.3f\n",
                    received,isp.mean,isp.clipped,exposure,gain,isp.gains[0],isp.gains[1],isp.gains[2]);
            }
            if (take) {
                if (!saved) {first=now;next=now;}
                last=now;saved++;
                next=fmax(next+1.0/opt.fps,now);
            }
        }
        received++;
        if (saved<wanted) {
            output.fd_array[0]=bufs[slot];
            if (command(image,SPRD_IMG_IO_SET_FRAME_ADDR,&output,"requeue frame")) goto out;
        }
    }
    if (saved==wanted) result=0;
    if (opt.ae || opt.exposure || opt.gain) {
        unsigned actual_e=0,actual_g=0;
        if (controls(sensor,m,sm,&actual_e,&actual_g,false)) result=-1;
        else printf("Control readback: exposure=%u gain=%u/128\n",actual_e,actual_g);
    }
    printf("Capture received=%u saved=%u elapsed=%.3fs bayer=%s output=%ux%u mean=%.2f AWB=%.3f,%.3f,%.3f\n",
        received,saved,monotime()-start,isp.bayer,sm->width/2,sm->height/2,isp.mean,isp.gains[0],isp.gains[1],isp.gains[2]);
out:
    sequence(sensor,m,m->stream_off,m->nstream_off,true);
    if (streaming) command(image,SPRD_IMG_IO_STREAM_OFF,&off,"stop capture");
    if (csi_open) { csi.is_open=1; command(sensor,SENSOR_IO_IF_CFG,&csi,"close CSI"); }
    if (resources) command(image,SPRD_IMG_IO_PUT_DCAM_RES,&res,"release resources");
    if (image>=0) close(image);
    for (int i=0;i<3;i++) if (maps[i]!=MAP_FAILED) munmap(maps[i],bytes);
    for (int i=0;i<4;i++) if (bufs[i]>=0) close(bufs[i]);
    if (heap>=0) close(heap);
    if (f60_avi_close(avi,saved>1?(saved-1)/(last-first):opt.fps)) result=-1;
    return result;
}

int main(int argc,char **argv)
{
    const struct sensor_model *m=NULL;
    const char *model_name=NULL,*path=NULL;
    bool hardware=false,initialize=false,plan=false,configured=false,focus_power=false;
    bool test_pattern=false,pattern_changed=false;
    uint16_t pattern_saved=0;
    unsigned mode_index=1;
    for (int i=1;i<argc;i++) {
        if (!strcmp(argv[i],"--help")) {usage(argv[0]);return 0;}
        else if (!strcmp(argv[i],"--model") && i+1<argc) model_name=argv[++i];
        else if (!strcmp(argv[i],"--mode") && i+1<argc) mode_index=strtoul(argv[++i],NULL,0);
        else if (!strcmp(argv[i],"--hardware")) hardware=true;
        else if (!strcmp(argv[i],"--initialize")) initialize=true;
        else if (!strcmp(argv[i],"--test-pattern")) { test_pattern=true;opt.bars=true;initialize=true; }
        else if (!strcmp(argv[i],"--plan")) plan=true;
        else if (!strcmp(argv[i],"--identify")) {}
        else if (!strcmp(argv[i],"--jpeg") && i+1<argc) {opt.jpeg=argv[++i];initialize=true;}
        else if (!strcmp(argv[i],"--video") && i+1<argc) {opt.video=argv[++i];initialize=true;}
        else if (!strcmp(argv[i],"--input") && i+1<argc) opt.input=argv[++i];
        else if (!strcmp(argv[i],"--bayer") && i+1<argc) opt.bayer=argv[++i];
        else if (!strcmp(argv[i],"--frames") && i+1<argc) opt.frames=strtoul(argv[++i],NULL,0);
        else if (!strcmp(argv[i],"--fps") && i+1<argc) opt.fps=strtoul(argv[++i],NULL,0);
        else if (!strcmp(argv[i],"--settle") && i+1<argc) opt.settle=strtoul(argv[++i],NULL,0);
        else if (!strcmp(argv[i],"--black") && i+1<argc) opt.black=strtoul(argv[++i],NULL,0);
        else if (!strcmp(argv[i],"--quality") && i+1<argc) opt.quality=strtoul(argv[++i],NULL,0);
        else if (!strcmp(argv[i],"--exposure") && i+1<argc) {opt.exposure=strtoul(argv[++i],NULL,0);initialize=true;}
        else if (!strcmp(argv[i],"--gain") && i+1<argc) {opt.gain=strtoul(argv[++i],NULL,0);initialize=true;}
        else if (!strcmp(argv[i],"--ae")) {opt.ae=true;initialize=true;}
        else if (!strcmp(argv[i],"--awb")) opt.awb=true;
        else if (!strcmp(argv[i],"--af")) {opt.af=true;initialize=true;}
        else if (!strcmp(argv[i],"--focus") && i+1<argc) {opt.focus=strtoul(argv[++i],NULL,0);opt.focus_set=true;initialize=true;}
        else if (!strcmp(argv[i],"--capture") && i+1<argc) { path=argv[++i]; initialize=true; }
        else { usage(argv[0]); return 2; }
    }
    for (size_t i=0;i<ARRAY_SIZE(models);i++) if (model_name && !strcmp(model_name,models[i].name)) m=&models[i];
#ifdef F60_HARDWARE_ISP_PROBE
    if (opt.input) {
        fputs("Experimental hardware ISP executable does not accept offline RAW input\n",stderr);return 2;
    }
    puts("EXPERIMENTAL HARDWARE ISP: NV12, hardware BLC/CFA/CCE, software WB/tone/JPEG");
#endif
    if (!m) { fputs("Choose --model ov13b10, sc520cs or gc02m3\n",stderr); return 2; }
    if (test_pattern && strcmp(m->name,"ov13b10")) { fputs("Test pattern is supported only for OV13B10\n",stderr); return 2; }
    if ((opt.af||opt.focus_set) && strcmp(m->name,"ov13b10")) {fputs("This sensor is fixed focus or has no ported actuator; AF refused\n",stderr);return 2;}
    if (opt.focus>1023 || (opt.af && !(opt.jpeg||opt.video||path))) {fputs("AF needs an output; focus range 0..1023\n",stderr);return 2;}
    const struct sensor_mode *sm=NULL;
    for (size_t i=0;i<m->nmodes;i++) if (m->modes[i].index==mode_index) sm=&m->modes[i];
    if (!sm || !sm->width || !sm->height) { fputs("Unsupported mode\n",stderr); return 2; }
    const char *outputs[3]={path,opt.jpeg,opt.video};
    for (int i=0;i<3;i++) if (outputs[i]) {
        if (opt.input && !strcmp(outputs[i],opt.input)) {fputs("Input/output paths must differ\n",stderr);return 2;}
        for (int j=0;j<i;j++) if (outputs[j] && !strcmp(outputs[i],outputs[j])) {fputs("Output paths must differ\n",stderr);return 2;}
    }
    if (!opt.frames || opt.frames>1000 || !opt.fps || opt.fps>30 || opt.settle>300 || opt.black>=1023 ||
        !opt.quality || opt.quality>100 || (opt.bayer && strcmp(opt.bayer,"bggr") && strcmp(opt.bayer,"rggb") && strcmp(opt.bayer,"grbg") && strcmp(opt.bayer,"gbrg"))) {
        fputs("Invalid processing parameters\n",stderr);return 2;
    }
    umask(0077);
    if (opt.input) {
        if (hardware || opt.video || opt.ae || opt.af || opt.focus_set || !opt.jpeg) {fputs("Offline input requires --jpeg, without hardware controls/video\n",stderr);return 2;}
        size_t bytes=(size_t)sm->width*sm->height*2;uint16_t *raw=malloc(bytes);
        FILE *f=fopen(opt.input,"rb");
        if (!raw || !f) {perror(opt.input);free(raw);if (f) fclose(f);return 1;}
        int bad=fread(raw,1,bytes,f)!=bytes || fgetc(f)!=EOF;fclose(f);
        struct f60_isp isp={.width=sm->width,.height=sm->height,.black=opt.black,.bayer=bayer_order(m),.awb=opt.awb};
        if (!bad) bad=process(raw,sm,&isp,NULL,true);
        printf("Offline mean=%.3f AWB=%.3f,%.3f,%.3f bayer=%s\n",isp.mean,isp.gains[0],isp.gains[1],isp.gains[2],isp.bayer);
        free(raw);return bad?1:0;
    }
    printf("%s slot=%u I2C=%#x phy=%u lanes=%u %ux%u %uMbps/lane\n",m->name,m->slot,m->address,m->phy,m->lanes,sm->width,sm->height,sm->bps);
    if (!hardware || plan) { puts("Plan only: no devices opened, no hardware writes"); return 0; }
    struct sigaction sa={.sa_handler=stop}; sigemptyset(&sa.sa_mask);
    sigaction(SIGALRM,&sa,NULL);sigaction(SIGINT,&sa,NULL);sigaction(SIGTERM,&sa,NULL);
    alarm(40+(opt.af?90:0)+(opt.video?(opt.frames/opt.fps+1)*3:0));
    int fd=open("/dev/sprd_sensor",O_RDWR|O_CLOEXEC),ret=1;
    if (fd<0) { perror("open sensor"); return 1; }
    uint32_t key=SENSOR_IOC_PRIVATE_KEY,id=m->slot; uint16_t address=m->address;
    if (command(fd,SENSOR_IO_PRI_KEY,&key,"sensor handshake") ||
        command(fd,SENSOR_IO_SET_ID,&id,"sensor selection") ||
        command(fd,SENSOR_IO_I2C_ADDR,&address,"sensor address")) goto close_fd;
    if (sequence(fd,m,m->on,m->non,false)) goto power_off;
    if (interrupted || identify(fd,m)) goto power_off;
    if (initialize) {
        configured=true;
        for (size_t i=0;i<m->nmodes;i++) if (m->modes[i].index==0 && write_table(fd,m,&m->modes[i])) goto power_off;
        if (write_table(fd,m,sm)) goto power_off;
        puts("Stock sensor register tables applied");
    }
    if (test_pattern) {
        /* Linux drivers/media/i2c/ov13b10.c: 0x5080 bit 7 enables bars. */
        struct sensor_reg_bits_tag pattern={0x5080,0,m->bits};
        if (command(fd,SENSOR_IO_I2C_READ,&pattern,"read test pattern register")) goto power_off;
        pattern_saved=pattern.reg_value;pattern_changed=true;
        if (reg_write(fd,m,0x5080,(pattern_saved&0xf3)|0x80)) goto power_off;
        puts("OV13B10 sensor-generated color bars enabled (not an optical scene)");
    }
    if (opt.af || opt.focus_set) {
        focus_power=true;
        if (focus_open(fd) || focus_position(fd,opt.focus_set?opt.focus:64)) goto power_off;
        usleep(20000);
    }
    ret=(path || opt.jpeg || opt.video) ? (capture(fd,m,sm,path) ? 1 : 0) : 0;
power_off:
    if (configured && sequence(fd,m,m->stream_off,m->nstream_off,true)) ret=1;
    if (focus_power) {
        if (focus_position(fd,64)) ret=1;
        usleep(20000);
        if (u32(fd,SENSOR_IO_SET_CAMMOT,14,"GT9772 supply off")) ret=1;
    }
    if (pattern_changed && reg_write(fd,m,0x5080,pattern_saved)) ret=1;
    if (sequence(fd,m,m->off,m->noff,true)) ret=1;
close_fd:
    close(fd);alarm(0);
    return interrupted ? 1 : ret;
}
