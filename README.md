# 畅行 60 摄像头与闪光灯

## 项目初衷与当前状态

最初是想把畅行 60 当作监控摄像头使用，因此尝试移植相机驱动、打通图像采集和录像链路。目前虽然已经能够拍照和录像，但实际采集帧率很低，距离预期的监控摄像头使用体验还有明显差距。

继续排查低帧率、完善图像处理和视频链路需要投入较多时间，处理这些问题也比较繁琐。维护者后续暂时没有时间继续折腾，因此项目先保留在当前状态，暂停后续开发，暂无进一步适配或性能优化的时间安排。仓库公开现有代码、发布包和验证记录，供有兴趣的人参考或继续研究；目前尚未实现最初预期的监控用途。

## AI 生成说明

本项目的新增代码、移植适配修改、脚本及文档由 AI（OpenAI Codex）生成或辅助完成，并由项目维护者进行实机测试与验证。仓库包含沿用的上游及原厂代码，这些代码保留原有作者归属与许可声明。AI 生成内容可能存在错误，使用前请结合目标硬件与内核版本审查、验证；已完成的验证范围见下文及各版本记录。

保存于 2026-12-03 的实机验证版本。目标内核：`6.18.54-changxing60-bringup4 #56`。

- 后摄 OV13B10：1920×1080 RAW10，真实场景与传感器测试色条均通过。
- 前摄 GC02M3：1600×1200 RAW10，真实场景通过。
- 闪光灯：三次 100 毫秒短闪，用户已目视确认闪烁。
- 相机 DMA-BUF 引用泄漏、ISP 电源收尾已修复，测试后可正常卸载模块。
- r4 已接入软件彩色处理、传感器 AE、软件 AWB、后摄 GT9772 对比度 AF、JPEG 和 MJPEG AVI。
- r5 进一步打通硬件 BLC、CFA、CCE 与 NV12 输出，前后摄真实场景拍照和录像已实测。
- 前摄固定焦，明确拒绝 AF。没有配置开机加载；完整 ISP 标定、硬件编码器、V4L2 和 HA 视频流尚未完成适配，暂无继续开发的时间安排。

## 目录

| 路径 | 内容 |
|---|---|
| `src/f60-camera/` | Android 5.4 到 Linux 6.18 的相机内核移植 |
| `src/f60-camera-tools/` | 已实测的原生 RAW 识别/抓帧工具及原厂传感器表 |
| `src/f60-camsys-pd/` | 相机电源域模块 |
| `src/f60-flash/` | 已实测的 UMP9620 闪光灯短脉冲模块 |
| `scripts/` | 获取源码、反汇编分析、交叉编译和打包脚本 |
| `config/target.config` | 目标机完整内核配置 |
| `docs/` | 分析与初版测试的历史说明 |
| `releases/r3/` | 已实测相机包、对应源码归档、闪光灯模块、使用说明、校验和及验证记录 |
| `releases/r4/` | 复用 r3 内核模块的彩色拍照/录像工具、验证记录与说明 |
| `releases/r5/` | 硬件 ISP 基础彩色链路、原厂参数溯源、验证记录与工具包 |

以 `src/` 作为后续源码修改入口。`scripts/port_camera.py` 和 `scripts/package_results.py` 是早期移植/离线候选打包记录，不要直接运行它们覆盖最终源码或发布包；当前修正版打包脚本在 `releases/r3/package_fix.py`。

构建脚本沿用已经保留的 Linux 容器 `/work` 路径；内核和参考仓库的固定版本见 `releases/r3/initial-provenance.json`。本仓库没有纳入原厂完整固件、编译缓存、抓拍照片、原始帧或临时日志。这些原有文件没有删除。

`releases/r3/hardware-validation.json` 记录 RAW 与闪光灯阶段，`releases/r4/`、`releases/r5/` 的同名文件记录后续彩色处理与硬件 ISP 实测。`initial-provenance.json` 是初次离线候选的历史构建来源。

## 使用与版本

相机操作见 [修正版使用说明](releases/r3/README.md)，修复证据见 [修复与验证结果](releases/r3/修复与验证结果.md)。实体机上的手动使用目录为 `/root/f60-camera-r3/`。

彩色拍照、AE/AWB、后摄 AF 和录像见 [r4 说明](releases/r4/README.md)。源码在 `src/f60-camera-tools/`，交叉构建入口为 `scripts/build-userspace-r4.sh`。

硬件 ISP 基础彩色链路见 [r5 说明](releases/r5/README.md)，独立构建入口为 `scripts/build-hw-isp-r5.sh`。r4 的 Git 标签与发布包保留。

闪光灯模块默认仅记录日志。实际短闪须明确指定 `allow_hw=1 pulse_ms=100`，触发 `f60:white:torch` 后约 100ms 自动关闭。电流配置码不是已校准的毫安值。

Git 标签 `changxing60-r3-hw-verified-20261203` 保存 r3 验证状态。公开仓库地址：[LittleRedBearXQH/f60-camera-led](https://github.com/LittleRedBearXQH/f60-camera-led)。
