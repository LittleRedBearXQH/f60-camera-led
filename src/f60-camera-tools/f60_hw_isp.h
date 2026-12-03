/* SPDX-License-Identifier: GPL-2.0-only */
/* Experimental Qogirn6pro DCAM RGB pipeline and ISP YUV output.
 * Included only in the separately compiled f60-hw-isp-probe binary.
 * This is a diagnostic baseline, not the complete original tuning stack. */
#include "sprd_isp_2v6.h"
static int f60_hw_block(int fd,unsigned block,unsigned property,void *value)
{
    struct isp_io_param p={.scene_id=PM_SCENE_PRE,.sub_block=block,
        .property=property,.property_param=value};
    int ret=ioctl(fd,SPRD_ISP_IO_CFG_PARAM,&p);
    if (ret) fprintf(stderr,"ISP block=%#x property=%u: %s\n",block,property,strerror(errno));
    return ret?-1:0;
}
static int f60_hw_isp_prepare(int fd,int front,int bars,unsigned black)
{
    /* CFA parameters translated from stock CFAI_20569.bin level 0 using
     * libcampm_isp2.7.so:_pm_cfa_convert_param ARM64 load/store offsets. */
    struct isp_dev_cfa_info_v1 cfa={.grid_thr=500,.min_grid_new=6138,.grid_gain_new=1,
        .strong_edge_thr=127,.uni_dir_intplt_thr_new=20,.cdcr_adj_factor=8,
        .smooth_area_thr=0,.readblue_high_sat_thr=280,.weight_control_bypass=1,
        .grid_dir_weight_t1=8,.grid_dir_weight_t2=8,.round_diff_03_thr=100,
        .low_lux_03_thr=100,.round_diff_12_thr=200,.low_lux_12_thr=200};
    if (front) {
        cfa.grid_thr=100;cfa.strong_edge_thr=16;cfa.smooth_area_thr=2800;
        cfa.readblue_high_sat_thr=80;cfa.round_diff_03_thr=50;cfa.low_lux_03_thr=200;
        cfa.round_diff_12_thr=100;cfa.low_lux_12_thr=300;
    }
    /* Original CCE_16407.bin normal matrix at 0x29c, signed coefficients. */
    struct isp_dev_cce_info cce={.matrix={77,150,29,(uint16_t)-43,(uint16_t)-85,128,
        128,(uint16_t)-107,(uint16_t)-21}};
    struct isp_dev_gamma_info_v1 gamma={0};
    /* Stock BLC defaults are 1024 in the normalized 14-bit pipeline: 64*16. */
    struct dcam_dev_blc_info blc={.bypass=bars,.r=black*16,.b=black*16,.gr=black*16,.gb=black*16};
    /* Linear baseline separates color-order validation from tone tuning. */
    for (unsigned i=0;i<ISP_FRGB_GAMMA_PT_NUM_V1;i++)
        gamma.gain_r[i]=gamma.gain_g[i]=gamma.gain_b[i]=i>1023?1023:i;
    return f60_hw_block(fd,DCAM_BLOCK_BLC,DCAM_PRO_BLC_BLOCK,&blc) ||
        f60_hw_block(fd,ISP_BLOCK_CFA,ISP_PRO_CFA_BLOCK,&cfa) ||
        f60_hw_block(fd,ISP_BLOCK_CCE,ISP_PRO_CCE_BLOCK,&cce) ||
        f60_hw_block(fd,ISP_BLOCK_GAMMA,ISP_PRO_GAMMA_BLOCK,&gamma) ? -1:0;
}
