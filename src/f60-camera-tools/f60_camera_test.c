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
#include <linux/dma-buf.h>
#include <linux/dma-heap.h>
#define __user
#include "sprd_sensor.h"
#include "sprd_img.h"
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

static int capture(int sensor,const struct sensor_model *m,const struct sensor_mode *sm,const char *path)
{
    int image=-1,heap=-1,bufs[4]={-1,-1,-1,-1},result=-1;
    void *maps[3]={MAP_FAILED,MAP_FAILED,MAP_FAILED};
    bool resources=false,csi_open=false,streaming=false;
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
    /* GET_DCAM_RES returns capture/path bit pairs, not a boolean. */
    if (res.flag!=(DCAM_RES_DCAM0_CAP|DCAM_RES_DCAM0_PATH) &&
        res.flag!=(DCAM_RES_DCAM1_CAP|DCAM_RES_DCAM1_PATH) &&
        res.flag!=(DCAM_RES_DCAM2_CAP|DCAM_RES_DCAM2_PATH)) {
        fprintf(stderr,"Unexpected camera resources: %#x\n",res.flag); goto out;
    }
    struct sprd_img_size size={.w=sm->width,.h=sm->height};
    struct sprd_img_rect rect={.w=sm->width,.h=sm->height};
    struct sprd_img_sensor_if input={.if_type=DCAM_CAP_IF_CSI2,.img_fmt=DCAM_CAP_MODE_RAWRGB,
        .img_ptn=0,.if_spec.mipi={.bits_per_pxl=m->bpp,.lane_num=m->lanes}};
    output=(struct sprd_img_parm){.scene_mode=DCAM_SCENE_MODE_PREVIEW,.need_isp_tool=1,
        .sensor_id=m->slot,.sn_fmt=IMG_PIX_FMT_GREY,.pixel_fmt=IMG_PIX_FMT_GREY,.crop_rect=rect,.dst_size=size};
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
    if (command(sensor,SENSOR_IO_IF_CFG,&csi,"open CSI")) goto out;
    csi_open=true;
    if (command(image,SPRD_IMG_IO_STREAM_ON,&mode,"start DCAM")) goto out;
    streaming=true;
    if (sequence(sensor,m,m->stream_on,m->nstream_on,false)) goto out;
    for (unsigned frame=0;frame<3 && !interrupted;) {
        struct sprd_img_read_op event={.cmd=SPRD_IMG_GET_FRM_BUFFER};
        ssize_t n=read(image,&event,sizeof(event));
        if (n!=sizeof(event) || event.evt!=IMG_TX_DONE) { fputs("No valid frame received\n",stderr); goto out; }
        if (event.parm.frame.irq_type==CAMERA_IRQ_IMG || event.parm.frame.frame_id<3)
          printf("event irq=%u property=%u channel=%u fd=%u size=%ux%u frame=%u\n",
            event.parm.frame.irq_type,event.parm.frame.irq_property,event.parm.frame.channel_id,
            event.parm.frame.mfd,event.parm.frame.length,event.parm.frame.height,event.parm.frame.frame_id);
        /* SOF/statistics/completion notifications carry no image DMA buffer. */
        if (event.parm.frame.irq_type!=CAMERA_IRQ_IMG) continue;
        int slot=0;
        while (slot<3 && (uint32_t)bufs[slot]!=event.parm.frame.mfd) slot++;
        if (slot==3) { fputs("Unknown DMA buffer\n",stderr); goto out; }
        if (frame==2) {
            struct dma_buf_sync sync={.flags=DMA_BUF_SYNC_START|DMA_BUF_SYNC_READ};
            if (command(bufs[slot],DMA_BUF_IOCTL_SYNC,&sync,"begin CPU read")) goto out;
            size_t nonzero=0,changed=0;
            const unsigned char *pixels=maps[slot];
            for (size_t j=0;j<bytes;j++) { nonzero+=pixels[j]!=0; changed+=pixels[j]!=0xa5; }
            printf("DMA validation: nonzero=%zu changed_from_sentinel=%zu total=%zu\n",nonzero,changed,bytes);
            FILE *file=fopen(path,"wb");
            if (!file) { perror(path); sync.flags=DMA_BUF_SYNC_END|DMA_BUF_SYNC_READ; ioctl(bufs[slot],DMA_BUF_IOCTL_SYNC,&sync); goto out; }
            bool saved=fwrite(maps[slot],1,bytes,file)==bytes;
            if (fclose(file)) saved=false;
            sync.flags=DMA_BUF_SYNC_END|DMA_BUF_SYNC_READ;
            if (command(bufs[slot],DMA_BUF_IOCTL_SYNC,&sync,"end CPU read")) goto out;
            if (!saved) { fputs("Failed writing complete frame\n",stderr); goto out; }
            printf("Saved %zu bytes: %ux%u allocation, RAW layout needs validation (%s)\n",bytes,sm->width,sm->height,path);
            result=nonzero && changed ? 0 : -1;
            if (result) fputs("Frame is blank or DMA sentinel was not overwritten\n",stderr);
        } else {
            output.fd_array[0]=bufs[slot];
            if (command(image,SPRD_IMG_IO_SET_FRAME_ADDR,&output,"requeue frame")) goto out;
        }
        frame++;
    }
out:
    sequence(sensor,m,m->stream_off,m->nstream_off,true);
    if (streaming) command(image,SPRD_IMG_IO_STREAM_OFF,&off,"stop capture");
    if (csi_open) { csi.is_open=1; command(sensor,SENSOR_IO_IF_CFG,&csi,"close CSI"); }
    if (resources) command(image,SPRD_IMG_IO_PUT_DCAM_RES,&res,"release resources");
    if (image>=0) close(image);
    for (int i=0;i<3;i++) if (maps[i]!=MAP_FAILED) munmap(maps[i],bytes);
    for (int i=0;i<4;i++) if (bufs[i]>=0) close(bufs[i]);
    if (heap>=0) close(heap);
    return result;
}

