/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef F60_ISP_H
#define F60_ISP_H
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
struct f60_isp {
    unsigned width, height, black;
    const char *bayer;
    int awb, initialized;
    double gains[3], mean, clipped, focus;
};
/* Half-resolution RGB: one complete Bayer cell per output pixel. */
int f60_rgb(struct f60_isp *, const uint16_t *, unsigned char *);
int f60_nv12_rgb(struct f60_isp *, const uint8_t *, unsigned char *);
int f60_jpeg(const unsigned char *, unsigned, unsigned, int,
             unsigned char **, unsigned long *);
struct f60_avi;
struct f60_avi *f60_avi_open(const char *, unsigned, unsigned, unsigned);
int f60_avi_frame(struct f60_avi *, const void *, size_t);
int f60_avi_close(struct f60_avi *, double);
#endif
