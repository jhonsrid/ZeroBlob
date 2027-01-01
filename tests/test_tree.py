#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Tests src/vpu/tree.c: dtoverlay and dtparam, "small" on a tree made here (needs dtc), and
"real", if there's a capture (see tools/capture-reference.py), on Raspberry Pi OS's own: the result
has to be what Broadcom's firmware made, except for the differences listed here."""
import concurrent.futures, os, re, shutil, subprocess, sys, tarfile, tempfile
from card import Card

tools = [os.path.abspath(t) for t in sys.argv[1:3]]
capture = os.path.join(os.path.dirname(tools[0]), "../../captures/default.tar.gz")
checks = 0

def dtc(data, source, target):
    done = subprocess.run(["dtc", "-q", "-@", "-I", source, "-O", target, "-s" if target == "dts" else "-q"],
                          input=data, capture_output=True, check=True)
    return done.stdout

def properties(dtb):
    """{"/node/property": "value as dtc prints it"}"""
    found, path = {}, []
    for line in dtc(dtb, "dtb", "dts").decode("latin-1").splitlines():
        line = line.strip()
        if line.endswith("{"):
            path.append("" if line == "/ {" else line[:-2].split(": ")[-1])
        elif line == "};":
            path.pop()
        elif path and line:
            name, _, value = line.rstrip(";").partition(" = ")
            found["/".join(path) + "/" + name] = value
    return found

def build(card, config, tmp, name="tree"):
    """The tree, from both tools, and the log."""
    trees = []
    for i, tool in enumerate(tools):
        path = f"{tmp}/{name}{i}.dtb"
        said, log = card.boot(config, path, tool=tool)
        with open(path, "rb") as f:
            trees.append(f.read())
    # The one with our own C library works with what was in the memory before, so padding differs.
    assert (properties(trees[0]) if trees[0] else 0) == (properties(trees[1]) if trees[1] else 0), config
    return trees[0], said, log

BASE = b"""/dts-v1/; / { model = "Raspberry Pi Zero"; compatible = "raspberrypi,model-zero", "brcm,bcm2835";
  #address-cells = <1>; #size-cells = <1>;
  memory@0 { device_type = "memory"; reg = <0 0>; };
  aliases { serial0 = &a; };
  chosen { bootargs = "base"; };
  a: a@1 { status = "disabled"; speed = <1>; }; b: b@2 { status = "okay"; };
  i2c1: i2c@3 { status = "disabled"; };
  __overrides__ { a = <&a>, "status"; speed = <&a>, "speed:0"; i2c1 = <&i2c1>, "status"; }; };"""
SERIAL1 = BASE.replace(b"a@1", b"serial@7e215040")
OLD_DRIVER = BASE.replace(b"i2c1: i2c@3", b'soc { fb: fb { compatible = "brcm,bcm2835-fb"; status = "ok"; }; }; i2c1: i2c@3')
ONE = b"""/dts-v1/; /plugin/; / { compatible = "brcm,bcm2835";
  fragment@0 { target = <&b>; one: __overlay__ { one = <1>; text = "none"; }; };
  fragment@1 { target = <&b>; __dormant__ { extra; }; };
  __overrides__ { one = <&one>, "one:0"; text = <&one>, "text"; extra = <0>, "+1"; speed = <&one>, "one:0"; }; };"""
TWO = b"""/dts-v1/; /plugin/; / { compatible = "brcm,bcm2835";
  fragment@0 { target = <&b>; __overlay__ { two; }; };
  fragment@1 { target-path = "/chosen"; __overlay__ { bootargs = "two"; }; }; };"""
NOWHERE = ONE.replace(b"<&b>", b"<&nowhere>")
HALF = b"""/dts-v1/; /plugin/; / { compatible = "brcm,bcm2835";
  fragment@0 { target = <&b>; __overlay__ { half; }; };
  fragment@1 { target-path = "/missing"; __overlay__ { half; }; }; };"""
MAP = b"""/dts-v1/; / { old { renamed = "one"; }; gone { deprecated = "use one"; }; other { bcm2711; };
  special { bcm2835 = "one,one=7,extra"; }; };"""

