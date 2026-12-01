# VirtIO 块设备与 xv6 shell

## 范围与模块

第 6 步提供单队列 VirtIO MMIO 块设备和宿主 raw 磁盘镜像后端，连接 PLIC IRQ 1，供固定 xv6 加载 `init`、shell 和文件系统。模拟器使用独立的 [virtio.c](../src/riscvsim/system/virtio.c) 与 [virtio.h](../src/riscvsim/system/virtio.h)，不在设备内实现 xv6 文件系统。

```text
xv6 准备请求头、数据缓冲和状态字节
    → 在 RAM 的 available ring 发布描述符链
    → CPU 在写 QueueNotify 的指令退休时通知设备
    → 设备读取物理 RAM，访问宿主磁盘文件
    → DMA 写回数据、状态和 used ring
    → VirtIO InterruptStatus → PLIC IRQ 1 → SEIP
    → xv6 virtio_disk_intr() 确认完成，唤醒等待磁盘的进程
```

| 模块 | 职责 |
| --- | --- |
| `virtio.c` | 特性协商、寄存器、描述符验证、块请求与镜像文件读写 |
| [memory.c](../src/riscvsim/system/memory.c) | 保留 MMIO 区域、转发 CPU 访问、管理设备资源 |
| [machine.c](../src/riscvsim/system/machine.c) | 连接设备中断与 PLIC，在 DMA 写入时使 LR/SC 保留失效 |
| [cli.c](../src/riscvsim/cli.c)、[main.c](../src/riscvsim/main.c) | 磁盘参数、路径检查、装载、受控退出与 I/O 错误报告 |
| [xv6_smoke.py](../tools/xv6_smoke.py) | 在磁盘副本上启动 xv6、等待提示符并执行验收命令 |

首版选择同步、功能级设备模型：在一次通知中完成已发布请求，不增加磁盘时延或并行宿主线程。设备访问客户机物理 RAM，不经过 CPU 页表；DMA 不能访问 UART、PLIC 等 MMIO。

## 镜像后端与命令行

```text
--disk FILE       连接已有 raw 磁盘镜像，默认可写
--disk-readonly   只读打开该镜像，需要同时指定 --disk
```

只接受普通文件，容量必须非零且为 512 字节的整数倍；不会创建、截断或扩展镜像。容量以 512 字节扇区计数，与 xv6 的 1024 字节文件系统块区分。无磁盘参数时 MMIO 标识仍可读取，DeviceID=0；连接镜像后 DeviceID=2。

默认写入会持久化到指定文件。OUT 请求在报告成功前执行 `fflush`，FLUSH 请求再执行 `fsync`；不承诺在宿主断电时保留未 FLUSH 的内核缓存。`--disk-readonly` 返回只读特性并拒绝写请求。xv6 启动会写入文件系统，正常启动使用可写副本。

CLI 在打开轨迹输出前检查路径及 inode：可执行镜像、磁盘和轨迹输出不能互相覆盖，符号链接和硬链接别名也会检查。磁盘打开失败或宿主 I/O 错误的退出码为 2，并输出诊断。

Ctrl-C（SIGINT）和 SIGTERM 在受控边界结束运行，关闭磁盘与轨迹，打印 `status=interrupted`；退出码分别为 130、143。常规运行最多每 100000 个周期检查一次退出信号，限速模式每周期检查。

## MMIO 与特性协商

地址区间为 `[0x10001000, 0x10002000)`。传输寄存器只接受对齐的 32 位数据访问；配置空间还支持对齐的 1/2/8 字节读取。取指、AMO、越界及未实现偏移返回访问错误；只读字段的写入忽略。RAM 不得覆盖该区域。

