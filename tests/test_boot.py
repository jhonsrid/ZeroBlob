#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Tests src/vpu/config.c, boot.c and gpio.c: many config.txt files, on one card with real files."""
import os, random, sys, tempfile
from card import Card

tool = os.path.abspath(sys.argv[1])

def fnv(data):
    h = 0xCBF29CE484222325
    for b in data:
        h = (h ^ b) * 0x100000001B3 & 0xFFFFFFFFFFFFFFFF
    return h

rng = random.Random(1)
files = {name: rng.randbytes(size) for name, size in {
    "kernel.img": 100_001, "kernel-test.img": 5_000, "initramfs": 70_001, "initramfs-test": 6_001,
    "second.gz": 1_023, "stub.bin": 700, "big stub.bin": 40_000, "bcm2708-rpi-zero.dtb": 100,
    "new/kernel.img": 3_000, "new/bcm2708-rpi-zero.dtb": 100, "new/initramfs": 900,
    "halfway/kernel.img": 3_000, "upstream/kernel.img": 2_000,
    "upstream/bcm2708-rpi-zero.dtb": 100, "dtb/bcm2835-rpi-zero.dtb": 100}.items()}
files |= {"cmdline.txt": b"root=/dev/mmcblk0p2 rootwait\nsecond line", "other.txt": b"other",
          "new/cmdline.txt": b"new one\r\n", "long.txt": b"y" * 3000,
          "extra.txt": b"test=included\n[none]\ntest=no\ninclude nothing.txt\n",
          "loop.txt": b"test=loop\ninclude loop.txt\n"}

def loaded(at, *names):
    data = b"".join(files[n] + b"\0" * (-len(files[n]) % 4 if len(names) > 1 or n.startswith("init")
                                         or n.startswith("new/init") else 0) for n in names)
    return f"{at:08x} {len(data)} {fnv(data):016x}"

NOTHING = f"00000000 0 {fnv(b''):016x}"
def at_top(megabytes, size):
    return ((megabytes << 20) - 0x10000 - size - 512) & ~4095

checks = 0
def expect(card, config, logs=(), /, **want):
    global checks
    said, log = card.boot(config)
    for key, value in want.items():
        assert said.get(key) == value, f"\n{config}\n{key}: {said.get(key)!r}, not {value!r}\n{log}"
        checks += 1
    for text in logs:
        assert text in log, f"\n{config}\n{text!r} isn't in the log:\n{log}"
        checks += 1
    return said

def tests(config, *want):
    expect(card, config, test=list(want))

