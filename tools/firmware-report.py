#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Run on the Pi, in Linux: what has our firmware been doing, is it still answering, and does 3D work?

    sudo python3 /boot/firmware/firmware-report.py

It writes firmware-report.txt beside itself, for reading on another computer. The serial number and MAC
address are left out. If check-3d.py is beside it, that's tried too.
"""
import array
import mmap
import os
import re
import struct
import subprocess
import sys
import time

LOG_ADDRESS, LOG_SPACE, LOG_MAGIC = 0x1FFB8000, 32 << 10, 0x474F4C46    # as in src/vpu/uart.h

def decode(raw):
    """The log's text, oldest first; None if there isn't one."""
    magic, written = struct.unpack_from("<II", raw)
    if magic != LOG_MAGIC:
        return None
    ring = raw[8:LOG_SPACE]
    if written <= len(ring):
        text = ring[:written]
    else:
        at = written % len(ring)
        text = (ring[at:] + ring[:at]).partition(b"\n")[2]      # it starts in the middle of a line
    return text.decode("ascii", "replace")

def hide(text):
    """Without what says which board this is, or which monitor."""
    text = re.sub(r"(tag 000(?:10003|10004|30020|30023|30021|50001):).*", r"\1 (left out)", text)
    text = re.sub(r"(?i)\b([0-9a-f]{2}:){5}[0-9a-f]{2}\b", "(MAC address)", text)
    return re.sub(r"(?i)(serial(?: ?number)?\s*[:=]\s*)\S+", r"\1(left out)", text)

def read_log():
    problem = ""
    for name in ("/dev/mem", "/dev/vc-mem"):
        try:
            fd = os.open(name, os.O_RDONLY | os.O_SYNC)
            try:
                with mmap.mmap(fd, LOG_SPACE, mmap.MAP_SHARED, mmap.PROT_READ, offset=LOG_ADDRESS) as m:
                    text = decode(m[:])
            finally:
                os.close(fd)
            return text if text is not None else "(there's no log there: is it the newest bootcode.bin?)"
        except OSError as e:
            problem += f"({name}: {e}) "
    return problem

def ask(tag, *values):
    """Ask the firmware something, as Linux does. Only for tags that change nothing."""
    import fcntl
    message = array.array("I", [0, 0, tag, len(values) * 4, 0, *values, 0])
    message[0] = len(message) * 4
    start = time.monotonic()
    try:
        with open("/dev/vcio", "rb") as f:
            fcntl.ioctl(f, 0xC0006400 | struct.calcsize("P") << 16, message, True)
        answer = " ".join(f"{v:08x}" for v in message[5:-1]) + f" (status {message[1]:08x})"
    except OSError as e:
        answer = f"no answer: {e}"
    return f"{answer}, after {(time.monotonic() - start) * 1000:.0f} ms"

def file(name):
    try:
        with open(name) as f:
            return f.read().strip()
    except OSError as e:
        return str(e)

def run(*command):
    try:
        p = subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=60)
        return p.stdout.strip()
    except (OSError, subprocess.SubprocessError) as e:
        return str(e)

def state():
    power = "/sys/bus/platform/devices/20c00000.v3d/power/"
    return "\n".join((f"Version:  {ask(1, 0)}", f"3D power: {ask(0x00030030, 11, 0)}",
                      f"Linux says that 3D is {file(power + 'runtime_status')}",
                      "Domains:", file("/sys/kernel/debug/pm_genpd/pm_genpd_summary")))

def main():
    if os.geteuid():
        sys.exit("This needs sudo.")
    here = os.path.dirname(os.path.abspath(__file__))
    parts = []
    def part(title, text):
        parts.append(f"===== {title}\n{hide(text or '(nothing)')}\n")
        print(title)
    part("Up for", file("/proc/uptime") + "\n" + file("/proc/version"))
    part("The firmware's log, before", read_log())
    part("State, before", state())
    check = os.path.join(here, "check-3d.py")
    if os.path.exists(check):
        for i in (1, 2):
            part(f"3D, try {i}", run(sys.executable, check))
            part(f"State after try {i}", state())
    part("The firmware's log, after", read_log())
    kernel = [l for l in run("dmesg").splitlines() if "command line" not in l]
    part("Linux's log", "\n".join(kernel[-400:]))
    out = os.path.join(here, "firmware-report.txt")
    with open(out, "w") as f:
        f.write("\n".join(parts))
        f.flush()
        os.fsync(f.fileno())
    print("Written to", out)

if __name__ == "__main__":
    main()
