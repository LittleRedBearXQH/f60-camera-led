# 畅行 60 相机修正版 r3 / 2026-12-03

目标内核：`6.18.54-changxing60-bringup4 #56`。仅手动加载，不修改开机配置。

实机结果：前摄 GC02M3（1600×1200）和后摄 OV13B10（1920×1080）都已经拍到可辨认的真实场景，后摄还正确读出传感器内置测试色条。后摄最初接近黑电平，用户将镜头对准明亮物体后，已拍到鼠标和桌面。两种相机均通过已知填充值覆写检查。前后摄连续测试后，DMA-BUF 和模块引用回到零，四个测试模块均可卸载。

## 使用

```sh
cd /root/f60-camera-r3
sh ./load.sh
./bin/f60-camera-test --model gc02m3 --hardware --capture /tmp/front.raw
./bin/f60-camera-test --model ov13b10 --hardware --capture /tmp/back.raw
# 可选：传感器内置色条，用来区分数字链路与镜头/曝光问题：
./bin/f60-camera-test --model ov13b10 --hardware --test-pattern --capture /tmp/back-bars.raw
sh ./unload.sh
```

每次取三帧，保存第三帧；程序结束会关闭数据流、CSI 和传感器供电。不要同时运行两个取帧进程。无需重刷固件，没有 `/dev/video0` 属于当前私有接口设计。

`--test-pattern` 仅支持 OV13B10，依据当前 Linux 源码 `drivers/media/i2c/ov13b10.c` 的 0x5080 bit 7 开关；退出时恢复原寄存器。色条不代表镜头拍到了真实场景。

把 RAW 文件取到电脑后，生成灰度 PGM：

```sh
python3 tools/raw_to_pgm.py front.raw front.pgm --width 1600 --height 1200 --auto-levels
python3 tools/raw_to_pgm.py back.raw back.pgm --width 1920 --height 1080 --auto-levels
```

`--auto-levels` 只为检查画面拉伸 1%–99% 亮度分位数，不改变 RAW，不能当作自动曝光或 ISP 调校。脚本仅使用 Python 标准库；不用该参数则保留 10 位灰度数值。已验证当前两个模式为小端 16 位容器中的 RAW10，尺寸分别为 3,840,000 和 4,147,200 字节。

## 修复依据

- 返回资源 flag 是 CAP/PATH 位掩码；图像读取过滤掉不带图像的完成通知。
- 使用 `RAW_FULL + PREVIEW scene` 的标准 RAW 通道，避免 VCH2 不写入图像缓冲的问题，也避免 CAPTURE scene 等待另一次抓拍触发。
- 修复用户态异常退出时，完成队列中未读出的 DMA-BUF 引用泄漏。
- ISP 单独 PW_ON 仅存在于旧内核分支，PW_OFF 改为与其配对；新内核由 DCAM runtime-PM 持有共享相机电源域。
- 原厂 DT 的前摄 `vddcamd2` 也不支持 1.8V。对原厂 GC02M3 ARM64 power_on 注入该调用的 `-EINVAL` 后，原厂仍走完上电并返回成功。工具仅针对该型号/插槽/请求复现这个行为，保持被拒绝的供电关闭；未放宽电压约束。随后实机 ID=02/03 并成功拍到场景，确认本机可以按此方式运行。

## 范围

这是可取 RAW 的实验驱动。前后摄灰度预览均已确认真实画面；Android HAL、V4L2、彩色 ISP、AE/AWB/AF、JPEG/录像和 Home Assistant 视频流未接入。画面亮度、颜色和清晰度仍需后续调校。后续闪光灯测试已由用户目视确认三次 100 毫秒短闪成功；对应模块为本目录 `f60_ump9620_torch.ko`。

重启过一次，用于清除旧版残留引用。修正版测试后无需再靠重启释放缓冲。源码、构建日志、原厂分析和旧版本均保存在 `.156` 的 `/vol1/1000/docker/temp/f60-camera-led-20261203/`。
