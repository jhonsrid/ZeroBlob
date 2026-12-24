#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Save what Broadcom's firmware told Linux, to compare ours with.

Run on the Pi, on Raspberry Pi OS with Broadcom's firmware:

    sudo python3 capture-reference.py NAME

It makes NAME.tar.gz here: the device tree, command line, clocks, pins, mailbox answers and
config.txt, and the .dtb and overlays that the firmware started from. It only reads. NAME says which
config.txt it was, such as "default".

The board's serial numbers, machine ID and MAC address are replaced with zeros. Have a look through the text files
before publishing one, all the same: config.txt and the command line may have something private.
"""
import array, errno, fcntl, glob, io, os, re, struct, subprocess, sys, tarfile

VCIO = "/dev/vcio"
REQUEST = 3 << 30 | struct.calcsize("P") << 16 | 100 << 8      # _IOWR(100, 0, char *)

class Refused(Exception):
    """The firmware said that the whole message was bad."""

def ask(tag, request=(), size=0):
    """One property tag. Returns its answer as words, or None if the firmware left it unanswered."""
    words = max(size, 4 * len(request), 4) // 4
    values = list(request) + [0] * (words - len(request))
    message = array.array("I", [4 * (words + 6), 0, tag, 4 * words, 0, *values, 0])
    with open(VCIO, "rb", buffering=0) as f:
        try:
            fcntl.ioctl(f, REQUEST, message, True)
        except OSError as e:
            if e.errno == errno.EINVAL:     # how Linux passes that on
                raise Refused from None
            raise
    if message[1] != 0x80000000 or not message[4] & 0x80000000:
        return None
    return message[5:5 + min(words, ((message[4] & 0x7FFFFFFF) + 3) // 4)]

def gencmd(command):
    """What "vcgencmd COMMAND" prints."""
    text = command.encode() + b"\0"
    text += b"\0" * (-len(text) % 4)
    try:
        answer = ask(0x00030080, (0, *struct.unpack(f"{len(text) // 4}I", text)), 1024)
    except Refused:
        return "refused"
    if answer is None:
        return "not answered"
    return answer[1:].tobytes().split(b"\0")[0].decode(errors="replace")

# Only tags that read. Left out: the serial number and MAC address (used below, to remove them), and
# the EDID, which has the monitor's serial number.
TAGS = [("firmware revision", 0x00000001, [()], 4), ("firmware variant", 0x00000002, [()], 4),
        ("firmware hash", 0x00000003, [()], 20), ("board model", 0x00010001, [()], 4),
        ("board revision", 0x00010002, [()], 4), ("ARM memory", 0x00010005, [()], 8),
        ("GPU memory", 0x00010006, [()], 8), ("clocks", 0x00010007, [()], 128),
        ("power state", 0x00020001, [(i,) for i in range(9)], 8),
        ("power timing", 0x00020002, [(i,) for i in range(9)], 8),
        ("clock state", 0x00030001, [(i,) for i in range(1, 17)], 8),
        ("clock rate", 0x00030002, [(i,) for i in range(1, 17)], 8),
        ("clock maximum", 0x00030004, [(i,) for i in range(1, 17)], 8),
        ("clock minimum", 0x00030007, [(i,) for i in range(1, 17)], 8),
        ("clock measured", 0x00030047, [(i,) for i in range(1, 17)], 8),
        ("voltage", 0x00030003, [(i,) for i in range(1, 5)], 8),
        ("voltage maximum", 0x00030005, [(i,) for i in range(1, 5)], 8),
        ("voltage minimum", 0x00030008, [(i,) for i in range(1, 5)], 8),
        ("temperature", 0x00030006, [(0,)], 8), ("turbo", 0x00030009, [(0,)], 8),
        ("temperature limit", 0x0003000A, [(0,)], 8),
        ("domain state", 0x00030030, [(i,) for i in range(1, 24)], 8),
        ("throttled", 0x00030046, [()], 4), ("displays", 0x00040013, [()], 4),
        ("screen size", 0x00040003, [()], 8), ("framebuffer size", 0x00040004, [()], 8),
        ("depth", 0x00040005, [()], 4), ("pixel order", 0x00040006, [()], 4),
        ("alpha mode", 0x00040007, [()], 4), ("pitch", 0x00040008, [()], 4),
        ("offset", 0x00040009, [()], 8), ("overscan", 0x0004000A, [()], 16),
        ("DMA channels", 0x00060001, [()], 4),
        ("not a real tag", 0x0003FFFF, [(0x12345678,)], 8)]
COMMANDS = ["version", "get_config int", "get_config str", "measure_volts core",
            "measure_volts sdram_c", "measure_volts sdram_i", "measure_volts sdram_p",
            "get_mem arm", "get_mem gpu", "display_power"]

def mailbox_report():
    lines = []
    for name, tag, requests, size in TAGS:
        for request in requests:
            try:
                answer = ask(tag, request, size)
                shown = "not answered" if answer is None else " ".join(f"{w:08x}" for w in answer)
            except Refused:
                shown = "refused"
            lines.append(f"{tag:08x} {name}{''.join(f' {r}' for r in request)}: {shown}")
    for command in COMMANDS:
        lines.append(f"\n$ {command}\n{gencmd(command)}")
    return "\n".join(lines) + "\n"

def secrets():
    """Ways that the serial numbers and MAC address may be written, as bytes in lower case."""
    found = set()
    # The firmware puts it in the device tree too.
    serial = int((read("/proc/device-tree/serial-number") or b"0").strip(b"\0\n") or b"0", 16)
    if not serial:
        try:
            answer = ask(0x00010004, (), 8)
            serial = answer[0] | answer[1] << 32 if answer else 0
        except Refused:
            pass
    if serial:
        low, high = serial & 0xFFFFFFFF, serial >> 32
        found |= {f"{high:08x}{low:08x}".encode(), f"{low:08x}".encode(),
                  struct.pack("<I", low), struct.pack(">I", low)}
        # The usual MAC address is made from the end of the serial number.
        macs = [bytes([0xB8, 0x27, 0xEB]) + struct.pack(">I", low)[1:]]
    else:
        sys.exit("Couldn't find the board's serial number, so it couldn't be removed.")
    # Newer firmware has these too: a longer serial number, and an ID made from it.
    for name in ("rpi-serial64", "rpi-machine-id"):
        value = (read(f"/proc/device-tree/chosen/{name}") or b"").strip(b"\0\n").lower()
        if len(value) >= 16:
            found |= {value, value[:8]} if name == "rpi-serial64" else {value}
    try:
        mac = ask(0x00010003, (), 8)
    except Refused:
        mac = None
    if mac:
        macs.append(mac.tobytes()[:6])
    for m in macs:
        if any(m):
            found |= {m, m.hex().encode(), m.hex(":").encode(), m.hex("-").encode()}
    return sorted((s for s in found if s.strip(b"\0") and s.strip(b"0")), key=len, reverse=True)

def clean(data, private):
    for s in private:
        # Zeros of the same length, so that the device tree stays valid.
        zero = b"0" if re.fullmatch(rb"[0-9a-f:-]+", s) else b"\0"
        data = re.sub(re.escape(s), lambda m: zero * len(m.group()), data, flags=re.IGNORECASE)
    return data

def output_of(*command):
    try:
        return subprocess.run(command, capture_output=True, check=True).stdout
    except (OSError, subprocess.CalledProcessError):
        return None

def read(path):
    try:
        with open(path, "rb") as f:
            return f.read()
    except OSError:
        return None

def main():
    if len(sys.argv) != 2 or not re.fullmatch(r"[\w.-]+", sys.argv[1]):
        sys.exit(__doc__)
    if os.geteuid():
        sys.exit("This needs sudo.")
    name = sys.argv[1]
    boot = next((d for d in ("/boot/firmware", "/boot") if os.path.exists(f"{d}/config.txt")), None)
    if not boot:
        sys.exit("No config.txt in /boot/firmware or /boot.")
    private = secrets()
    files = {"device-tree.dtb": read("/sys/firmware/fdt"), "cmdline": read("/proc/cmdline"),
             "iomem": read("/proc/iomem"), "kernel-version": read("/proc/version"),
             "clocks": read("/sys/kernel/debug/clk/clk_summary"),
             "pins": output_of("pinctrl") or output_of("raspi-gpio", "get"),
             "mailbox": mailbox_report().encode()}
    for path in ["config.txt", "cmdline.txt", *(os.path.relpath(p, boot) for pattern in
                 ("bcm2708*.dtb", "bcm2835*.dtb", "overlays/*") for p in glob.glob(f"{boot}/{pattern}"))]:
        files[f"boot/{path}"] = read(f"{boot}/{path}")
    with tarfile.open(f"{name}.tar.gz", "w:gz") as tar:
        for path, data in files.items():
            if data is None:
                print(f"Couldn't read {path}, so it's left out")
                continue
            data = clean(data, private)
            info = tarfile.TarInfo(f"{name}/{path}")
            info.size, info.mode = len(data), 0o644
            tar.addfile(info, io.BytesIO(data))
    print(f"{name}.tar.gz is ready")

if __name__ == "__main__":
    main()
