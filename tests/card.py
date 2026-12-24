# SPDX-License-Identifier: GPL-2.0-only
"""A card for boot_tool: a FAT16 image with these files, whose config.txt can be changed."""
import os, subprocess

SPACE = 4000                                # config.txt is this long, so that it can be changed

def run(*args):
    done = subprocess.run(args, capture_output=True, text=True)
    assert not done.returncode, f"{args}\n{done.stdout}{done.stderr}"
    return done

class Card:
    def __init__(self, tool, tmp, files, megabytes=40):
        self.tool = tool
        image, mount, self.path = f"{tmp}/card.dmg", f"{tmp}/mount", f"{tmp}/raw.cdr"
        os.mkdir(mount)
        run("hdiutil", "create", "-megabytes", str(megabytes), "-layout", "MBRSPUD", "-fs", "MS-DOS FAT16",
            "-volname", "BOOT", image)
        run("hdiutil", "attach", "-nobrowse", "-mountpoint", mount, image)
        try:
            for name, data in (files | {"config.txt": b"#marker#".ljust(SPACE, b"\n")}).items():
                os.makedirs(os.path.dirname(f"{mount}/{name}"), exist_ok=True)
                with open(f"{mount}/{name}", "wb") as f:
                    f.write(data)
        finally:
            run("hdiutil", "detach", mount)
        run("hdiutil", "convert", image, "-format", "UDTO", "-o", f"{tmp}/raw")
        with open(self.path, "rb") as f:
            raw = f.read()
        self.at, self.entry = raw.index(b"#marker#"), raw.index(b"CONFIG  TXT")

    def boot(self, config, *args, tool=None):
        """What boot_tool prints, as a dictionary; and what it logs."""
        with open(self.path, "r+b") as f:
            f.seek(self.entry)
            f.write(b"XONFIG  TXT" if config is None else b"CONFIG  TXT")
            f.seek(self.at)
            text = (config or "").encode()
            assert len(text) <= SPACE
            f.write(text.ljust(SPACE, b"\n"))
        done = run(tool or self.tool, self.path, *args)
        # Such as a misaligned access, which the GPU's processor can't do.
        assert "runtime error" not in done.stderr, f"{config}\n{done.stderr}"
        said = {"test": [], "gpio": [], "write": []}
        for line in done.stdout.splitlines():
            key, _, value = line.partition(" ")
            said[key].append(value) if key in ("test", "gpio", "write") else said.update({key: value})
        return said, done.stderr