int main(int argc,char **argv)
{
    const struct sensor_model *m=NULL;
    const char *model_name=NULL,*path=NULL;
    bool hardware=false,initialize=false,plan=false,configured=false;
    bool test_pattern=false,pattern_changed=false;
    uint16_t pattern_saved=0;
    unsigned mode_index=1;
    for (int i=1;i<argc;i++) {
        if (!strcmp(argv[i],"--model") && i+1<argc) model_name=argv[++i];
        else if (!strcmp(argv[i],"--mode") && i+1<argc) mode_index=strtoul(argv[++i],NULL,0);
        else if (!strcmp(argv[i],"--hardware")) hardware=true;
        else if (!strcmp(argv[i],"--initialize")) initialize=true;
        else if (!strcmp(argv[i],"--test-pattern")) { test_pattern=true; initialize=true; }
        else if (!strcmp(argv[i],"--plan")) plan=true;
        else if (!strcmp(argv[i],"--identify")) {}
        else if (!strcmp(argv[i],"--capture") && i+1<argc) { path=argv[++i]; initialize=true; }
        else { fprintf(stderr,"Usage: %s --model ov13b10|sc520cs|gc02m3 [--mode 1] [--plan | --hardware --identify | --hardware --initialize | --hardware --capture FILE]\n",argv[0]); return 2; }
    }
    for (size_t i=0;i<ARRAY_SIZE(models);i++) if (model_name && !strcmp(model_name,models[i].name)) m=&models[i];
    if (!m) { fputs("Choose --model ov13b10, sc520cs or gc02m3\n",stderr); return 2; }
    if (test_pattern && strcmp(m->name,"ov13b10")) { fputs("Test pattern is supported only for OV13B10\n",stderr); return 2; }
    const struct sensor_mode *sm=NULL;
    for (size_t i=0;i<m->nmodes;i++) if (m->modes[i].index==mode_index) sm=&m->modes[i];
    if (!sm || !sm->width || !sm->height) { fputs("Unsupported mode\n",stderr); return 2; }
    printf("%s slot=%u I2C=%#x phy=%u lanes=%u %ux%u %uMbps/lane\n",m->name,m->slot,m->address,m->phy,m->lanes,sm->width,sm->height,sm->bps);
    if (!hardware || plan) { puts("Plan only: no devices opened, no hardware writes"); return 0; }
    struct sigaction sa={.sa_handler=stop}; sigemptyset(&sa.sa_mask);
    sigaction(SIGALRM,&sa,NULL);sigaction(SIGINT,&sa,NULL);sigaction(SIGTERM,&sa,NULL);
    alarm(20);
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
    ret=path ? (capture(fd,m,sm,path) ? 1 : 0) : 0;
power_off:
    if (configured && sequence(fd,m,m->stream_off,m->nstream_off,true)) ret=1;
    if (pattern_changed && reg_write(fd,m,0x5080,pattern_saved)) ret=1;
    if (sequence(fd,m,m->off,m->noff,true)) ret=1;
close_fd:
    close(fd);alarm(0);
    return interrupted ? 1 : ret;
}
