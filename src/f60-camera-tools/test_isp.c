/* SPDX-License-Identifier: GPL-2.0-only */
#include "f60_isp.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
int main(int argc,char **argv)
{
    const char *patterns[]={"bggr","rggb","grbg","gbrg"};
    unsigned char rgb[12]; uint16_t raw[16];
    for (int p=0;p<4;p++) {
        for (int y=0;y<4;y++) for (int x=0;x<4;x++) {
            char c=patterns[p][(y%2)*2+x%2];
            raw[y*4+x]=c=='r'?1023:64;
        }
        struct f60_isp s={.width=4,.height=4,.black=64,.bayer=patterns[p]};
        assert(!f60_rgb(&s,raw,rgb));
        for (int i=0;i<4;i++) assert(rgb[3*i]==255 && rgb[3*i+1]==0 && rgb[3*i+2]==0);
    }
    struct f60_isp s={.width=4,.height=4,.black=64,.bayer="bggr"};
    for (int y=0;y<4;y++) for (int x=0;x<4;x++) {
        char c="bggr"[(y%2)*2+x%2];raw[y*4+x]=64+(c=='r'?200:c=='g'?400:800);
    }
    s.awb=1;assert(!f60_rgb(&s,raw,rgb));
    assert(rgb[0]==rgb[1] && rgb[1]==rgb[2]);
    raw[0]=0xa5a5;assert(f60_rgb(&s,raw,rgb)<0);
    uint8_t nv12[24];memset(nv12,100,16);memset(nv12+16,128,8);
    struct f60_isp yuv={.width=4,.height=4,.awb=1};
    assert(!f60_nv12_rgb(&yuv,nv12,rgb));assert(yuv.mean==400);
    assert(rgb[0]==rgb[1] && rgb[1]==rgb[2] && rgb[0]>160 && rgb[0]<175);
    memset(nv12,77,16);for (int i=16;i<24;i+=2) {nv12[i]=85;nv12[i+1]=255;}
    yuv.awb=0;assert(!f60_nv12_rgb(&yuv,nv12,rgb));
    assert(rgb[0]>250 && rgb[1]<30 && rgb[2]<30);
    unsigned char *jpeg=NULL;unsigned long n=0;
    assert(!f60_jpeg(rgb,2,2,90,&jpeg,&n));assert(n>100 && jpeg[0]==255 && jpeg[1]==216);
    const char *path=argc>1?argv[1]:"test.avi";
    struct f60_avi *avi=f60_avi_open(path,2,2,5);assert(avi);
    for (int i=0;i<10;i++) assert(!f60_avi_frame(avi,jpeg,n));
    assert(!f60_avi_close(avi,5));free(jpeg);
    puts("PASS: Bayer phases, RAW layout, AWB neutral balance, NV12 range/color, JPEG, AVI");
    return 0;
}