def small(tmp):
    global checks
    blob = lambda source: dtc(source, "dts", "dtb")
    card = Card(tools[0], tmp, {
        "kernel.img": b"k" * 5000, "initramfs": b"i" * 3000, "cmdline.txt": b"console=serial0,115200 xconsole=serial0 end",
        "bcm2708-rpi-zero.dtb": blob(BASE), "serial1.dtb": blob(SERIAL1), "fb.dtb": blob(OLD_DRIVER),
        "nofb.dtb": blob(OLD_DRIVER.replace(b'"ok"', b'"disabled"')), "swap.txt": b"bcm2708_fb.fbswap=0 end",
        "cut.dtb": blob(BASE)[:600],
        "overlays/README": b"", "overlays/overlay_map.dtb": blob(MAP), "overlays/one.dtbo": blob(ONE),
        "overlays/two.dtbo": blob(TWO), "overlays/nowhere.dtbo": blob(NOWHERE), "overlays/half.dtbo": blob(HALF),
        "overlays/cut.dtbo": blob(ONE)[:300], "overlays/text.dtbo": b"not a tree", "overlays/other.dtbo": blob(TWO),
        "os/kernel.img": b"o" * 500, "os/bcm2708-rpi-zero.dtb": blob(BASE), "os/cmdline.txt": b"os",
        "new/kernel.img": b"n" * 500, "new/bcm2708-rpi-zero.dtb": blob(BASE),
        "new/overlays/README": b"", "new/overlays/one.dtbo": blob(TWO)})

    def expect(config, logs=(), /, tree_at=None, **want):
        global checks
        dtb, said, log = build(card, config, tmp)
        got = properties(dtb) if dtb else {}
        for name, value in want.items():
            name = names.get(name, "/b@2/" + name)
            assert got.get(name) == value, f"\n{config}\n{name}: {got.get(name)!r}, not {value!r}\n{log}"
            checks += 1
        for text in logs:
            assert text in log, f"\n{config}\n{text!r} isn't in the log:\n{log}"
            checks += 1
        if tree_at is not None:
            assert int(said["tree"].split()[0], 16) == tree_at, (config, said["tree"], log)
            checks += 1
        return got, said

    names = {"a": "/a@1/status", "speed": "/a@1/speed", "i2c": "/i2c@3/status", "args": "/chosen/bootargs"}
    none = dict(one=None, two=None, extra=None, a='"disabled"', speed="<0x01>")
    ours = "smsc95xx.macaddr=B8:27:EB:34:56:78 vc_mem.mem_base=0x%x vc_mem.mem_size=0x20000000 "
    line = "console=ttyAMA0,115200 xconsole=serial0 end"
    expect(None, **none, args=f'"base {ours % 0x1fc00000}{line}"')
    expect("", **none, args=f'"base {ours % 0x1f000000}{line}"')
    expect("device_tree=serial1.dtb", args=f'"base {ours % 0x1f000000}{line.replace("ttyAMA0", "ttyS0")}"')
    # Parameters.
    expect("dtparam=a=on,speed=5", a='"okay"', speed="<0x05>")
    expect("dtparam=a\ndevice_tree_param=speed=0x10", a='"okay"', speed="<0x10>")
    expect("dtparam=a=on\ndtparam=a=off", a='"disabled"')
    expect("dtparam=i2c_arm=on", i2c='"okay"')
    expect("dtparam=i2c,nonsense=1,speed=fast,a", ["no parameter nonsense", "speed=fast"], i2c='"okay"', a='"okay"')
    # The screen's mode, for Linux.
    expect("hdmi_group=1\nhdmi_mode=4", args=f'"base {ours % 0x1f000000}video=HDMI-A-1:1280x720M@60 {line}"')
    expect("hdmi_group=1\nhdmi_mode=4\ndisable_fw_kms_setup=1", args=f'"base {ours % 0x1f000000}{line}"')
    # The order of its colours, for the older driver; unless cmdline.txt says.
    swap = "bcm2708_fb.fbswap=1 "
    expect("device_tree=fb.dtb", args=f'"base {ours % 0x1f000000}{swap}{line}"')
    expect("device_tree=fb.dtb\nhdmi_group=1\nhdmi_mode=4",
           args=f'"base {ours % 0x1f000000}video=HDMI-A-1:1280x720M@60 {swap}{line}"')
    expect("device_tree=fb.dtb\ncmdline=swap.txt", args=f'"base {ours % 0x1f000000}bcm2708_fb.fbswap=0 end"')
    expect("device_tree=nofb.dtb", args=f'"base {ours % 0x1f000000}{line}"')
    # Overlays, and whose parameters they are.
    expect("dtoverlay=one", one="<0x01>", text='"none"', extra=None)
    expect("dtoverlay=one,one=2,text=hello,extra", one="<0x02>", text='"hello"', extra="")
    expect("dtoverlay=one:one=2", one="<0x02>")
    expect("device_tree_overlay=one\ndtparam=one=3\ndtparam=a=on", one="<0x03>", a='"okay"')
    expect("dtoverlay=one\ndtparam=speed=9", one="<0x09>", speed="<0x01>")
    expect("dtoverlay=one\ndtoverlay=\ndtparam=speed=9", one="<0x01>", speed="<0x09>")
    expect("dtparam=speed=4\ndtoverlay=one\ndtoverlay=two\ndtparam=speed=9", one="<0x01>", two="", speed="<0x09>",
           args=f'"base two {ours % 0x1f000000}{line}"')
    expect("dtoverlay=one,one=2\ndtoverlay=one,one=3", one="<0x03>")
    # The map of names.
    expect("dtoverlay=old,one=6", one="<0x06>")
    expect("dtoverlay=special", one="<0x07>", extra="")
    expect("dtoverlay=special,one=8", one="<0x08>")
    expect("dtoverlay=gone\ndtoverlay=other", ["deprecated", "not supported"], **none)
    # Ones that don't work are left out, whole, and the rest still count.
    for bad, why in (("missing", "can't use"), ("nowhere", "nowhere"), ("cut", "can't use"),
                     ("text", "can't use"), ("half", "left out")):
        expect(f"dtoverlay={bad}\ndtoverlay=two\ndtparam=a=on", [why], half=None, one=None, two="", a='"okay"')
    # No tree.
    for bad in ("", "missing.dtb", "cut.dtb", "kernel.img"):
        got, said = expect(f"device_tree={bad}", tree_at=0)
        assert not got and said["loaded"] == "1" and said["tags"] == "1"
    # Prefixes.
    expect("os_prefix=os/\ndtoverlay=one", one="<0x01>", two=None, args=f'"base {ours % 0x1f000000}os"')
    expect("os_prefix=new/\ndtoverlay=one", one=None, two="")
    expect("overlay_prefix=new/overlays/\ndtoverlay=one", one=None, two="")
    # The initramfs, and where it all goes.
    got, said = expect("initramfs initramfs followkernel")
    start, size = int(said["initrd"].split()[0], 16), int(said["initrd"].split()[1])
    assert got["/chosen/linux,initrd-start"] == f"<{start:#x}>" and got["/chosen/linux,initrd-end"] == f"<{start + size:#x}>"
    at, size = said["tree"].split()
    assert start + 3000 <= int(at, 16) and int(at, 16) + int(size) <= (496 << 20) - 4096
    expect("device_tree_address=0x3000000", tree_at=0x3000000, a='"disabled"')
    default = int(at, 16)
    for no in ("0x8000", "0x9000", "0x3000001", "0x100", "0x1f000000", "0x3000000\ndevice_tree_end=0x3000100"):
        expect(f"device_tree_address={no}", ["no room for the device tree"], tree_at=default)

