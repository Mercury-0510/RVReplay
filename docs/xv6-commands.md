# xv6 指令清单

适用于本项目当前固定版本的 xv6。以下是 shell 命令，在启动出现 `$` 后输入。

## 常用命令

| 命令示例 | 用途 |
| --- | --- |
| `ls` / `ls /` | 列出当前目录 / 根目录内容 |
| `cat README` | 显示文件内容 |
| `echo hello` | 输出文字 |
| `mkdir demo` | 创建目录 |
| `cd demo` / `cd /` | 切换目录（shell 内置命令） |
| `rm a.txt` | 删除文件，也可删除空目录；不支持 `-r` |
| `ln a.txt b.txt` | 创建硬链接 |
| `grep hello a.txt` | 查找包含匹配内容的行 |
| `wc a.txt` | 统计行数、单词数、字节数 |
| `kill 3` | 终止指定 PID 的进程 |
| `sh` | 启动一个新的 shell |

切换到子目录后，可用 `/ls`、`/cat` 等绝对路径运行根目录中的程序；当前 shell 不会自动搜索 `PATH`。

## Shell 用法

| 示例 | 用途 |
| --- | --- |
| `echo hello > a.txt` | 创建或覆盖文件 |
| `cat < a.txt` | 从文件读取输入 |
| `cat README \| wc` | 管道：将前一命令的输出交给后一命令 |
| `echo one; echo two` | 顺序执行两条命令 |
| `echo hello &` | 后台执行 |

当前 shell 不支持常见的引号处理、变量展开和文件名通配符。`>>` 虽可解析，但未实现真正的追加写入，不要按 Linux 的追加语义使用。

## 测试与系统程序

| 命令 | 用途 |
| --- | --- |
| `forktest` | 测试进程创建 |
| `stressfs` | 文件系统压力测试 |
| `usertests` | 运行用户态测试集；`usertests copyin` 可指定用例 |
| `grind` | 综合压力测试 |
| `zombie` | 演示僵尸进程 |
| `init` | 启动时自动运行，负责启动 shell，通常不用手动执行 |

当前镜像不包含 `pwd`、`cp`、`mv`、`touch`、`ps`、`clear` 等命令。按 Ctrl-C 退出模拟器。Ctrl-P 发送到 xv6 后会打印进程信息，宿主终端使用行缓冲时还需按 Enter。

已有验收记录覆盖 `echo`、`ls`、`cat` 和文件写入读回；其余命令列出的是镜像内的程序，不代表全部已验证。`mkdir` 后 `ls` 无输出的问题仍待定位，完整 `usertests` 尚未通过验证。启动方法与记录见 [xv6 启动验收](xv6-console.md)。
