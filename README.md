# RPIZeroFirmware

Open firmware for the Raspberry Pi Zero (BCM2835). Aim was so I don't have to use Broadcom's closed source `bootcode.bin`, `start[_cd].elf` and `fixup[_cd].dat` files, because even the cut down files are annoyingly large. Supports HDMI and sound-over-HDMI.

Boots `RPIZeroMonitor` OS and Linux, but the only Linux tested was Rasperry Pi OS (Debian 12 and Debian 13 based versions).

Supports most of the broadcom 'config.txt' options, see OPTIONS.md for full details.

Code is mostly either from Linux (for the HDMI, scaler and clock code), and rpi-open-firmware and lk-overlay (RAM, core clock and ARM start-up code).


## Not tested
Only tried one screen, your mileage for HDMI may vary.


## Trying bootcode.bin
There's a ready-built `bootcode.bin` at the top level of the repo. (When building your own, that's created in `build/bootcode.bin`).

To try it, put `bootcode.bin` on an existing OS's SD card in place of Broadcom's.

## Building
Only built on MacOS, but I would expect Linux should be easy enough to work out.

`brew install gmp mpfr libmpc`
`tools/build-toolchain.sh` 
(Only need to build the toolchain once, take a bit)
then just:
`make`.

## Serial
This firmware reports on the serial port (pin 8, 115200 baud) and the green LED:

| LED | |
|--|--|
| On briefly, then three quick flashes | The RAM works, and the second stage is running in it |
| Five flashes of 2 seconds each | The ARM wouldn't start, so we're trying again with its RAM uncached |
| Then off | Turning on power for USB and HDMI. If it stays off, that got stuck |
| Then on | Starting the screen. If it stays on, with no picture, that got stuck |
| On and off, twice a second | Linux has been started, and hasn't asked the firmware for anything yet. It should stop within a few seconds |
| Three slow flashes, 2 seconds each | The USB PHY didn't respond. The OS still starts, without USB |
| On steadily | The OS has started |
| 2 blinks, repeating | The OS: it has no screen |
| 3 | The OS: it has crashed |
| 4 | The RAM or its controller didn't respond |
| 5 | The RAM isn't a 512 MB chip |
| 6 | The RAM doesn't keep what's written to it. Then long flashes: where (1 its data and address lines, 2 copying the second stage; 3 the first megabyte, 4 the kernel seen through the cache), and after a pause, what (see `ramtest.h`) |
| 7 | The core clock's PLL didn't lock |
| 8 | Our own code hit an exception. Then long flashes, in groups: its number / 4 + 1, its number % 4 + 1 (see `exception_c`), and `progress` (see `runtime.h`) |
| 9 | No SD card, or no FAT16 or FAT32 partition on it |
| 10 | No `kernel.img`, or it can't be read |
| 11 | The ARM didn't start, or never asked the firmware for anything. Then long flashes: `enum arm_result` in `arm.h`, and `arm_power_problem` in `arm.c` if there was one |
| 12 | The processor's caches didn't empty |
| 13 | HDMI didn't start. Then long flashes: `enum screen_problem` in `screen.h` |


## Files

| | |
|--|--|
| `src/hw.h` | Register access and timing |
| `src/clocks.c` | HDMI's power, HSM clock and pixel clock (PLLH) |
| `src/scaler.c` | The scaler (HVS), which reads the framebuffer |
| `src/hdmi.c`, `modes.c` | The HDMI encoder and infoframes, and the timing of standard screen modes |
| `src/vpu/stage1.c` | The first stage, in the L2 cache: core clock and RAM |
| `src/vpu/stage2.c` | The second, at the top of the RAM: SD card, kernel, screen, ARM, then the mailbox |
| `src/vpu/screen.c`, `edid.c`, `display.c` | The framebuffer, and choosing the screen's mode, with `config.txt`'s HDMI options |
| `src/vpu/power.c`, `usb_phy.c` | Power for USB and HDMI, and the USB PHY |
| `src/vpu/config.c`, `boot.c` | Reading `config.txt`, and loading what it says |
| `src/vpu/tree.c`, `libc.c` | The device tree that Linux needs, with `dtoverlay` and `dtparam` |
| `src/third_party/` | libfdt, and Raspberry Pi's own code for overlays, both unchanged |
| `src/vpu/chip.c`, `gpio.c` | The board's serial number and revision, and the pins |
| `src/vpu/speed.c`, `temperature.c` | The ARM's and core's speed and voltage, and slowing down when it's hot |
| `src/speedtest/` | `make build/speedtest.bin`: use it as `bootcode.bin` to see what makes drawing slow |
| `tools/capture-reference.py` | Run on a Pi with Broadcom's firmware: saves what it tells Linux, to compare with |
| `tools/firmware-report.py` | Run on a Pi, in Linux: saves our firmware's own log, which it keeps in RAM, and more |
| `tools/check-3d.py` | Run on a Pi, in Linux: does OpenGL use the 3D core? |
| `tests/` | `make test` tests our code on a Mac. `qemu-linux.sh` tries Linux with a device tree in QEMU |
| `OPTIONS.md` | Every `config.txt` option, and whether it works |
| `PLAN.md` | The plan for running Linux, with `config.txt` |

## Licence

GPL-2.0-only (`LICENSE`): the HDMI, scaler and clock code is derived from Linux's
drivers. The RAM, core clock and ARM start-up code is from rpi-open-firmware and lk-overlay
(GPL-2.0-or-later).