# What's different on purpose, or belongs to a later step.
DIFFERENT = {
    "/chosen/kaslr-seed": "32-bit ARM Linux doesn't use it",
    "/chosen/rpi-machine-id": "how Broadcom's firmware makes it isn't published",
    "/chosen/rpi-serial64": "nor where this comes from",
    "/chosen/log": "for vclog, which reads Broadcom's own log",
}
VCHIQ = "/soc/mailbox@7e00b840/status"      # we don't have it, so it's off
# Ours is somewhere else.
FRAMEBUFFER = "/chosen/framebuffer@"
OUR_FRAMEBUFFER = {"compatible": '"simple-framebuffer"', "format": '"a8r8g8b8"', "height": "<0x438>",
                   "reg": "<0x1f000000 0x7e9000>", "status": '"okay"', "stride": "<0x1e00>", "width": "<0x780>"}
# The capture has these removed, or they depend on how much RAM the GPU has.
BOARD = {"/serial-number", "/system/linux,serial", "/chosen/linux,initrd-start", "/chosen/linux,initrd-end",
         "/chosen/bootloader/partition", "/chosen/bootloader/rsts", "/axi/vc_mem/reg", "/chosen/bootargs"}

def real(tmp):
    global checks
    os.mkdir(f"{tmp}/files")
    with tarfile.open(capture) as t:
        t.extractall(f"{tmp}/files", filter="data")
    top = f"{tmp}/files/default"
    files = {"kernel.img": b"k" * 5000, "initramfs": b"i" * 3000}
    for name in ["cmdline.txt", "bcm2708-rpi-zero.dtb"] + ["overlays/" + n for n in os.listdir(f"{top}/boot/overlays")]:
        with open(f"{top}/boot/{name}", "rb") as f:
            files[name] = f.read()
    with open(f"{top}/device-tree.dtb", "rb") as f:
        want = properties(f.read())
    with open(f"{top}/boot/config.txt") as f:
        config = f.read()
    os.mkdir(f"{tmp}/card")
    card = Card(tools[0], f"{tmp}/card", files)

    dtb, said, log = build(card, config + "\n[all]\ngpu_mem=64\n", tmp, "real")
    got = properties(dtb)
    for name in sorted(want.keys() | got.keys()):
        if name in DIFFERENT or name in BOARD or name == VCHIQ or name.startswith(FRAMEBUFFER) or name == "/aliases/display0":
            continue
        assert got.get(name) == want.get(name), f"{name}: {got.get(name)}, not {want.get(name)}\n{log}"
        checks += 1
    assert got[VCHIQ] == '"disabled"' and VCHIQ not in want
    # Broadcom's has two spaces around its own words, and the addresses are its own.
    words = lambda line: [w for w in line.strip('"').split() if not w.startswith(("smsc95xx.", "vc_mem."))]
    assert words(got["/chosen/bootargs"]) == words(want["/chosen/bootargs"])
    assert got["/serial-number"] == '"0000000012345678"' and got["/system/linux,serial"] == "<0x00 0x12345678>"
    framebuffer = {n.rpartition("/")[2]: v for n, v in got.items() if n.startswith(FRAMEBUFFER + "1f000000/")}
    assert framebuffer == OUR_FRAMEBUFFER and said["screen"] == "1", framebuffer
    assert got["/aliases/display0"] == '"/chosen/framebuffer@1f000000"'
    # Without vc4-kms-v3d, Linux's other framebuffer driver is on, and that's not there.
    dtb, said, log = build(card, "", tmp, "plain")
    assert said["screen"] == "0" and not any(n.startswith(FRAMEBUFFER) for n in properties(dtb))
    assert "bcm2708_fb.fbswap=1" in words(properties(dtb)["/chosen/bootargs"])
    shutil.copy(f"{tmp}/real0.dtb", os.path.join(os.path.dirname(tools[0]), "zero.dtb"))
    print(f"tree: the same as Broadcom's firmware made, except for {len(DIFFERENT)} things, VCHIQ and the framebuffer's address")

    # Every overlay there is: no crash, and it's either merged or left out.
    names = sorted(n[9:-5] for n in files if n.endswith(".dtbo"))
    def one(at):
        copy = f"{tmp}/card/copy{at}"
        shutil.copy(card.path, copy)
        mine, merged, left = Card.__new__(Card), 0, []
        mine.__dict__.update(card.__dict__, path=copy)
        for name in names[at::8]:
            dtb, _, log = build(mine, f"dtoverlay={name}", tmp, f"o{at}-")
            assert properties(dtb)["/memory@0/reg"] == "<0x00 0x1f000000>"
            if "tree: overlays/" in log and "left out" not in log:
                merged += 1
            else:
                left.append(name)
        return merged, left
    with concurrent.futures.ThreadPoolExecutor(8) as pool:
        results = list(pool.map(one, range(8)))
    left = sorted(n for r in results for n in r[1])
    print(f"tree: {sum(r[0] for r in results)} of {len(names)} overlays merged; not for a Zero: {', '.join(left)}")

if sys.argv[3] == "small":
    with tempfile.TemporaryDirectory() as tmp:
        small(tmp)
elif os.path.exists(capture):
    with tempfile.TemporaryDirectory() as tmp:
        real(tmp)
else:
    print("tree: no capture, so not compared with Broadcom's")
print(f"tree: {sys.argv[3]}, {checks} things right")
