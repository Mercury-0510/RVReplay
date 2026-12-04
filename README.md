# riscv-sim

用 C 编写的 RISC-V 五级流水线模拟器。支持 RV32IMA / RV64IMA、M/S/U 特权级和 RV64 Sv39 分页，可在浏览器逐拍观察 CPU 状态。

## 快速开始

### 构建

需要 CMake 3.20+ 和 GCC 或 Clang。模板启用了轨迹采集，需要 zlib 开发库。以下命令在项目根目录执行。

```bash
cmake -S . -B build \
  -DCMAKE_BUILD_TYPE=Release \
  -DRISCV_XLEN=64 \
  -DENABLE_TRACE=ON \
  -DBUILD_TESTING=OFF
cmake --build build -j4
```

| 构建选项 | 默认值 | 用途 |
| --- | --- | --- |
| `CMAKE_BUILD_TYPE` | 未指定 | `Release` 适合日常运行和启动 xv6，`Debug` 适合调试 |
| `RISCV_XLEN` | `64` | 选择 RV32 或 RV64，运行时使用对应位宽的镜像 |
| `ENABLE_TRACE` | `ON` | 编译 RVT 采集功能。设为 `OFF` 可省去 zlib 依赖 |
| `BUILD_TESTING` | `OFF` | 构建并注册 CTest 测试。启用时需要 Python 3 |

### 运行示例

RV32 和 RV64 各有一个预编译的 `riscv_tests.elf`，从入口依次运行该位宽的整套客户机测试。

```bash
./build/simulator programs/testcode/prebuilt/rv64/riscv_tests.elf --stop-pc test_done
```

全部用例通过时输出 `status=complete`。RV64 目录还附带 [Donut UART 动画](programs/testcode/prebuilt/rv64/donut.elf)，改编自 [Andy Sloane 的定点实现](https://www.a1k0n.net/2021/01/13/optimizing-donut.html)。

## simulator 选项

用法为 `./build/simulator IMAGE [OPTIONS]`。镜像可以是与构建位宽匹配的 ELF，或小端裸二进制。

| 运行选项 | 默认值 | 用途 |
| --- | --- | --- |
| `--stop-pc 位置` | 未设置 | 指定指令退休后停止，接受地址或 ELF 符号 |
| `--max-cycles N` | `100000` | 设置模拟周期上限 |
| `--base ADDRESS` | `0x80000000` | 设置裸镜像的装载地址。ELF 使用自身的地址 |
| `--ram-size BYTES` | 裸镜像 1 MiB，ELF 按需分配且至少 1 MiB | 指定 RAM 大小，最多 256 MiB |
| `--disk FILE` | 未挂载 | 挂载已有的磁盘镜像，默认将写入保存到该文件 |
| `--disk-readonly` | 关闭 | 以只读方式挂载 `--disk` 指定的磁盘 |
| `--throttle CPS` | `0`（全速） | 限制每秒运行的模拟周期数 |
| `--branch-predictor MODE` | `2bit` | 选择 `none`、`static`（后向跳转、前向顺序）、`1bit` 或 `2bit` |
| `--trace FILE` | 不记录 | 写入 `.rvt` 逐拍轨迹，需要 `ENABLE_TRACE=ON` |
| `--help` | — | 显示用法 |

## 回放流水线

[在 GitHub Pages 打开回放页](https://mercury-0510.github.io/riscv-sim/)

![流水线回放界面](docs/pic/trace_view_window.png)

```bash
mkdir -p out/traces
./build/simulator programs/testcode/prebuilt/rv64/riscv_tests.elf \
  --stop-pc test_smoke_done --trace out/traces/cpu-trace.rvt
```

用浏览器打开本地的 `tools/trace_view.html`，导入生成的 RVT。沿时间轴可以查看每拍的流水段指令、停顿、冲刷、寄存器变化和 CPI。导入 ELF 可补全汇编列表。 [回放与反汇编说明](tools/README.md#cpu-数据通路回放)

## 启动 xv6

使用 RV64 Release 构建。首次启动时复制文件系统镜像。

```bash
mkdir -p out/xv6/run
cp programs/xv6/prebuilt/fs.img out/xv6/run/fs.img
```

之后直接运行下面的命令，磁盘写入会保存在 `out/xv6/run/fs.img`。

```bash
./build/simulator programs/xv6/prebuilt/kernel.elf --disk out/xv6/run/fs.img \
  --ram-size 134217728 --max-cycles 20000000000
```

看到 `$` 后即可输入命令。录制轨迹时先创建 `out/traces/`，再在启动命令末尾加上 `--trace out/traces/xv6.rvt`。按 Ctrl+C 后等宿主终端提示符返回，再导入轨迹。可用 `gzip -t out/traces/xv6.rvt` 检查压缩数据。 [xv6 补丁](programs/xv6/README.md)

## 运行产物

| 目录 | 内容 |
| --- | --- |
| `out/traces/` | RVT 回放文件，Spike 差分的轨迹放在 `spike/` 子目录 |
| `out/xv6/` | `run/` 存放可写磁盘和运行记录，`source/` 存放自行构建时检出的源码，`logs/` 存放专项验证日志 |
| `out/spike/` | Spike 差分日志和结果 |

## 测试

安装 Python 3 后，开启 CTest 回归测试。

```bash
cmake -S . -B build -DBUILD_TESTING=ON
cmake --build build -j4
ctest --test-dir build --output-on-failure
```

[Spike 差分](tools/README.md#提交结果差分spike)可另行运行，需要 Spike 和轨迹采集支持。

## 代码导读

CPU 流水线、CSR 和 MMU 在 `src/riscvsim/core/`，装载器、总线和外设在 `src/riscvsim/system/`。 [CPU 核心](src/riscvsim/core/) · [系统设备](src/riscvsim/system/)
