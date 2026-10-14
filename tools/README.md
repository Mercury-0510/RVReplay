# Python 轨迹工具

工具只依赖 Python 3 标准库。先按 [README](../README.md) 构建模拟器，再在项目根目录运行。轨迹功能需要 `ENABLE_TRACE=ON`（默认开启）。

## 阶段日志转 CSV

```bash
mkdir -p out
./build/sim programs/testcode/prebuilt/rv64/diff_smoke.elf --stop-pc test_done --stage-trace > out/trace.log
python3 tools/trace_csv.py out/trace.log -o out/trace.csv
```

`trace_csv.py` 只接受原始阶段日志，只输出 CSV，不提供 JSONL 转换、HTML 展示或轨迹比较。
CSV 列固定为 `cycle,stage,pc,insn`，按周期和 IF/ID/EX/MEM/WB 阶段顺序排列；PC 和机器码为十六进制字符串。
空行及 `clock = ..., retired = ...` 汇总行会跳过；无法识别的行、无效数值、重复周期/阶段和没有事件的输入会报错。
输出目录自动创建，同名输出文件会覆盖。退出码：0 成功，2 输入或使用错误。

阶段日志只记录指令所在阶段，不包含寄存器写回值、内存写入值等提交结果。WB 事件也可能是异常指令，不能直接当作退休数。

## 提交结果差分（Spike）

`sim IMAGE --trace-json FILE` 输出独立的提交/异常JSONL，包含寄存器与内存写回。
它与上面的阶段日志是两种格式，不能传给 `trace_csv.py`。
使用 Spike 作为参考模型做架构状态差分：

```bash
python3 tools/spike_compare.py
```

脚本使用仓库提交的 `programs/testcode/prebuilt/rv64/diff_smoke.elf`：模拟器与 Spike 跑同一个 ELF，逐条比较正常
退休事件的 PC、指令、寄存器写回、load 地址与内存写，并在末尾做负向检查。Spike 从 `PATH`
查找，`--sim` 默认为 `build/sim`，两者都可用参数覆盖。脚本自己解析 ELF 符号表定位
`test_done`/`tohost`，不需要交叉工具链；Spike 需要以 `--enable-commitlog` 构建。
当前差分覆盖部分 RV32/RV64IM 正常提交，不覆盖 CSR、原子指令、异常、中断或特权级切换。

工具测试已注册到 CTest，运行命令见 [README](../README.md)。

RV32 差分使用对应构建与镜像：

```bash
python3 tools/spike_compare.py --sim build-rv32/sim --elf programs/testcode/prebuilt/rv32/diff_smoke.elf
```

工具根据 ELF 位宽选择 Spike ISA。
