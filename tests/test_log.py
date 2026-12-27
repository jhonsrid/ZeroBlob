# The firmware's log in RAM, as tools/firmware-report.py reads it.
import importlib.util
import subprocess
import sys

spec = importlib.util.spec_from_file_location("report", "tools/firmware-report.py")
report = importlib.util.module_from_spec(spec)
sys.dont_write_bytecode = True
spec.loader.exec_module(report)

def lines(n):
    subprocess.run(["build/tests/test_log", "build/tests/log.bin", str(n)], check=True)
    with open("build/tests/log.bin", "rb") as f:
        return report.decode(f.read()).splitlines()

want = lambda i: f"[{i * 1001 // 1000000:5}.{i * 1001 // 1000 % 1000:03}] line {i}, in two parts {i:08x}"
assert lines(0) == []
assert lines(3) == [want(i) for i in range(3)]
got = lines(5000)                           # more than there's room for: the end, from the start of a line
assert 500 < len(got) < 1000 and got == [want(i) for i in range(5000 - len(got), 5000)], got[:3]
assert report.decode(b"\0" * 32768) is None
private = "mailbox: tag 00010004: 12345678 00000000 \nmailbox: tag 00000001: 1 \nKernel command line: smsc95xx.macaddr=B8:27:EB:12:34:56\n"
shown = report.hide(private)
assert "12345678" not in shown and "12:34:56" not in shown and "tag 00000001: 1" in shown, shown
print("log: kept, read back, and private things left out: right")
