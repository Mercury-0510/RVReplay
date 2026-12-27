"""Build a portable dual-model viewer from HDL_TRACE logs, including failed runs."""
import json
import sys
from pathlib import Path


def read_log(path):
    tests = {}
    for line in path.read_text(encoding="utf-8").splitlines():
        if not line.startswith("PAIR\t"):
            continue
        _, number, cycle, name, *fields = line.split("\t")
        case = tests.setdefault(number, dict(name=name, frames=[]))
        if len(fields) % 3 or int(cycle) != len(case["frames"]) + 1:
            raise ValueError(f"Incomplete trace: {path}, case {number}, cycle {cycle}")
        frame = {}
        for i in range(0, len(fields), 3):
            key, c, rtl = fields[i:i+3]
            frame[key] = c if c == rtl else [c, rtl]
        case["frames"].append(frame)
    if not tests:
        raise ValueError(f"No PAIR records in {path}. Rebuild the comparator with HDL_TRACE=1.")
    return tests


def build(output, sources):
    base = Path(__file__).resolve().parent
    data = {width: read_log(path) for width, path in sources.items()}
    html = (base / "compare.html").read_text(encoding="utf-8")
    disasm = (base.parent / "tools/lib/riscv_disasm.js").read_text(encoding="utf-8")
    output.write_text(html.replace("/*DISASM*/", disasm).replace(
        "/*DATA*/", json.dumps(data, separators=(",", ":")).replace("<", r"\u003c")), encoding="utf-8")


if __name__ == "__main__":
    build(Path(sys.argv[1]), {width: Path(file) for width, file in
                             (arg.split("=", 1) for arg in sys.argv[2:])})
