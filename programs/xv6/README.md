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

先按[启动 xv6](../../README.md#启动-xv6-不带轨迹)的说明录制一条进入用户态的轨迹，例如到 Shell 启动后执行 `ls`。

用配套源码和录制时的磁盘镜像生成全部用户态源码包（磁盘中的用户程序，加上内核内嵌的 `initcode`）：

```bash
./programs/xv6/prepare-user-sources.sh
```

默认使用 `out/xv6/run/fs.img`（不存在时回退到 `programs/xv6/prebuilt/fs.img`）和工具链前缀 `riscv64-unknown-elf-`。常用选项：

- `--disk FILE`（或位置参数）：指定磁盘镜像
- `--source-root DIR`：使用自己编译的 xv6 源码，跳过自动检出且不修改该目录
- `--output DIR`：输出目录，默认 `out/sources/xv6-user`
- `--tool-prefix PREFIX`：指定工具链前缀
- `--no-initcode`：跳过 `initcode` 的构建和打包

脚本会在输出目录生成磁盘中所有用户程序的 `.rvs`，外加 `initcode.rvs`。`xv6_source_map.py` 直接从镜像根目录提取用户 ELF，所以自己放进镜像的用户程序会自动包含。使用自己编译的 xv6 时：

```bash
./programs/xv6/prepare-user-sources.sh \
  --disk path/to/fs.img --source-root path/to/xv6 \
  --output out/sources/my-xv6-user
```

`initcode` 不单独存放在磁盘镜像里：`userinit()` 把编译进内核的字节复制到首个用户进程地址 0，执行 `exec("/init")` 后才进入磁盘中的 `init`。因此脚本会用同一份源码构建 `user/initcode.out` 并生成 `initcode.rvs`；没有交叉工具链或不需要跟踪这段时加 `--no-initcode`。

手动执行等价于：

```bash
./programs/xv6/prepare-source.sh
make -C out/sources/xv6 TOOLPREFIX=riscv64-unknown-elf- user/initcode
python3 tools/xv6_source_map.py out/xv6/run/fs.img --source-root out/sources/xv6 -o out/sources/xv6-user
python3 tools/source_map.py out/sources/xv6/user/initcode.out --source-root out/sources/xv6 -o out/sources/xv6-user/initcode.rvs
```

其他独立用户程序或裸机程序直接用 `tools/source_map.py` 为其 ELF 生成 `.rvs`，与用户态源码包一起导入即可；PIE、共享库或候选歧义时再使用 `.rvsm`。

在回放页点「导入用户态源码」，一次选中输出目录中的全部 `.rvs`（含 `initcode.rvs`）；重新导入会替换之前的选择。再导入内核的 `xv6.rvs`，即可在内核与用户源码之间切换。自动匹配规则和 `.rvsm` 格式见 [用户态源码与映像映射](../../tools/README.md#用户态源码与映像映射)；源码目录缺少 `user/usys.S` 时，打包脚本会在临时目录用 Perl 生成。
