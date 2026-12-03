# r4：原生彩色拍照与 MJPEG 录像

目标为 Changxing60、Linux `6.18.54-changxing60-bringup4 #56`，复用已实测的 r3 内核模块。本阶段新增用户态程序，不需要刷机。没有开机加载或常驻服务。

## 已验证功能

| 功能 | 后摄 OV13B10 | 前摄 GC02M3 |
|---|---|---|
| RAW 输入 | 1920×1080、BGGR、RAW10 LE16 | 1600×1200、RGGB、RAW10 LE16 |
| 彩色 JPEG | 960×540 | 800×600 |
| AE | 真实传感器曝光/模拟增益控制，寄存器读回 | 真实传感器曝光/总增益控制，寄存器读回 |
| AWB | 软件灰度世界白平衡 | 软件灰度世界白平衡 |
| AF | GT9772，粗搜 + 精搜，对比度评价 | 固定焦，拒绝 AF/马达控制 |
| 视频 | MJPEG AVI，无音频 | MJPEG AVI，无音频 |

这是软件彩色处理：黑电平扣除、2×2 Bayer 单元缩为一个 RGB 像素、受限平滑 AWB、sRGB 曲线、libjpeg-turbo 编码。没有接管硬件 ISP 的完整调色链；没有宣称已完成硬件降噪、镜头阴影校正、标定色彩矩阵、HDR、PDAF、H.264/H.265 或 V4L2。

黑电平默认 64，是初始估计值；色彩矩阵暂为单位矩阵。AWB 对单色场景可能偏色。前后摄空间朝向不同，当前文件保持传感器方向，未旋转。目标帧率是上限，AVI 头记录实测帧率；当前验证目标为 5 帧/秒，不承诺 1080p30。最终实测数据见 `hardware-validation.json`。

## 实机运行

先确认 r3 模块未被其他相机进程占用。首次手动加载：

```sh
cd /root/f60-camera-r3
sh load.sh
cd /root/f60-camera-r4
chmod 700 f60-camera-test

# 后摄：自动曝光、白平衡、单次对比度自动对焦后拍照
./f60-camera-test --model ov13b10 --hardware --ae --awb --af --settle 30 --jpeg /tmp/rear.jpg

# 前摄：固定焦
./f60-camera-test --model gc02m3 --hardware --ae --awb --settle 45 --jpeg /tmp/front.jpg

# 后摄录像：先完成 AF，录 30 帧，目标 5 fps，同时保存最后一张 JPEG
./f60-camera-test --model ov13b10 --hardware --ae --awb --af --settle 30 --video /tmp/rear.avi --frames 30 --fps 5 --jpeg /tmp/rear-last.jpg

# 使用已知焦点，避免每次完整搜索；数值只适合当前距离
./f60-camera-test --model ov13b10 --hardware --ae --awb --focus 352 --jpeg /tmp/manual-focus.jpg

# 操作结束，卸载本次相机模块
cd /root/f60-camera-r3
sh unload.sh
```

重复运行时不必重复 `load.sh`。程序结束会关闭传感器/CSI/DCAM、释放 DMA-BUF；使用后摄马达时回到位置 64，再按原厂流程关马达电源。按 Ctrl+C 会走同一收尾路径。不要并行打开两个相机程序。

`--gain 128` 表示 1 倍；后摄限制至 1984/128，前摄至 2048/128。曝光单位为行，后摄 mode 1 每行约 10.5 微秒、前摄约 25.578 微秒。AE 不延长原厂帧周期，暗光达到上限后不会继续提亮；不以软件拉伸冒充传感器 AE。AF 搜索时冻结 AE，避免曝光改变干扰清晰度评分。AF 是一次性搜索，视频中不会连续追焦。

输出与日志不包含对外网络服务。照片/视频默认文件权限 600。试拍文件保留在设备 `/root/f60-camera-r4/`，本地副本位于仓库内被 Git 忽略的 `validation/r4/`，没有把私人场景照片提交到 Git。

## 离线转换

```sh
./f60-camera-test --model ov13b10 --input /path/frame.raw --awb --jpeg /path/frame.jpg
./f60-camera-test --help
```

离线模式拒绝 `--hardware`、AE、AF 和录像。默认普通调用仅打印计划，不操作设备。离线输入必须正好为所选模式的 `width*height*2` 字节，不能把 CSI 打包 RAW10 直接送入。

## 构建

仅在 NAS `.156` 的现有 Docker 容器 `f60-camera-led-dev` 中构建，工作根目录仍为 `/vol1/1000/docker/temp/f60-camera-led-20261203`。主机不安装编译工具。网络代理保持 `http://192.168.14.242:7897`，APT 沿用 USTC 镜像。

将本仓库 `src/f60-camera-tools/` 同步至容器 `/work/development/r4/tools/`，将 `scripts/build-userspace-r4.sh` 同步到 `/work/development/r4/`，然后执行：

```sh
docker exec f60-camera-led-dev sh /work/development/r4/build-userspace-r4.sh
```

Debian trixie ARM64 `libjpeg62-turbo-dev`、`libjpeg62-turbo` 版本 `1:2.1.5-4` 的 deb 已保存在 `/work/development/r4/deps/`，解包到 `/work/development/r4/sysroot/`。程序静态链接 ARM64 libjpeg.a 与交叉 glibc，无需在 OpenWrt 安装 Android Bionic 或 JPEG 运行库。若重建环境，在容器内启用 arm64 架构、下载上述 deb 并用 `dpkg-deb -x` 解包到同一 sysroot；交叉工具链沿用 r3 环境。

构建脚本运行 QEMU 测试，覆盖四种 Bayer 相位、错误 RAW 布局、JPEG 和 AVI。实机视频另用容器中的 `ffprobe` 计帧、`ffmpeg -f null -` 完整解码核验。libjpeg-turbo 的许可说明随工具包保留。
