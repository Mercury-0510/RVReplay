# xv6 补丁

[rv64ima.patch](rv64ima.patch) 基于 xv6-riscv 提交 `5a1a4d45a44cfba61c0343a2d99c73c3c1790457`，包含三项修改。

| 文件 | 改动 |
| --- | --- |
| `Makefile` | 内核、用户程序和汇编统一使用 `rv64ima_zicsr_zifencei` 指令集及 `lp64` ABI，`initcode.S` 也沿用这套编译选项。 |
| `kernel/virtio.h`、`kernel/virtio_disk.c` | 增加 VirtIO MMIO 特性选择寄存器，在初始化磁盘时协商 `VIRTIO_F_VERSION_1`（特性位 32）。 |
| `kernel/kalloc.c` | 冷启动时，`freerange()` 只登记空闲页，省去整页的 `0x01` 调试填充。运行期的 `kfree()` 仍会执行这项填充。 |

[`trampoline-dwarf.patch`](trampoline-dwarf.patch) 将 `trampsec` 标记为可执行段，使汇编器为 `kernel/trampoline.S` 生成 DWARF 行号。补丁保留该页末尾的零填充，更新后的内核可加载段与原预置内核逐字节一致。

[`prebuilt/kernel.elf`](prebuilt/kernel.elf) 由应用补丁后的源码构建，配套的 [`fs.img`](prebuilt/fs.img) 可供启动时复制使用。运行命令见 [启动 xv6](../../README.md#启动-xv6-不带轨迹)。
