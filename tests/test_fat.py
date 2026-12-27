#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Tests src/vpu/fat.c on FAT16 and FAT32 images that macOS makes and fills."""
import os, random, re, struct, subprocess, sys, tempfile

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

def test_small_fat32(megabytes):
    """FAT32 with fewer clusters than it should have. mkfs.vfat -F 32 makes these, but macOS won't."""
    blocks, per_cluster, reserved = megabytes * 2048, 8, 32
    fat_blocks = ((blocks - reserved) // per_cluster * 4 + 8 + 511) // 512
    data_start = reserved + 2 * fat_blocks
    clusters = (blocks - data_start) // per_cluster
    assert clusters < 65525
    kernel = random.Random(megabytes).randbytes(300_001)
    count = -(-len(kernel) // (per_cluster * 512))
    end = 0x0FFFFFFF
    # The top folder is cluster 2, and the file is from 3 on, but for a gap after its first.
    chain = [3] + list(range(5, 4 + count))
    fat = [0] * (5 + count)
    fat[:3] = 0x0FFFFFF8, end, end
    for this, following in zip(chain, chain[1:] + [end]):
        fat[this] = following

    image = bytearray(blocks * 512)
    struct.pack_into("<3s8sHBHBHHBHHHII", image, 0, b"\xEB\x58\x90", b"mkfs.fat", 512, per_cluster, reserved,
                     2, 0, 0, 0xF8, 0, 32, 64, 0, blocks)
    struct.pack_into("<IHHI", image, 36, fat_blocks, 0, 0, 2)
    image[82:90], image[510:512] = b"FAT32   ", b"\x55\xAA"
    for i in range(2):
        struct.pack_into(f"<{len(fat)}I", image, (reserved + i * fat_blocks) * 512, *fat)
    struct.pack_into("<11sB8xH4xHI", image, data_start * 512, b"KERNEL  IMG", 0x20, 0, chain[0], len(kernel))
    for i, cluster in enumerate(chain):
        piece = kernel[i * per_cluster * 512:(i + 1) * per_cluster * 512]
        at = (data_start + (cluster - 2) * per_cluster) * 512
        image[at:at + len(piece)] = piece
    with tempfile.TemporaryDirectory() as tmp:
        with open(f"{tmp}/raw", "wb") as f:
            f.write(image)
        found, missing = run(tool, f"{tmp}/raw", "kernel.img", "missing").splitlines()
    assert found != "none", f"{clusters} clusters: kernel.img not found"
    size, digest, _ = found.split()
    assert (int(size), int(digest, 16)) == (len(kernel), fnv(kernel)), found
    assert missing == "none", missing
    print(f"fat: FAT32 with only {clusters} clusters: right")

if "32" in sys.argv[2:] or len(sys.argv) == 2:
    for megabytes in (10, 100):                 # fewer than FAT16 needs, and as many as it has
        test_small_fat32(megabytes)
for kind, megabytes in (("16", 100), ("32", 600)):
    if kind in sys.argv[2:] or len(sys.argv) == 2:
        test(f"MS-DOS FAT{kind}", megabytes)