| 相对基址偏移 | 寄存器或用途 |
| --- | --- |
| `0x000 / 0x004 / 0x008 / 0x00c` | Magic=`0x74726976`、Version=2、DeviceID、VendorID=`0x554d4551`（兼容固定 xv6 的检查） |
| `0x010 / 0x014` | DeviceFeatures / DeviceFeaturesSel，读取低或高 32 位设备特性 |
| `0x020 / 0x024` | DriverFeatures / DriverFeaturesSel，写入驱动接受的特性 |
| `0x030 / 0x034 / 0x038 / 0x044` | QueueSel / QueueNumMax / QueueNum / QueueReady |
| `0x050` | QueueNotify，队列 0 的通知 |
| `0x060 / 0x064` | InterruptStatus / InterruptACK；ACK 对写 1 的位清零 |
| `0x070` | Status，写零复位设备协议状态 |
| `0x080 / 0x084` | 描述符表地址，低/高 32 位 |
| `0x090 / 0x094` | available ring 地址，低/高 32 位 |
| `0x0a0 / 0x0a4` | used ring 地址，低/高 32 位 |
| `0x0fc` | ConfigGeneration，固定为零，不支持在线扩容 |
| `0x100..0x107` | 64 位容量，单位为扇区 |
| `0x108..0x10b` | `size_max`：单个数据段最大 1 MiB |
| `0x10c..0x10f` | `seg_max`：最多 6 个数据段 |

只提供队列 0，最大 8 个描述符，队列大小必须是非零的 2 的幂。描述符表、available ring、used ring 地址分别要求 16/2/4 字节对齐，并完整落在 RAM 中；地址字段支持 64 位。

提供 VERSION_1、SIZE_MAX、SEG_MAX、FLUSH 特性，只读镜像另提供 RO。必须协商 VERSION_1；接受不支持的特性或缺少 VERSION_1 时，设备不接受 FEATURES_OK。只有完成特性协商、有效 QueueReady 和 DRIVER_OK 后才消费请求。队列启用后地址和大小不能更改；写 Status=0 可复位队列、索引和中断，镜像内容保留。

### 固定 xv6 驱动补丁

固定 xv6 版本原驱动只访问低 32 位特性，遗漏了位于高 32 位的 VERSION_1。[rv64ima.patch](../programs/xv6/rv64ima.patch) 现包含两类修改：统一 RV64IMA/LP64 编译参数，以及在 `virtio_disk.c` 中显式读取、接受 VERSION_1，并补充两个选择寄存器定义。没有绕过 FEATURES_OK 检查，也没有修改文件系统、调度或中断处理逻辑。

