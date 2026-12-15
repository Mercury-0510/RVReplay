# xv6 补丁

[rv64ima.patch](rv64ima.patch) 基于 xv6-riscv 提交 `5a1a4d45a44cfba61c0343a2d99c73c3c1790457`，包含三项修改。

| 文件 | 改动 |
| --- | --- |
| `Makefile` | 内核、用户程序和汇编统一使用 `rv64ima_zicsr_zifencei` 指令集及 `lp64` ABI，`initcode.S` 也沿用这套编译选项。 |
| `kernel/virtio.h`、`kernel/virtio_disk.c` | 增加 VirtIO MMIO 特性选择寄存器，在初始化磁盘时协商 `VIRTIO_F_VERSION_1`（特性位 32）。 |
| `kernel/kalloc.c` | 冷启动时，`freerange()` 只登记空闲页，省去整页的 `0x01` 调试填充。运行期的 `kfree()` 仍会执行这项填充。 |

[`trampoline-dwarf.patch`](trampoline-dwarf.patch) 将 `trampsec` 标记为可执行段，使汇编器为 `kernel/trampoline.S` 生成 DWARF 行号。补丁保留该页末尾的零填充，更新后的内核可加载段与原预置内核逐字节一致。

[`prebuilt/kernel.elf`](prebuilt/kernel.elf) 由应用补丁后的源码构建，配套的 [`fs.img`](prebuilt/fs.img) 可供启动时复制使用。运行命令见 [启动 xv6](../../README.md#启动-xv6-不带轨迹)。

## 跟踪 xv6 用户态源码

先按[启动 xv6](../../README.md#启动-xv6-不带轨迹)的说明录制一条进入用户态的轨迹，例如到 Shell 启动后执行 `ls`。`--stop-pc main` 的示例只录制到内核入口。用录制时挂载的磁盘镜像和准备好的配套源码生成用户程序源码包：

```bash
python3 tools/xv6_source_map.py out/xv6/run/fs.img \
  --source-root out/sources/xv6 -o out/sources/xv6-user
```

导入轨迹后，点「导入用户态源码」，一次选中输出目录中的全部 `.rvs`。重新导入会替换之前选中的用户源码包。再导入内核的 `xv6.rvs`，即可随流水段在内核与用户源码之间切换。

不同进程可以使用相同的虚拟 PC。轨迹读完后，回放器会比较每段连续 U 态执行中的 PC 和机器码，只有至少观察到两个不同 PC 且只剩一个匹配的 ELF 时，才查该源码包的行号。证据不足时仍可查看汇编。[映像映射格式](../../tools/README.md#用户态源码与映像映射)

如果源码目录缺少 `user/usys.S`，打包脚本会在临时目录用 Perl 生成它。

首次进入 U 态时执行的是内核内嵌的 `initcode`，原始源码在 `user/initcode.S`。如需跟踪这一段，用 RISC-V GCC 和 binutils 构建 `user/initcode.out`，将生成的源码包与磁盘中的用户程序包一起导入：

```bash
make -C out/sources/xv6 TOOLPREFIX=riscv64-unknown-elf- user/initcode
python3 tools/source_map.py out/sources/xv6/user/initcode.out \
  --source-root out/sources/xv6 -o out/sources/xv6-user/initcode.rvs
```
