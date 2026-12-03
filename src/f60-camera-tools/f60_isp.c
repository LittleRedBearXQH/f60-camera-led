/* SPDX-License-Identifier: GPL-2.0-only */
#include "f60_isp.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <setjmp.h>
#include <jpeglib.h>

static double bound(double v, double lo, double hi)
{ return v < lo ? lo : v > hi ? hi : v; }
static int phase(const char *p, unsigned c[4])
{
    if (!p || strlen(p)!=4) return -1;
    unsigned count[3]={0};
    for (int i=0;i<4;i++) {
        c[i]=p[i]=='r'?0:p[i]=='g'?1:p[i]=='b'?2:3;
        if (c[i]>2) return -1;
        count[c[i]]++;
    }
    return count[0]==1 && count[1]==2 && count[2]==1 ? 0 : -1;
}
static void white_balance(struct f60_isp *s,const double sums[3])
{
    if (!s->initialized) for (int k=0;k<3;k++) s->gains[k]=1;
    if (s->awb && sums[0]>0 && sums[1]>0 && sums[2]>0) {
        for (int k=0;k<3;k++) {
            double target=bound(sums[1]/sums[k],0.5,4.0);
            s->gains[k]=s->initialized?0.85*s->gains[k]+0.15*target:target;
        }
    }
    s->initialized=1;
}
static void make_lut(struct f60_isp *s,unsigned char lut[3][2047],unsigned white)
{
    for (int k=0;k<3;k++) for (int v=0;v<2047;v++) {
        double z=bound(v*s->gains[k]/white,0,1);
        z=z<=0.0031308?12.92*z:1.055*pow(z,1/2.4)-0.055;
        lut[k][v]=(unsigned char)lround(z*255);
    }
}
int f60_rgb(struct f60_isp *s, const uint16_t *raw, unsigned char *rgb)
{
    unsigned c[4], w=s->width, h=s->height;
    if (!w || !h || (w&1) || (h&1) || s->black>=1023 || phase(s->bayer,c)) return -1;
    double sums[3]={0}, total=0, clipped=0, focus=0;
    size_t samples=0;
    /* Exclude clipped cells and shadows from gray-world WB statistics. */
    for (unsigned y=0;y<h;y+=8) for (unsigned x=0;x<w;x+=8) {
        unsigned v[4]={raw[y*w+x],raw[y*w+x+1],raw[(y+1)*w+x],raw[(y+1)*w+x+1]};
        double cell[3]={0}; int valid=1;
        for (int k=0;k<4;k++) {
            if (v[k]>1023) return -1; /* Reject packed RAW or wrong layout. */
            double a=fmax(0,(double)v[k]-s->black);
            cell[c[k]]+=a/(c[k]==1?2:1);
            if (v[k] < s->black+12 || v[k]>980) valid=0;
        }
        total+=cell[1]; clipped+=v[0]>=1000||v[1]>=1000||v[2]>=1000||v[3]>=1000;
        samples++;
        if (valid) for (int k=0;k<3;k++) sums[k]+=cell[k];
        if (x>=8) focus+=fabs((double)raw[y*w+x]-raw[y*w+x-8]);
    }
    s->mean=total/samples; s->clipped=clipped/samples; s->focus=focus/samples;
    white_balance(s,sums);
    if (!rgb) return 0; /* Statistics only while waiting for an output frame. */
    unsigned char lut[3][2047];
    make_lut(s,lut,1023-s->black);
    for (unsigned y=0;y<h;y+=2) for (unsigned x=0;x<w;x+=2) {
        unsigned v[4]={raw[y*w+x],raw[y*w+x+1],raw[(y+1)*w+x],raw[(y+1)*w+x+1]};
        unsigned cell[3]={0};
        for (int k=0;k<4;k++) {
            if (v[k]>1023) return -1;
            cell[c[k]]+=v[k]>s->black?v[k]-s->black:0;
        }
        cell[1]=(cell[1]+1)/2;
        size_t off=((size_t)(y/2)*(w/2)+x/2)*3;
        for (int k=0;k<3;k++) rgb[off+k]=lut[k][cell[k]];
    }
    return 0;
}
static void yuv_rgb(unsigned y,int u,int v,unsigned values[3])
{
    int p[3]={(int)(y*1024)+1436*v,(int)(y*1024)-352*u-731*v,(int)(y*1024)+1815*u};
    for (int k=0;k<3;k++) {p[k]/=256;values[k]=p[k]<0?0:p[k]>1023?1023:p[k];}
}
int f60_nv12_rgb(struct f60_isp *s,const uint8_t *raw,unsigned char *rgb)
{
    unsigned w=s->width,h=s->height;
    if (!w || !h || (w&1) || (h&1)) return -1;
    const uint8_t *uv=raw+(size_t)w*h;
    double sums[3]={0},total=0,clipped=0;size_t n=0;
    for (unsigned y=0;y<h;y+=8) for (unsigned x=0;x<w;x+=8) {
        unsigned cell[3];size_t p=(size_t)(y/2)*w+x;
        yuv_rgb(raw[(size_t)y*w+x],(int)uv[p]-128,(int)uv[p+1]-128,cell);
        total+=cell[1];n++;
        if (cell[0]>=1000||cell[1]>=1000||cell[2]>=1000) clipped++;
        if (cell[0]>12 && cell[1]>12 && cell[2]>12 && cell[0]<980 && cell[1]<980 && cell[2]<980)
            for (int k=0;k<3;k++) sums[k]+=cell[k];
    }
    s->mean=total/n;s->clipped=clipped/n;
    white_balance(s,sums);if (!rgb) return 0;
    unsigned char lut[3][2047];make_lut(s,lut,1023);
    for (unsigned y=0;y<h;y+=2) for (unsigned x=0;x<w;x+=2) {
        size_t p=(size_t)y*w+x,q=(size_t)(y/2)*w+x;
        unsigned luma=(raw[p]+raw[p+1]+raw[p+w]+raw[p+w+1]+2)/4,cell[3];
        yuv_rgb(luma,(int)uv[q]-128,(int)uv[q+1]-128,cell);
        size_t dest=((size_t)(y/2)*(w/2)+x/2)*3;
        for (int k=0;k<3;k++) rgb[dest+k]=lut[k][cell[k]];
    }
    return 0;
}
struct jpeg_error { struct jpeg_error_mgr base; jmp_buf trap; };
static void jpeg_fail(j_common_ptr p)
{ longjmp(((struct jpeg_error *)p->err)->trap,1); }
int f60_jpeg(const unsigned char *rgb, unsigned w,unsigned h,int quality,
             unsigned char **out,unsigned long *bytes)
{
    struct jpeg_compress_struct j={0}; struct jpeg_error e;
    j.err=jpeg_std_error(&e.base); e.base.error_exit=jpeg_fail;
    *out=NULL; *bytes=0;
    if (setjmp(e.trap)) { jpeg_destroy_compress(&j); free(*out); *out=NULL; return -1; }
    jpeg_create_compress(&j); jpeg_mem_dest(&j,out,bytes);
    j.image_width=w;j.image_height=h;j.input_components=3;j.in_color_space=JCS_RGB;
    jpeg_set_defaults(&j);jpeg_set_quality(&j,quality,TRUE);
    jpeg_start_compress(&j,TRUE);
    while (j.next_scanline<h) {
        JSAMPROW row=(JSAMPROW)(rgb+(size_t)j.next_scanline*w*3);
        jpeg_write_scanlines(&j,&row,1);
    }
    jpeg_finish_compress(&j);jpeg_destroy_compress(&j);return 0;
}

