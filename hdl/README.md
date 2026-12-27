# RV32IMA / RV64IMA 五级流水 HDL CPU

`rv32ima.sv` 是单核、单发射、顺序执行的 SystemVerilog 裸机核心。默认实现 RV32I 整数运算、分支跳转和字节／半字／字访存，RV32M 乘除法，以及 RV32A 的 LR.W、SC.W 和九种 AMO.W。非法指令、ECALL、EBREAK、地址未对齐及访存错误沿流水线报告，较老指令先完成，故障指令和较年轻指令不退休。陷阱输出 PC、原因和附加值后停机。此核心的验收范围是裸机流水对照，CSR、特权返回、外部中断、分页及操作系统启动尚未接入 RTL。

## 位宽选择

为兼容已有工程，顶层名保留 `rv32ima`。设置模块参数 `XLEN=64` 后，寄存器、PC、地址、写回值和数据端口为 64 位，指令仍是 32 位。该模式增加 LD、SD、LWU、六位移位量、整数与乘除 W 操作、LR.D、SC.D 和九种 AMO.D。W 运算与 AMO.W 返回值符号扩展至 64 位。保留状态同时检查地址与宽度。

## 运行验证

准备 GNU Make、GCC、G++、Python 3 和 Verilator 5，在仓库根目录运行。

```bash
make -C hdl test
make -C hdl XLEN=64 test
make -C hdl XLEN=64 report
```

| 配置 | 检查范围 |
| --- | --- |
| C/RTL 同配置逐拍对照 | Verilator 每推进一拍，直接调用仓库同位宽 C 核心推进一拍。比较取指 PC、各级有效位／PC／指令、停顿、冲刷、提交、32 个寄存器、RAM 和陷阱。覆盖独立指令的 N+4 拍、RAW、分支、跳转、访存、原子指令、异常及固定种子整数与乘除程序。 |
| RTL 扩展时序 | 启用 ALU 转发、3 拍乘法、32 拍除法和插入等待的数据 RAM。检查 load-use 停顿、乘除占用 EX 和写事务只被接收一次。 |

比较器在首个差异处退出并打印用例、周期、字段和两侧的值。RV32 与 RV64 产物分别位于 `build/hdl/` 和 `build/hdl64/`。两个测试配置都使用从地址 0 开始的 256 字节小型数据 RAM，RV32 与 RV64 测试的指令窗口分别从 `0x80000000` 和 `0x180000000` 开始，程序以测试平台中编码的指令字提供。

## 时序和接口约定

- IF 用 `fetch_pc` 访问组合指令端口。窗口末地址通过 `imem_end` 通知 CPU 排空流水线。其他无效取指地址通过 `imem_fault` 产生取指访问异常。
- ID 译码并处理 RAW。默认等到 WB 写回，含同拍 WB 到 ID 的旁路。设置 `FORWARD=1` 时，允许 EX/MEM 的 ALU 结果旁路至 ID，未启用 WB_BYPASS 时，load 和原子操作仍等待 WB。EX 重定向后丢弃较年轻的指令。
- `MUL_CYCLES` 和 `DIV_CYCLES` 默认均为 1，与当前 C 模型一致。这两个参数应至少为 1，控制 EX 占用周期。乘除结果使用组合运算符实现，因此增加占用周期本身不会缩短组合路径。
- MEM 执行普通访存的地址检查，WB 执行实际访问。LR 使用 MEM 的一次读，SC 在检查保留后进入写阶段，AMO 在 MEM 读、运算、写。原子访问阻塞后续指令。数据端口由较老的 WB 优先使用，因此 WB 普通访存与 MEM 原子访存相遇时，RTL 会为单端口仲裁插入等待。C 模型允许两次访问发生在同一拍，此情形存在周期差异。
- 数据端按字节寻址。`mem_size` 编码为 0／1／2／3，对应 1／2／4／8 字节（8 字节仅限 RV64）。`mem_rdata` 和 `mem_wdata` 的低字节对应 `mem_addr`，`mem_wstrb` 相对该地址编码。写掩码为零表示读。`mem_valid && mem_ready` 在上升沿完成事务，`mem_fault` 仅在该握手有效，出错的写入不可产生副作用。配置非零 `DATA_LIMIT` 可在 MEM 拦截超出该零基址 RAM 的地址，包括失败 SC 的地址检查。
- `stage_valid` 的低位到高位是 ID、EX、MEM、WB。`stage_pc` 和 `stage_insn` 使用相同顺序，PC 每段 XLEN 位，指令每段 32 位。提交输出在 WB 边沿前有效，`retired` 在边沿后更新。`debug_reg` 选择读出任一整数寄存器。

## 逐拍记录与图表

运行 `make -C hdl report`，打开 `build/hdl/report.html`。同目录的 cycles.csv 保存逐拍信号，summary.csv 每行对应一次运行。compare 和 id 共同标识用例。commit 是本拍提交标志，retired_before 为上升沿前已退休条数，writes 含当前拍接受的写入。

对照配置启用 FORWARD 和 WB_BYPASS，采用顺序取指和单拍乘除。遇到 EX 与 MEM 同时写同一目的寄存器时优先使用较年轻的 EX 结果。加载的消费者等待一拍后进入 EX，再使用 WB 数据。原子操作使用 MEM 完成后的值。定向测试覆盖双源加载相关和较年轻写入覆盖旧加载。

扩展配置仅开启 FORWARD，保留两拍加载相关等待，独立检查硬件。每次读写等待 w 拍时，七指令程序预计用时 46 + 2w 拍。测试覆盖 w 为 0、1、2、3、4、8 的情况，检查写入一次且 x6 为 126。端口冲突序列单独检查旧值 7、新值 14 和两次写入。

### 软硬件逐拍比对

运行 `make -C hdl report` 或 `make -C hdl XLEN=64 report` 后，在对应构建目录打开 `compare.html`。用左右键单步、空格播放，点击时间轴可直接定位。默认用例展示加载依赖。IF 显示推进后的下一取指地址，ID 至 WB 展示有效流水项。停顿和提交在边沿前采样，累计提交数在边沿后读取。

两种位宽都生成日志后，在项目根目录合并为单个离线页面：

```sh
python3 hdl/compare.py build/compare.html 32=build/hdl/trace.log 64=build/hdl64/trace.log
```

每个 PAIR 行包含用例号、周期、用例名和若干组字段名、C 值、RTL 值（十六进制）。省略双方均为零的 RAM 字节。比对失败时保留首次差异所在拍，生成页面后构建仍返回失败。仅断言失败、超时或测试进程异常退出不等于某个字段出现差异。独立硬件测试见 report.html。
