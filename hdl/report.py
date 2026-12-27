"""Generate CSV and a self-contained timing report from successful HDL runs."""
import csv
from html import escape
from itertools import groupby
from pathlib import Path
import sys

out = Path(sys.argv[1])
fields = "compare id wait cycle raw mem ex flush commit writes retired_before name".split()
rows = [r[1:] for r in csv.reader(sys.stdin) if r and r[0] == "TRACE"]
if not rows:
    raise SystemExit("No HDL traces")
summary, detail, sweep = [], [], []
for key, group in groupby(rows, lambda row: row[:2]):
    sample = list(group)
    last = sample[-1]
    totals = [sum(int(r[i]) for r in sample) for i in range(4, 9)]
    summary.append([*last[:4], *totals, last[9], last[-1]])
    if last[-1] == "latency sweep":
        sweep.append((int(last[2]), len(sample)))
        if last[2] == "2":
            detail = sample

for filename, header, data in [
    ("cycles.csv", fields, rows),
    ("summary.csv", "compare id wait cycles raw mem ex flush commits writes name".split(), summary),
]:
    with (out / filename).open("w", newline="") as stream:
        writer = csv.writer(stream)
        writer.writerow(header)
        writer.writerows(data)

html = ["""<!doctype html><meta charset="utf-8"><title>RVReplay HDL</title>
<style>body{font:16px system-ui;color:#153950;max-width:1050px;margin:3em auto}
b,i{display:inline-block;background:#057b75;height:16px;margin:1px}
span{display:inline-block;width:100px}td,th{padding:5px 9px;text-align:left}
tr:nth-child(even){background:#eef5f6}</style>
<h1>RVReplay · RV{width}IMA 硬件验证</h1><h2>访存等待与程序总周期</h2>"""]
if (out / "compare.html").exists():
    html[0] = html[0].replace("<h2>", '<p><a href="compare.html">打开 C 核与 RTL 逐拍比对</a></p><h2>', 1)
for w, cycles in sorted(sweep):
    html.append(f"<div><span>等待 {w} 拍</span><b style='width:{cycles*10}px'></b> {cycles} 拍</div>")
html.append("<h2>七指令程序逐拍信号</h2><p>每次访存等待 2 拍。每格一拍，悬停显示周期。</p>")
for label, index in [("相关", 4), ("访存", 5), ("执行", 6), ("提交", 8)]:
    html.append(f"<div><span>{label}</span>")
    for r in detail:
        color = "#057b75" if int(r[index]) else "#e3ebef"
        html.append(f"<i title='{r[3]}' style='width:15px;background:{color}'></i>")
    html.append("</div>")
html.append("<h2>全部用例</h2><p>对照 1 表示 C 与 RTL 逐拍比较，0 表示硬件独立测试。</p><table><tr>")
for title in "对照 编号 等待 总拍 相关 访存 执行 冲刷 提交 写入 用例".split():
    html.append(f"<th>{title}</th>")
html.append("</tr>")
for row in summary:
    html.append("<tr>" + "".join(f"<td>{escape(str(v))}</td>" for v in row) + "</tr>")
(out / "report.html").write_text("".join(html).replace("{width}", sys.argv[2] if len(sys.argv)>2 else "32") + "</table>", encoding="utf-8")