with tempfile.TemporaryDirectory() as tmp:
    card = Card(tool, tmp, files)

    # No config.txt: as before.
    expect(card, None, config="0", arm="508", gpu="1fc00000", initrd=NOTHING, stub="0", tags="1",
           kernel=loaded(0x8000, "kernel.img"), cmdline="root=/dev/mmcblk0p2 rootwait")
    # Memory.
    expect(card, "", config="1", arm="496", gpu="1f000000")
    expect(card, "gpu_mem=64", arm="448", gpu="1c000000")
    expect(card, "gpu_mem=64\ngpu_mem_512=128\ngpu_mem_256=100", ["gpu_mem_256=100"], arm="384")
    expect(card, "gpu_mem=4", arm="496")
    expect(card, "gpu_mem=5000", arm="64")
    expect(card, "gpu_mem=-1", arm="496")
    expect(card, "gpu_mem=nonsense", arm="496")
    expect(card, "total_mem=256", arm="240", gpu="1f000000")
    expect(card, "total_mem=1", arm="112")
    expect(card, "total_mem=1024", arm="496")
    # The kernel and command line.
    expect(card, "kernel=kernel-test.img", kernel=loaded(0x8000, "kernel-test.img"))
    expect(card, "kernel=/KERNEL-TEST.IMG   # yes", kernel=loaded(0x8000, "kernel-test.img"))
    expect(card, "kernel_address=0x200000", kernel=loaded(0x200000, "kernel.img"))
    expect(card, "kernel_old=1\ndisable_commandline_tags=1", kernel=loaded(0, "kernel.img"), tags="0")
    expect(card, "kernel=missing.img", ["no missing.img"], loaded="0")
    expect(card, "kernel_address=0x7fffffff", ["can't load"], loaded="0")
    expect(card, "kernel_address=0x8001", ["can't load"], loaded="0")
    expect(card, "cmdline=other.txt", cmdline="other")
    expect(card, "cmdline=missing.txt", cmdline="")
    expect(card, "cmdline=long.txt", cmdline="y" * 1023)
    # initramfs.
    one, both = loaded(0, "initramfs")[8:], ("initramfs", "second.gz")
    top = f"{at_top(496, 70_004):08x}"
    expect(card, "initramfs initramfs followkernel", initrd=top + one)
    expect(card, "initramfs initramfs 0x00800000", initrd="00800000" + one)
    expect(card, "initramfs initramfs 0", initrd=top + one)
    expect(card, "ramfsfile=initramfs\nramfsaddr=0x800000", initrd="00800000" + one)
    expect(card, "initramfs initramfs,second.gz 0x800000", initrd=loaded(0x800000, *both))
    expect(card, "initramfs initramfs,missing 0x800000", ["no missing"], initrd=NOTHING, loaded="1")
    expect(card, "initramfs initramfs 0x9000", ["no room"], initrd=NOTHING, loaded="1")
    expect(card, "auto_initramfs=1", initrd=top + one)
    expect(card, "auto_initramfs=1\nkernel=kernel-test.img",
           initrd=loaded(at_top(496, 6_004), "initramfs-test"))
    expect(card, "auto_initramfs=0", initrd=NOTHING)
    # os_prefix.
    new = dict(kernel=loaded(0x8000, "new/kernel.img"), cmdline="new one",
               initrd=loaded(at_top(496, 900), "new/initramfs"))
    expect(card, "os_prefix=new/\nauto_initramfs=1", **new)
    expect(card, "os_prefix=halfway/", ["ignored"], kernel=loaded(0x8000, "kernel.img"))
    expect(card, "os_prefix=halfway/\ndevice_tree=", kernel=loaded(0x8000, "halfway/kernel.img"))
    expect(card, "os_prefix=new/\ncmdline=/other.txt", cmdline="other")
    expect(card, "upstream_kernel=1", kernel=loaded(0x8000, "upstream/kernel.img"))
    # NetBSD's: only the original Linux's name for the device tree, and the rest is outside the prefix.
    expect(card, "upstream_kernel=1\nos_prefix=dtb/\ncmdline=../cmdline.txt\nkernel=/kernel7.img\n"
           "[pi0]\nkernel=/kernel.img\n[pi0w]\nkernel=/kernel.img\n[all]",
           ["can't use dtb/bcm2835-rpi-zero.dtb"], kernel=loaded(0x8000, "kernel.img"),
           cmdline="root=/dev/mmcblk0p2 rootwait")
    # The ARM stub.
    expect(card, "armstub=stub.bin", stub="1")
    expect(card, "armstub=big stub.bin", stub="0")
    expect(card, "armstub=stub.bin\nkernel_old=1", ["on top of the kernel"], stub="0")

    # Lines.
    tests("test=a\n  test = b  \n\ttest=c # why\r\ntest=d#e\n#test=f\n # test=g\ntest=h=i,j=k\ntest=",
          "a", "b", "c", "d#e", "h=i,j=k", "")
    tests("test:0=a\ntest:1=b\ntesting=c\nTEST=d", "a")
    tests("test=" + "z" * 200 + "\ntest=after", "z" * 93, "after")
    tests("test=a\ninclude extra.txt\ntest=b\n[all]\ntest=c", "a", "included", "c")
    expect(card, "include extra.txt\ninclude missing.txt\n[all]\ninclude missing2.txt",
           ["can't include missing2.txt"], test=["included"])
    tests("include loop.txt\ntest=end", *["loop"] * 4, "end")
    # Filters: each of these, then a line that it does or doesn't let through.
    for yes in ("all", "ALL", "pi0", "Pi0", "board-type=0x9", "board-type=9", "0x12345678", "gpio4=1",
                "gpio5=0", "EDID=DEL-DELL_U2422H", "edid=del-dell_u2422h", "HDMI:0", "partition=2",
                "partition>1", "partition<3", "boot_partition=1", "cust_otp1=6", "cust_otp1&2",
                "cust_otp1&0x3=2", "boot_count=0"):
        tests(f"[{yes}]\ntest=1", "1")
    for no in ("none", "pi1", "pi02", "pi0w", "pi4", "cm4", "pi9", "nonsense", "", "board-type=8", "0x12345679",
               "gpio4=0", "gpio5=1", "EDID=DEL", "HDMI:1", "partition=1", "partition>2", "partition<2",
               "cust_otp1=5", "cust_otp1&1", "cust_otp1&0x3=3", "cust_otp0&1", "tryboot", "gpio99=1",
               "partition", "partition=", "partition=2x"):
        tests(f"[{no}]\ntest=1\n[all]\ntest=2", "2")
    tests("[pi4]\ntest=1\n[pi0]\ntest=2\n[gpio4=0]\ntest=3\n[pi0]\ntest=4\n[gpio4=1]\ntest=5", "2", "5")
    tests("[EDID=X]\ntest=1\n[pi0]\ntest=2\n[all]\ntest=3", "3")

    # Pins.
    said = expect(card, "gpio=17=op,dh", gpio=["1"])
    assert said["write"] == ["1c 00020000", "04 00200000"], said["write"]
    said = expect(card, "gpio=0-1,40=a2,pu", gpio=["1"])
    assert said["write"] == ["00 00000006", "00 00000036", "10 00000006", "94 00000002",
                             "98 00000003", "9c 00000100"], said["write"]
    for bad in ("54=op", "1-0=op", "-1=op", "1=", "1", "1=a6", "1=op,", "1=opdh", "1,=op", "x=op", "", "1=op,zz"):
        said = expect(card, f"gpio={bad}", gpio=["0"])
        assert not said["write"], (bad, said["write"])

    # The one that comes with Raspberry Pi OS, if we have it.
    real = os.path.join(os.path.dirname(tool), "../../captures/default.tar.gz")
    if os.path.exists(real):
        import tarfile
        with tarfile.open(real) as t:
            text = t.extractfile("default/boot/config.txt").read().decode()
        said, log = card.boot(text)
        assert said["arm"] == "496" and said["loaded"] == "1" and said["initrd"].endswith(one)
        assert "camera_auto_detect=1 has no effect" in log and "otg_mode" not in log and \
            "dwc2" not in log and "nospi10" not in log
        checks += 1
print(f"boot: {checks} things right")