struct f60_avi {
    FILE *f; unsigned n,cap,w,h,fps; long movi, count1,count2,rate;
    uint32_t *offset,*length; int failed;
};
static void le16(FILE *f,uint16_t v) { fputc(v&255,f);fputc(v>>8,f); }
static void le32(FILE *f,uint32_t v) { le16(f,v&65535);le16(f,v>>16); }
static void tag(FILE *f,const char *s) { fwrite(s,1,4,f); }
static void patch(FILE *f,long p,uint32_t v)
{ long here=ftell(f); fseek(f,p,SEEK_SET);le32(f,v);fseek(f,here,SEEK_SET); }
struct f60_avi *f60_avi_open(const char *path,unsigned w,unsigned h,unsigned fps)
{
    struct f60_avi *a=calloc(1,sizeof(*a)); if (!a) return NULL;
    a->f=fopen(path,"wb+"); if (!a->f) {free(a);return NULL;}
    FILE *f=a->f; a->w=w;a->h=h;a->fps=fps;
    tag(f,"RIFF");le32(f,0);tag(f,"AVI ");
    tag(f,"LIST");le32(f,192);tag(f,"hdrl");
    tag(f,"avih");le32(f,56);le32(f,1000000/fps);
    le32(f,0);le32(f,0);le32(f,0x10);a->count1=ftell(f);le32(f,0);
    le32(f,0);le32(f,1);le32(f,w*h*3);le32(f,w);le32(f,h);
    for (int i=0;i<4;i++) le32(f,0);
    tag(f,"LIST");le32(f,116);tag(f,"strl");
    tag(f,"strh");le32(f,56);tag(f,"vids");tag(f,"MJPG");
    le32(f,0);le16(f,0);le16(f,0);le32(f,0);le32(f,1000000);
    a->rate=ftell(f);le32(f,fps*1000000);le32(f,0);
    a->count2=ftell(f);le32(f,0);le32(f,w*h*3);le32(f,0xffffffff);le32(f,0);
    le16(f,0);le16(f,0);le16(f,w);le16(f,h);
    tag(f,"strf");le32(f,40);le32(f,40);le32(f,w);le32(f,h);
    le16(f,1);le16(f,24);tag(f,"MJPG");le32(f,w*h*3);
    for (int i=0;i<4;i++) le32(f,0);
    tag(f,"LIST");le32(f,0);a->movi=ftell(f);tag(f,"movi");
    return a;
}
int f60_avi_frame(struct f60_avi *a,const void *data,size_t n)
{
    if (n>64*1024*1024 || ftell(a->f)>1000000000L || a->n>=10000) return -1;
    if (a->n==a->cap) {
        unsigned cap=a->cap?a->cap*2:64;
        uint32_t *o=realloc(a->offset,cap*sizeof(*o)); if (!o) return -1;
        a->offset=o;
        uint32_t *l=realloc(a->length,cap*sizeof(*l)); if (!l) return -1;
        a->length=l;a->cap=cap;
    }
    a->offset[a->n]=ftell(a->f)-a->movi;a->length[a->n]=n;
    tag(a->f,"00dc");le32(a->f,n);fwrite(data,1,n,a->f);if (n&1) fputc(0,a->f);
    if (ferror(a->f)) {a->failed=1;return -1;} a->n++;return 0;
}
int f60_avi_close(struct f60_avi *a,double fps)
{
    if (!a) return 0;
    FILE *f=a->f;
    patch(f,a->movi-4,ftell(f)-a->movi);
    tag(f,"idx1");le32(f,a->n*16);
    for (unsigned i=0;i<a->n;i++) {
        tag(f,"00dc");le32(f,0x10);le32(f,a->offset[i]);le32(f,a->length[i]);
    }
    patch(f,4,ftell(f)-8);patch(f,a->count1,a->n);patch(f,a->count2,a->n);
    if (fps>0) {patch(f,32,(uint32_t)lround(1000000/fps));patch(f,a->rate,(uint32_t)lround(fps*1000000));}
    int bad=ferror(f)||a->failed; if (fclose(f)) bad=1;
    free(a->offset);free(a->length);free(a);return bad?-1:0;
}
