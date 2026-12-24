#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Does Linux boot in QEMU's Pi Zero with this device tree? That tests the device tree, and nothing
# else of ours: QEMU has no VPU, so it starts the kernel itself.
#
#   tests/qemu-linux.sh [DTB]
#
# Without one, it's Raspberry Pi's own. The kernel, from their firmware repository, is downloaded
# into build/linux the first time. There's no disk, so getting as far as looking for one is a pass.
set -eu
cd "$(dirname "$0")/.."
dir=build/linux
from=https://raw.githubusercontent.com/raspberrypi/firmware/stable/boot
mkdir -p "$dir"
for f in kernel.img bcm2708-rpi-zero.dtb; do
    [ -s "$dir/$f" ] || { curl -fL --progress-bar "$from/$f" -o "$dir/$f.part" && mv "$dir/$f.part" "$dir/$f"; }
done
dtb=${1:-$dir/bcm2708-rpi-zero.dtb}
log=$dir/qemu.log
: > "$log"
# QEMU's power management block has no ASB bridge, and Linux's driver for that crashes. Leave it out.
quirk=initcall_blacklist=bcm2835_power_driver_init
qemu-system-arm -M raspi0 -kernel "$dir/kernel.img" -dtb "$dtb" -display none -monitor none \
    -serial "file:$log" -no-reboot \
    -append "console=ttyAMA0,115200 earlycon=pl011,mmio32,0x20201000 root=/dev/mmcblk0p2 panic=1 $quirk" &
qemu=$!
trap 'kill $qemu 2>/dev/null || true' EXIT
tries=0
while [ $tries -lt 120 ]; do
    if grep -q 'Waiting for root device\|Unable to mount root' "$log"; then
        grep -m3 'Machine model\|Memory:\|Kernel command line' "$log"
        grep -m2 'simple-framebuffer\|Console: switching' "$log" || true
        echo "qemu: Linux booted as far as looking for its disk"
        exit 0
    fi
    kill -0 $qemu 2>/dev/null || break
    sleep 1
    tries=$((tries + 1))
done
tail -20 "$log"
echo "qemu: it didn't get there; the log is $log"
exit 1
