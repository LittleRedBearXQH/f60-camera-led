# 畅行 60 闪光灯与摄像头实验移植

2026-12-03 最新更新：r3 已修复取帧、前摄上电流程、未读帧 DMA-BUF 泄漏和 ISP 收尾问题。前摄 GC02M3 与后摄 OV13B10 均已实拍真实场景，四个模块可正常卸载。使用 [修正版说明](../releases/r3/README.md)，详见 [修复与验证结果](../releases/r3/修复与验证结果.md)。下面保留初次候选版的历史说明；旧版失败记录见 [首次实机测试](hwtest-20261203/实机测试结果.md)，不要继续使用旧包重复取帧。

本目录是供后续人工上机验证的候选版本。未在 192.168.14.173 安装、加载模块、刷写内核或操作摄像头/闪光灯。编译通过和离线模拟不代表硬件已点亮或已出图。

目标是 `6.18.54-changxing60-bringup4`、`#56`（2026-11-30 编译）的设备。测试前运行包内 `check-target.sh`，核对内核版本和设备导出的原始配置摘要。同名版本号不足以证明 ABI 一致；当前固件的构建记录标注了 `source_dirty=true`，所以还需要人工加载验证。

## 保留的工作环境

- 服务器：`192.168.14.156`
- 工作目录：`/vol1/1000/docker/temp/f60-camera-led-20261203`
- 容器：`f60-camera-led-dev`，x86_64 Linux 内交叉编译 ARM64
- `/work` 只挂载上述新目录；未给容器手机设备，也未使用 privileged 模式。
- 国外源码下载使用 HTTP 代理 `http://192.168.14.242:7897`；Debian 软件包使用中科大镜像。
- 保留源码、`.git`、原厂参考包、构建对象、日志和容器。不设置容器开机自启。

在服务器执行：

```sh
docker start f60-camera-led-dev
docker exec -it f60-camera-led-dev bash
```

容器内关键目录：`src/linux`、`src/board`、`src/vendor-t`、`src/camera-6.18` 为参考源码；`src/f60-camera`、`src/f60-flash`、`src/f60-camsys-pd` 为候选移植；`build/kernel` 为内核对象；`output` 为交付文件。

`scripts/prepare-build.sh` 用采集的完整配置编译基准内核，`scripts/build-modules.sh` 在完整内核成功后链接外部模块。最终源码归档和补丁是本次结果；`port_camera.py` 只是最初一轮 API 修改，后续修订已包含在最终源码/补丁中，不要用初始脚本覆盖最终源码。

## 产物用途

| 文件 | 用途 |
|---|---|
| `f60_ump9620_torch.ko` | 独立闪光灯短脉冲实验模块，默认只记录操作 |
| `f60_camsys_pd.ko` | 补充设备当前未绑定的相机电源域，管理 camera/DCAM/ISP |
| `sprd_sensor.ko` | 原厂风格的传感器控制接口与 receiver_r3p1v2 CSI |
| `sprd_flash_drv.ko` | 摄像头核心所依赖的展讯 flash 接口；不等于闪光灯芯片驱动 |
| `sprd_camera.ko` | qogirn6pro ISP2.6/DCAM 核心及原生 DMA-BUF 分配器 |
| `bin/f60-camera-test` | 静态 ARM64 原生识别/RAW 取帧工具，不加载 Android HAL |

这些是手动加载的 `.ko`，本轮不需要刷整个 OpenWrt。模块能否在当前实体机加载以及实际功能，仍由后续测试确认。不要混入安卓 5.4 的原厂 `.ko`，也不要使用强制加载参数绕过报错。

## 将来测试：先检查，再手动加载

把候选包复制到设备 `/tmp` 下的新目录并解压，在该目录执行：

```sh
sh ./check-target.sh
sha256sum -c SHA256SUMS
```

若检查不匹配，停止使用这组模块；保留当前 `uname -a`、`/proc/config.gz`，针对新内核重新编译。以下命令供你后续执行，本次没有执行。

### 闪光灯

先验证默认的无写入模式：

```sh
insmod ./modules/f60_ump9620_torch.ko
echo 1 > /sys/class/leds/f60:white:torch/brightness
dmesg | tail -80
echo 0 > /sys/class/leds/f60:white:torch/brightness
rmmod f60_ump9620_torch
```

预期出现 `trace-only mode` 和 `dry-run` 寄存器日志，此时灯不亮是正常现象。

实际短脉冲测试：

```sh
insmod ./modules/f60_ump9620_torch.ko allow_hw=1 pulse_ms=100
echo 1 > /sys/class/leds/f60:white:torch/brightness
# 模块约 100ms 后自行关闭，并尝试恢复原寄存器状态。
echo 0 > /sys/class/leds/f60:white:torch/brightness
dmesg | tail -100
rmmod f60_ump9620_torch
```

沿用原厂固定配置码 `15` 和 `31`，不是已校准的毫安值。此版不提供连续常亮、任意电流调节或快门同步高亮。原厂流程同时触及键盘灯电流汇和 RGB 控制器；需要观察实际亮的是哪个物理灯，不能仅凭设备树名称认定。

### 摄像头模块

