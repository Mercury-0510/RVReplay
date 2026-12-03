# xv6 冷启动优化方案

## 已合入的启动优化

原始 `freerange()` 通过 `kfree()` 给每个空闲页填入调试值 `0x01`。当前 [RV64IMA 补丁](../programs/xv6/rv64ima.patch) 让启动路径仅登记空闲链表，运行期 `kfree()` 保留填充。预编译内核采用此补丁。

实测采用 [固定 xv6 版本](xv6-console.md#固定目标)、128 MiB RAM 和 RV64 Release 模拟器，关闭轨迹。各次测试使用同源磁盘副本。

| 指标 | 原始分配器 | 启动时只登记空闲页 |
| --- | ---: | ---: |
| 到 `kvminit` 的模拟周期 | 954,047,985 | 14,802,965 |
| 到 `kvminit` 的墙钟时间 | 67.5 秒 | 1.1 秒 |
| 到首个 `$` 的墙钟时间 | 70.4 秒 | 3.8 秒 |

新内核通过了 `echo`、`ls`、管道和磁盘文件写入读回。

以下两项是保留原始整页填充时的备选对照。用新的完整补丁复现实验时，应用补丁需排除 `kernel/kalloc.c`。

## 方案一　将开发镜像的 PHYSTOP 缩到 32 MiB

1. 从固定提交创建独立 worktree，并应用本项目的构建及 VirtIO 补丁。以下命令从模拟器仓库根目录执行。

   ```bash
   git -C out/xv6 worktree add --detach "$PWD/out/xv6-small" 5a1a4d45a44cfba61c0343a2d99c73c3c1790457
   git -C out/xv6-small apply --exclude='kernel/kalloc.c' "$PWD/programs/xv6/rv64ima.patch"
   ```

2. 在 `out/xv6-small/kernel/memlayout.h` 将 `PHYSTOP` 改为 `(KERNBASE + 32 * 1024 * 1024)`，即 `0x82000000`。空闲页范围和内核 RAM 直接映射均已引用 `PHYSTOP`。确认 ELF 中的 `end`、`etext` 均落在新边界内，再重建内核。

   ```bash
   make -C out/xv6-small -j4 TOOLPREFIX=riscv64-unknown-elf- kernel/kernel
   riscv64-unknown-elf-nm -n out/xv6-small/kernel/kernel | grep -E ' (end|etext)$'
   ```

3. 从同一个基准 `fs.img` 创建磁盘副本。用 `--ram-size 33554432` 启动模拟器。做 QEMU 对照时使用 `-m 32M`，其余参数沿用 [控制台验收](xv6-console.md#构建与-qemu-对照)。

   ```bash
   mkdir -p out/xv6-small-run
   cp out/xv6/fs.img out/xv6-small-run/fs.img
   ./build/sim out/xv6-small/kernel/kernel --disk out/xv6-small-run/fs.img \
     --ram-size 33554432 --max-cycles 20000000000
   ```

4. 记录早期初始化周期和进 shell 的墙钟时间。32 MiB 版本的可用页数更少，将它作为 shell、驱动和系统调用的开发镜像。涉及内存耗尽、最大分配量和压力测试的结论使用 128 MiB 基线复验。

## 方案二　将整页填充改成对齐的 64 位写入

1. 以固定提交和相同补丁创建独立的 `out/xv6-wide-fill` worktree，保留 128 MiB `PHYSTOP`，单独测量宽写的收益。
2. 在 `kernel/kalloc.c` 添加局部整页填充函数。调用者提供 4 KiB 对齐的物理页，将填充值转换为无符号字节后复制到 64 位字的全部八个字节。从页首起每次写 8 字节，正好覆盖 4096 字节。可以用固定长度的 `__builtin_memcpy` 完成对齐宽写，避免依赖将字节存储强制转换为整型指针的别名规则。建议的函数形态如下。

   ```c
   static void
   pagefill(void *page, uchar byte)
   {
     uint64 word = (uint64)byte * 0x0101010101010101ULL;
     uchar *dst = __builtin_assume_aligned(page, sizeof(word));
     for (uint off = 0; off < PGSIZE; off += sizeof(word))
       __builtin_memcpy(dst + off, &word, sizeof(word));
   }
   ```

3. 将 `kfree()` 中的 `memset(pa, 1, PGSIZE)` 换为 `pagefill(pa, 1)`，保留原有地址检查及随后写入空闲链表指针的顺序。将 `kalloc()` 成功取到页之后的 `memset((char*)r, 5, PGSIZE)` 换为 `pagefill(r, 5)`，保留分配后的填充值。通用 `kernel/string.c:memset` 继续处理任意长度及对齐的调用。若后续测得 `kernel/vm.c` 的整页清零仍有明显开销，可独立将同一函数用于其已知页对齐的 4096 字节填充，保留清零的时机。
4. 以同样的 RV64IMA 参数构建，用 `riscv64-unknown-elf-objdump -d out/xv6-wide-fill/kernel/kernel` 检查 `pagefill` 或内联到 `kfree`、`kalloc` 的循环。确认其主体为 `sd`，每轮前进 8 字节，并且没有调用字节版本的 `memset` 或外部 `memcpy`。验收重点是只写目标页、保留 `0x01` 与 `0x05` 填充语义，以及分配和释放可重复进行。

## 对照验收

- 首先用同一个 RV64 Release、关闭轨迹的模拟器，分别运行原始 128 MiB、32 MiB 和 128 MiB 宽写三个版本。在各自的 `--ram-size` 下使用 `--stop-pc kvminit` 量出页分配器初始化的 `clock`、`retired` 和墙钟时间。这个停止点位于 `kinit()` 之后、构建和启用页表之前。
- 再移除 `--stop-pc kvminit`，从同源磁盘副本分别启动。记录到首个 `$` 的墙钟时间，执行 `echo`、`mkdir` 后的 `ls`、`cat README` 和普通文件写入读回，确认结束时的 `disk_errors=0`。单独记录有内存容量依赖的长测结果。
- 单项数据齐全后再测试两项叠加。以固定内核和磁盘副本作为回退入口。
