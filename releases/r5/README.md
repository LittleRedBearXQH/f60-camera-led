# r5：硬件 ISP 基础彩色链路

在 r4 的 AE/AWB、后摄 AF、JPEG/MJPEG 基础上，新增 `f60-camera-isp-test`。仍复用 r3 的内核模块，目标内核为 `6.18.54-changxing60-bringup4 #56`，无需重新刷机。

当前链路：传感器 RAW → **硬件 BLC、CFA 去马赛克、CCE RGB→YUV、ISP NV12 输出** → 软件白平衡、sRGB 曲线、JPEG/MJPEG AVI。硬件 gamma 设为线性；硬件 CMC 旁路；未加载 Android HAL。

前后摄 CFA 使用各自原厂 `CFAI_20569.bin` 的 level 0，转换方式通过原厂 `libcampm_isp2.7.so` 的纯参数转换函数离线 ARM64 模拟验证；黑电平与 CCE 正常矩阵也来自原厂。文件哈希和转换结果见 `isp-parameter-provenance.json`，复现脚本为 `scripts/analyze-isp-r5.py`。这不等于已加载原厂全部调校：LSC、降噪、CCM 标定、HDR 等仍未启用。

| 功能 | 后摄 OV13B10 | 前摄 GC02M3 |
|---|---|---|
| 硬件 NV12 输出 | 1920×1080 | 1600×1200 |
| 当前 JPEG/MJPEG 输出 | 960×540 | 800×600 |
| AE | 真实曝光/增益控制 | 真实曝光/增益控制 |
| AWB | 软件灰度世界白平衡 | 软件灰度世界白平衡 |
| AF | GT9772 单次对比度搜索 | 固定焦，禁止 AF |

程序当前将 NV12 每个 2×2 单元缩为一个 RGB 像素再编码，JPEG 使用软件 libjpeg-turbo。5 fps 录制已验证。目标设为 15 fps 的压力试验，后摄实测约 6.20 fps、前摄约 6.84 fps；AVI 按实测帧率记录，不能据参数宣称已达到 15 fps。没有音频，没有 H.264/H.265。镜头方向与 r4 相同，文件保持传感器方向。

## 使用

设备工具目录为 `/root/f60-camera-r5`。先使用保留的 r3 加载脚本，再手动运行；如果模块已经加载，跳过 `load.sh`：

```sh
cd /root/f60-camera-r3
sh load.sh
cd /root/f60-camera-r5
sha256sum -c SHA256SUMS

# 后摄自动曝光、白平衡、单次自动对焦拍照
./f60-camera-isp-test --model ov13b10 --hardware --ae --awb --af --settle 30 --jpeg /tmp/rear.jpg

# 前摄固定焦拍照
./f60-camera-isp-test --model gc02m3 --hardware --ae --awb --settle 45 --jpeg /tmp/front.jpg

# 后摄录像，30 帧，目标 5 fps；AF 在录像前完成
./f60-camera-isp-test --model ov13b10 --hardware --ae --awb --af --settle 30 --video /tmp/rear.avi --frames 30 --fps 5

# 导出完整分辨率的 NV12，不能当 RAW10 解读
./f60-camera-isp-test --model ov13b10 --hardware --settle 12 --capture /tmp/rear.nv12

# 生成色条，仅验证管线颜色，不是光学成像
./f60-camera-isp-test --model ov13b10 --hardware --test-pattern --settle 12 --capture /tmp/bars.nv12

# 结束后卸载
cd /root/f60-camera-r3
sh unload.sh
```

同包 `f60-camera-test` 是 RAW 加软件彩色处理的回退工具；它的 `--capture` 导出 RAW10 LE16。两个程序的 `--capture` 格式不同，文件名应体现格式。两者都默认仅打印计划，只有明确 `--hardware` 才打开设备。不要同时运行多个相机进程。

AF 控制、曝光单位与限制沿用 [r4 说明](../r4/README.md)。AE 不延长原厂帧周期，暗光可能达到曝光/增益上限。AWB 是软件灰度世界近似，可能受单色场景影响；AF 是单次对比度搜索，未做视频连续追焦。没有 `/dev/video0`、V4L2、RTSP 或 HA 接入。

中断录制会尽量写完 AVI 索引、关闭 CSI/传感器、回停并关闭对焦马达、释放 DMA-BUF。已用 SIGINT 实测部分 AVI 可以完整解码，相机内存计数归零。正常/中断测试结束后均成功卸载相机模块。没有开机加载或常驻服务。没有改防火墙，不需要重启。

## 构建与后续

仍只在 `.156` 的现有 Docker 内构建，代理、目录与依赖沿用 r4。同步最新源码至 `/work/development/r4/tools/`，执行 `scripts/build-hw-isp-r5.sh` 对应的容器脚本即可。宏 `F60_HARDWARE_ISP_PROBE` 只用于独立的硬件 ISP 二进制。

已解决原厂 `GET_IOMMU_STATUS` 除查询外还初始化 `module->iommu_enable` 的隐藏依赖，避免 ISP 中间帧误走不受支持的物理连续内存分配。无需为此更换内核模块。

后续提升质量优先做黑电平实测、LSC/CCM、噪声与曝光控制标定；提升帧率需要优化软件编码或移植硬件 JPEG/VPU。设备树中有 JPG/VPU 节点，原厂有 `jpg.ko`/`vpu.ko`，但当前 OpenWrt 没有对应可用编码设备，不能直接加载 Android 5.4 模块。硬件编码、标准 V4L2 与网络流是独立的后续工作，未计入本次“已可用”功能。

相机试拍的私人场景、NV12、AVI、日志均保留在设备 `/root/f60-camera-r4/` 和本地被 Git 忽略的 `validation/r4/`。编译环境、原厂提取文件与 r3/r4 发布包均保留。