当前检查确认 `/sys/bus/platform/devices/soc:mm:mm_domain` 未绑定驱动。若测试时它已有驱动，应先查看绑定名称，不要替换或解绑现有电源域。

```sh
readlink /sys/bus/platform/devices/soc:mm:mm_domain/driver
# 仅在此节点仍无驱动时加载候选电源域：
insmod ./modules/f60_camsys_pd.ko

# 当前设备已加载 unisoc_iommu，并且显示系统也使用它。
# 如果以后未加载，可用 modprobe unisoc-iommu 加载系统自带模块。
insmod ./modules/sprd_sensor.ko
insmod ./modules/sprd_flash_drv.ko
insmod ./modules/sprd_camera.ko

ls -l /dev/sprd_sensor /dev/sprd_image /dev/sprd_camera_heap
dmesg | tail -150
```

这里使用展讯私有字符设备接口，因此没有 `/dev/video0` 不等于候选模块失败。此版没有提供 V4L2/libcamera 适配层。若 `insmod` 报 `Unknown symbol`、`Invalid module format` 或 probe 失败，记录完整日志，先不要继续取帧。

### 识别实际传感器

原厂固件同时提供两种后摄方案，尚未确认实体机装了哪一种。先查看方案（不会打开设备）：

```sh
./bin/f60-camera-test --model ov13b10 --plan
./bin/f60-camera-test --model sc520cs --plan
./bin/f60-camera-test --model gc02m3 --plan
```

然后按需单独执行识别，每次结束都会走关闭流程：

```sh
./bin/f60-camera-test --model ov13b10 --hardware --identify
# 若 ID 不匹配，再检查另一种后摄：
./bin/f60-camera-test --model sc520cs --hardware --identify
# 前摄：
./bin/f60-camera-test --model gc02m3 --hardware --identify
```

| 型号 | 插槽 / I2C | ID 寄存器与预期值 | 默认测试模式 |
|---|---|---|---|
| OV13B10 | 后摄 0 / 0x10 | 0x300a=0x56、0x300b=0x0d、0x300c=0x43 | 1920×1080，4 lanes，1120Mbps/lane |
| SC520CS | 后摄 0 / 0x10 | 0x3107=0xee、0x3108=0x4b | 1296×972，2 lanes，900Mbps/lane |
| GC02M3 | 前摄 1 / 0x37 | 0x03f0=0x02、0x03f1=0x03 | 1600×1200，1 lane，654Mbps/lane |

只有出现 `Sensor ID matched` 才继续对应型号的初始化/取帧。识别依赖电源、时钟和 I2C 已正常，失败不能直接认定摄像头坏了。

### 尝试 RAW 取帧

以已确认的 OV13B10 为例：

```sh
./bin/f60-camera-test --model ov13b10 --hardware --capture /tmp/f60-test.raw
dmesg | tail -200
```

SC520CS、GC02M3 用相应 `--model`。默认使用模式 1，工具分配三帧和一帧完整的备用缓冲，尝试保存第三帧；设置了 20 秒信号超时，退出会尝试关闭数据流、CSI 和传感器电源。

这个 RAW 流程尚未上机验证，可能需要根据 DCAM/CSI 日志继续调整。不要把编译成功理解成已经成功拍照。

将 RAW 文件取回电脑/容器后，用包内脚本生成灰度检查图：

```sh
python3 tools/raw_to_pgm.py f60-test.raw f60-test.pgm --width 1920 --height 1080
```

SC520CS 模式 1 改为 `1296 972`；GC02M3 改为 `1600 1200`。PGM 是检查原始取帧的灰度图，不是调校完成的彩色照片。脚本会拒绝尺寸或 RAW10 数值范围不符的数据，便于发现 stride/packing 问题。

### 结束测试

先退出所有测试程序、关闭传感器和图像设备 FD，再卸载本次候选模块：

```sh
rmmod sprd_camera
rmmod sprd_flash_drv
rmmod sprd_sensor
rmmod f60_camsys_pd
```

不要卸载系统正在被 DRM 使用的 `unisoc_iommu`。若提示模块正在使用，保留日志，不要强制卸载。此轮没有添加任何开机加载配置。

## 尚未完成的部分

- 尚无实体机加载、灯光、传感器 ID、DMA/中断或出图验证。
- 原厂 Android HAL、Binder/HIDL、gralloc、ION 用户态及 ISP 算法没有完整移植为 OpenWrt 服务；原始库与 tuning 数据已保留。
- 原生工具提供的是实验 RAW 路径，尚未接入自动曝光、白平衡、自动对焦、ISP 彩色处理、JPEG、录像或 Home Assistant 摄像头。
- 安全内存、物理地址直通，以及其他分配器导入的 DMA-BUF 明确不支持；本轮只接受本模块分配器产生的缓冲。
- 闪光灯实际电流毫安数没有数据手册/硬件测量依据，不能从固定配置码直接推算。

建议后续反馈：`uname -a`、模块加载完整错误、`dmesg` 中本次测试附近日志、识别输出，以及成功时的 RAW 文件。先验证模块加载和 ID，再决定后续 ISP/图像服务工作。