补丁应用与升级方法见 [xv6 启动验收](xv6-console.md#构建与-qemu-对照)。同一补丁后的内核和同源磁盘已用于模拟器与 QEMU 对照。

## 请求、DMA 与错误

支持直接描述符链：第一个描述符为 16 字节只读请求头，中间为数据段，最后为独立的 1 字节可写状态。可包含多个数据段；暂不支持把头、数据和状态合并进一个描述符，也不支持间接描述符或 packed ring。

| 请求 | 行为 |
| --- | --- |
| IN=0 | 从镜像读取数据，再写入客户机可写数据段 |
| OUT=1 | 从客户机只读数据段收集数据，再写入镜像 |
| FLUSH=4 | 协商 FLUSH 后同步镜像，不带数据段 |

IN/OUT 的数据总长必须为 512 的整数倍，并完整落在磁盘容量内。设备在修改数据或镜像前检查描述符编号、循环链、标志、方向、长度、DMA 范围和扇区范围；先快照描述符，使用临时缓冲收集或读取数据。宿主短读不会把部分结果复制进客户机数据缓冲。

正常完成时写状态 0；请求范围、方向、只读写入或后端错误返回 IOERR=1；不支持的请求返回 UNSUPP=2。可安全定位状态字节时，错误仍发布 used 条目，驱动能结束等待。状态字节或链结构本身不可信时，设置 DEVICE_NEEDS_RESET 并产生配置中断，停止消费队列，等待驱动复位。

available/used 索引按 16 位回绕；一次通知最多消费队列大小个新条目，拒绝超量发布和重复消费。used 长度是设备实际写入的字节数，包含状态字节。先发布数据、状态和 used 条目，再更新 used 索引与中断状态；支持 available ring 的 NO_INTERRUPT 标志。

InterruptStatus bit 0 表示完成通知，bit 1 表示设备需重置的配置通知。电平经 PLIC IRQ 1 投递，驱动须先确认 VirtIO 中断，再 complete PLIC；两者各有状态，不能互相替代。

CPU 的 QueueNotify 写入只在退休时生效，被分支或较老异常冲刷的访问不会操作磁盘。DMA 写入通过同步回调保守清除 CPU 的 LR/SC 保留，避免使用旧保留集执行成功的 SC；设备完成期间不会推进其他 CPU 指令。

客户机请求错误计入 `disk_errors`，不会被当作 CPU 访存陷阱。宿主文件 I/O 错误另设粘滞错误标记，关闭设备时 CLI 返回 2。宿主发生部分写入失败时镜像可能已部分改变，设备不能回滚宿主文件系统操作。

## 构建与验证

按 [CMake 模板](../README.md#构建)构建，日常回归不需要 xv6 源码或真实磁盘：

```bash
ctest --test-dir build --output-on-failure
ctest --test-dir build -R virtio --output-on-failure
```

[test_virtio.c](../tests/test_virtio.c) 使用临时小磁盘验证识别与特性协商、队列边界、读写持久化、FLUSH、只读和后端错误、链损坏与 DMA 边界、scatter/gather、批量完成、索引回绕、64 位地址、中断应答、LR/SC 失效和被冲刷通知。CLI 测试覆盖磁盘参数、路径别名与信号退出。

2026-12-01 回归记录：RV32/RV64 各通过 31 个 VirtIO 定向配置，四种位宽/轨迹配置通过八组 CTest，RV64 七组 C 测试通过 ASan/UBSan，既有真实 Spike 差分通过 RV32 六组与 RV64 七组。

真实启动需要固定内核和 `fs.img`。自动验收会复制磁盘，每次更新同一个输出目录：

```bash
python3 tools/xv6_smoke.py --sim build/sim
python3 tools/xv6_smoke.py --sim build/sim --usertest copyin
```

脚本等待 `init: starting sh` 和 shell 提示符后，依次检查 `echo`、`ls`、`cat README`、创建文件和读回；可重复传入 `--usertest NAME` 运行定向用例。输出位于 `out/xv6-run/`，包括磁盘副本、控制台、stderr 与 `summary.json`。全部检查完成后发送 SIGINT，确认受控退出；超时、提前退出、panic 或检查失败都会返回非零。

`--timeout` 控制每次等待提示符的宿主秒数，默认 1200；`--max-cycles` 默认 200 亿。建议 RV64、Release、轨迹 OFF；初始化 128 MiB RAM 和 `usertests` 的空闲页统计均消耗大量模拟周期。具体实测记录见 [启动验收](xv6-console.md)。

## 后续范围

当前实现面向固定 xv6 的单核启动和文件系统路径，没有实现多队列、热插拔、在线扩容、请求取消、discard/write-zeroes、设备时序或多核 DMA 一致性。基础 shell 与文件读写已通过；本次 `usertests copyin` 在前置统计相关阶段等待超时，未报告用例结果，完整测试集尚未验证，详见 [长测记录](xv6-console.md#自动验收与日志)。扩大验证范围时应保留失败用例、运行配置和日志。

后续测试当前暂缓，后台验收已停止；本文中的命令用于之后按需复现，不代表新增通过记录。项目文件与运行产物的组织方式见 [目录导读](project-structure.md)。

协议依据 [OASIS VirtIO 1.2](https://docs.oasis-open.org/virtio/virtio/v1.2/virtio-v1.2.html)的 MMIO、split virtqueue 与 block device 章节；本文列明了本实现支持的子集。
