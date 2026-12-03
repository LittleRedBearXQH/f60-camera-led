# 畅行 60 离线分析与候选移植记录

实体机目标为 192.168.14.173，运行内核 `6.18.54-changxing60-bringup4 #56`。本轮仅从该设备读取配置、设备树、模块状态和 BTF 类型信息，没有加载候选模块，也没有进行灯光或摄像头测试。

## 来源与可重复性

| 用途 | 固定来源 |
|---|---|
| Linux 6.18.54 基线 | [sprd-linux-devs/linux](https://github.com/sprd-linux-devs/linux/tree/020b970e351eee3887e6caaf2d653926e7086e44)，commit `020b970e351eee3887e6caaf2d653926e7086e44` |
| 畅行60 板级适配 | [charli2014/e5-linux](https://github.com/charli2014/e5-linux/tree/7ce1306537770bebc45995e928131ad8c6f59971)，commit `7ce1306537770bebc45995e928131ad8c6f59971` |
| Android 5.4 相机主体 | [Realme Android T 相机源码](https://github.com/realme-kernel-opensource/realme_C31_C33_C35_narzo50A-Prime-AndroidT-NEW-kernel-source/tree/3e67cd6dffcff7858c8f7a21066b50913bf40646/kernel_modules/common/camera)，commit `3e67cd6dffcff7858c8f7a21066b50913bf40646` |
| 已有 6.18 移植参考 | [XiaoMengXinX/e5-linux-camera](https://github.com/XiaoMengXinX/e5-linux-camera/tree/ddcb10f58cacbad82c0277f539935aa4d642aaea)，复用并调整真实 DMA-BUF exporter、MM 时钟管理 |
| qogirn6pro 电源域参考 | [Realme Android U 电源域源码](https://github.com/realme-kernel-opensource/realme_C51_C53_Note50_C60_C51_N53-AndroidU-kernel-source/blob/dc9bfd6f17e9555972307fcc605f6bd3db006a6a/kernel_modules/common/camera/power/kernel/sprd_camsys_pw_domain_qogirn6pro.c) |
| 对照二进制 | 用户原厂 Android 固件内的模块、`libsensor_*p720*.so`、`libcamsensor.so` 和 tuning 文件 |

原始固件目录未改动。服务器保留输入文件及全部参考源码；最终源码归档、差异补丁、工具链包清单与 `provenance.json` 用于追溯。设备固件标记为 dirty 构建，公共 commit 与相同配置不能证明与正在运行的内核逐字节一致。

## 闪光灯：从原始 ARM64 指令恢复

分析对象是原厂 `flash_ic_ump9620.ko`，compatible 为 `sprd,ump9620-keypad-led-flash`，与当前设备树一致。ARM64 ELF 重定位和指令在 Unicorn 中执行；`regmap_*`、内核分配/属性读取、日志等调用全部模拟，未访问真实设备。

`flash-traces.json` 保留每项操作在原模块 `.text` 中的偏移。共执行 44 组正常路径：包括 torch/preflash/highlight 开关、配置、两个 torch mask 和多个输入档位。另做了 30 组寄存器调用失败注入；原厂部分路径会吞掉错误并继续，候选适配层改为返回错误并尝试关闭/恢复。

### 恢复的寄存器作用

| 地址 | 位域 / 行为 |
|---|---|
| `0x2388` bit 11 | KPLED 电流汇断电位；清零启用，置位关闭 |
| `0x2388` bit 10 | 关闭路径清除 pulldown 位 |
| `0x2388[15:12]` | 配置路径固定写 `15`，没有使用传入档位改变写值 |
| `0x2008` bit 9 | BLTC 模块使能 |
| `0x2010` bit 7 | BLTC RTC 时钟使能 |
| `0x180` bit 12 | RGB 控制器 power-down，初始化时清零 |
| `0x180[1:0]`、`[5:4]`、`[9:8]` | 三个 BLTC 通道的 RUN/TYPE 控制对 |
| `0x188`、`0x198`、`0x1a8` | 三通道 duty/mod 配置，开启时各写 `0xffff` |
| `0x18c/0x190`、`0x19c/0x1a0`、`0x1ac/0x1b0` | 初始化时写零的三通道曲线寄存器 |
| `0x1b4[7:3]` | 配置路径固定写 `31` |

当前设备树没有 `torch-led-idx`、`flash-idx`；原厂缺省 torch mask 为 1、flash index 为 0，本轮按此恢复。设备树的另一个地址 `0x238c` 未被这组原厂 torch 指令访问，候选驱动不臆造其写入。

原厂 torch 顺序为：初始化时关闭 KPLED，打开 BLTC 模块/时钟及 RGB 电源，清除曲线与通道控制；配置写入固定码；开启时清 KPLED power-down，依次设置三个 BLTC 通道；关闭时先关 KPLED，再清通道控制位。没有在这些开关函数中发现延时调用。

候选驱动用生成的操作表保留上述顺序。加载时不写 PMIC，默认只记日志；明确 `allow_hw=1` 后，首次触发先读取将被修改的位域，执行短脉冲，在关闭/错误/休眠/卸载时尝试恢复。脉冲缺省 100ms，参数范围 10～500ms。

这里确认的是编码和顺序，不是电气测量：没有依据把 15/31 换算为毫安；也没有证明实体机的哪盏灯由这些输出连接。高亮拍照同步尚未实现。

## 摄像头：驱动与用户态分层处理

原厂模块为 Android 5.4.254，不能直接加载进 Linux 6.18。采用同为 ISP2.6 / qogirn6pro 的 Android 5.4 来源进行源码适配，没有把其他平台的 CSI receiver_r3p2 直接套上去：原厂路径字符串明确使用 `receiver_r3p1v2`，本轮保留该实现。

### 内核接口和电源

- 适配 I2C/platform remove/probe、GPIO 生命周期、timer、时间类型、wakeup source、OF/内存映射及 external Kbuild 接口。
- 移除 Realme OEM 硬件信息 sysfs 和其硬编码 `0x647106b8` 引脚写入，保留本机设备树定义的引脚。
- 按原厂 `sprd_sensor.ko` 的 `.rodata+0x3508` 还原完整电压编号表。重要映射：3→2.8V、7→1.8V、11→1.2V、14→关闭。该表与参考源码不同，不能照搬参考源码编号。
- 当前设备 `soc:mm:mm_domain` 的 `sprd,qogirn6pro-camsys-domain` 未绑定驱动。提供单独的 genpd 候选模块；开启顺序 camera→DCAM→ISP，关闭相反，状态通过设备树 regmap/mask 轮询。全部九项电源域属性均已在目标设备树确认存在。
- 原厂电源域模块另行提取并保存反汇编，确认 qogirn6pro 的状态值 7、300～350µs 轮询及分域顺序；也与公开 qogirn6pro 参考实现对照。
- MM 时钟使用引用计数，匹配目标设备树实际 clock-names；按需要启用并在退出时释放，不把旧的私有电源函数实现为返回成功的空函数。
- 修正本轮遇到的初始化错误处理、已失败 probe 上下文发布、传感器编号检查及 regulator 失败时无限重试等问题。并未声称已审计全部 vendor ISP 源码。

### 内存与 IOMMU

Linux 6.18 不再直接使用原 5.4 ION 分配接口。本轮接入真正的 DMA-BUF exporter，通过 `/dev/sprd_camera_heap` 提供 `DMA_HEAP_IOCTL_ALLOC`，并保留现有 `unisoc_iommu` 的私有映射 API。

该 IOMMU 会把 opaque buffer 指针解释成 `system_heap_buffer`，因此不能随便把其他分配器的 `dma_buf->priv` 强制转换后传入。候选只接受自己 exporter 产生的缓冲；安全缓冲、物理直通和其他 exporter 返回 `-EOPNOTSUPP`。

为适应私有 IOMMU 没有标准 DMA-BUF attachment 的路径，分配器增加独立的 SG 副本用于 DMA 缓存同步，保留原始 SG 表给私有 IOMMU；CPU mmap/vmap 使用 write-combine。加入长度/offset 检查，并先持有 DMA-BUF 引用再取得私有指针，避免两次 fd 查询之间的生命周期空窗。

从正在运行的 `unisoc_iommu` split BTF 检查 `sprd_iommu_map_data`、`sprd_iommu_unmap_data` 的布局，以及 kernel 可见 `system_heap_buffer` 的前缀；与候选编译结果相符。新增缓存管理字段追加在该前缀之后。缓存一致性、地址映射和 DMA 中断仍需实体机验证。

### 原厂传感器库的离线分析

解开原厂 sensor `.so` 的 `.gnu_debugdata`，恢复本地函数符号；处理 Android packed RELA/RELR 后，在 ARM64 模拟器中执行 power/identify/stream 回调。所有 `hw_sensor_*` 与延时调用都是替身，不接触硬件。ID 成功路径使用预置的寄存器返回值，只证明程序逻辑能按该 ID 成功，不能证明实体机装了该型号。

| 传感器 | 提取的有效寄存器表 | 原厂默认参数 |
|---|---|---|
| OV13B10 | 初始化 131 项，模式1 53 项，模式2/3 各54项 | 后摄、4 lanes，模式1 1920×1080、1120Mbps/lane |
| SC520CS | 模式1 123 项、模式2 116 项 | 后摄、2 lanes，模式1 1296×972、900Mbps/lane |
| GC02M3 | 初始化 357 项；模式1复用初始化设置 | 前摄、1 lane，1600×1200、654Mbps/lane |

上述表、上电顺序、I2C 地址、ID 值和速率用于生成原生测试工具的输入，不使用随意找来的通用初始化表。后摄两种配置是原厂备选，实体机型号待后续识别。

### 用户态边界

已梳理 Android HAL 的 ELF 依赖：所选参考文件中有 133 个可达 ELF；仍有 27 个依赖需要 Android 系统运行库/服务环境，例如 Binder、HIDL、Bionic、gralloc/图形相关库。不能把这些 `.so` 放到 OpenWrt 就当作完整相机服务运行。

原厂三套 tuning 保留：OV13B10 117 个文件、SC520CS 77 个文件、GC02M3 65 个文件。此轮没有完整移植 Android HAL/ISP 算法，改为提供静态 ARM64 原生实验工具，直接使用本次移植的 sensor、heap、image UAPI，尝试取得 RAW10 数据。

原生工具的“只查看方案”模式已在 QEMU 执行，并以系统调用日志确认没有打开设备或创建 RAW 文件；真实识别、初始化与取帧路径尚未执行。自动曝光、白平衡、AF、ISP 彩色处理、JPEG、录像和 V4L2/HA 接入均不应视为已完成。

## 验证和交付判断

- 有效内核配置与设备导出配置相同；只排除编译器/Pahole 的七项版本元数据比较。
- 读取正在运行内核的 BTF，比较 17 类关键结构的大小及已检查字段偏移，结果一致；另比较三类私有 IOMMU 数据的布局/前缀。
- 完整内核编译用于生成真实符号表，再执行模块 modpost；不使用假符号表、忽略 unresolved symbol 或强制加载方式绕过检查。
- 最终编译和模块检查结果见 `provenance.json`、`module-validation.json` 与构建日志。
- 实体机测试未执行。候选 `.ko` 及 RAW 工具是后续验证起点，不能称为已经可用的完整摄像头方案。
