#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Tests src/vpu/fat.c on FAT16 and FAT32 images that macOS makes and fills."""
import os, random, re, subprocess, sys, tempfile

tool = os.path.abspath(sys.argv[1])

def fnv(data):
    h = 0xCBF29CE484222325
    for b in data:
        h = (h ^ b) * 0x100000001B3 & 0xFFFFFFFFFFFFFFFF
    return h

def run(*args):
    return subprocess.run(args, check=True, capture_output=True, text=True).stdout

def test(kind, megabytes):
    rng = random.Random(kind)
    with tempfile.TemporaryDirectory() as tmp:
        image, mount = f"{tmp}/card.dmg", f"{tmp}/mount"
        os.mkdir(mount)
        run("hdiutil", "create", "-megabytes", str(megabytes), "-layout", "MBRSPUD", "-fs", kind,
            "-volname", "BOOT", image)
        run("hdiutil", "attach", "-nobrowse", "-mountpoint", mount, image)
        files = {}
        try:
            def write(path, size):
                full = f"{mount}/{path}"
                os.makedirs(os.path.dirname(full), exist_ok=True)
                files[path] = rng.randbytes(size)
                with open(full, "wb") as f:
                    f.write(files[path])

            write("kernel.img", 300_001)
            write("bcm2708-rpi-zero.dtb", 30_000)
            write("config.txt", 1)
            write("block", 512)
            write("NOEXT", 513)
            write("overlays/vc4-kms-v3d.dtbo", 2_000)
            write("overlays/README", 5_000)
            write("a/deep/er/folder with spaces/Mixed Case Name.conf", 777)
            write("n" * 13, 13)                 # exactly one, and two, parts of a long name
            write("m" * 26, 26)
            write("x" * 250 + ".txt", 254)
            for i in range(400):                # a folder of many clusters, like the real one
                write(f"overlays/some-long-overlay-name-{i}.dtbo", rng.randrange(1, 3000))
            # Deleted entries, then a file in the gaps that they leave.
            for i in range(0, 400, 2):
                name = f"overlays/some-long-overlay-name-{i}.dtbo"
                os.remove(f"{mount}/{name}")
                del files[name]
            deleted = "overlays/some-long-overlay-name-0.dtbo"
            open(f"{mount}/empty.txt", "w").close()
            # In pieces: two files that grow in turn.
            parts = {"pieces1.bin": b"", "pieces2.bin": b""}
            for _ in range(20):
                for name in parts:
                    more = rng.randbytes(40_000)
                    parts[name] += more
                    with open(f"{mount}/{name}", "ab") as f:
                        f.write(more)
                        f.flush()
                        os.fsync(f.fileno())
            files |= parts
        finally:
            run("hdiutil", "detach", mount)

        run("hdiutil", "convert", image, "-format", "UDTO", "-o", f"{tmp}/raw")
        raw = f"{tmp}/raw.cdr"
        want = {name: data for name, data in files.items()}
        want["/OVERLAYS//VC4-KMS-V3D.DTBO"] = files["overlays/vc4-kms-v3d.dtbo"]
        with open(raw, "rb") as f:              # macOS chooses the number
            short = re.search(rb"BCM270~\dDTB", f.read()).group().decode()
        want[f"{short[:8]}.{short[8:]}"] = files["bcm2708-rpi-zero.dtb"]
        want["overlays/../kernel.img"] = files["kernel.img"]
        want["a/deep/../../config.txt"] = files["config.txt"]
        none = ["missing", "overlays", "overlays/", "kernel.img/x", "kernel.im", "kernel.imgg", "",
                "/", "BOOT", deleted, "overlays/vc4-kms-v3d.dtb", "missing/README"]
        names = list(want) + none
        out = run(tool, raw, *names).splitlines()
        assert len(out) == len(names), (len(out), len(names))
        most = 0
        for name, line in zip(names, out):
            if name in want:
                assert line != "none", f"{name} not found"
                size, digest, commands = line.split()
                assert (int(size), int(digest, 16)) == (len(want[name]), fnv(want[name])), (name, line)
                if name == "pieces1.bin":
                    most = int(commands)
            else:
                assert line == "none", (name, line)
        assert run(tool, raw, "empty.txt").startswith("0 ")
        print(f"fat: {kind}: {len(want)} files right, {len(none)} rightly not found; "
              f"pieces1.bin took {most} reads")

for kind, megabytes in (("16", 100), ("32", 600)):
    if kind in sys.argv[2:] or len(sys.argv) == 2:
        test(f"MS-DOS FAT{kind}", megabytes)
