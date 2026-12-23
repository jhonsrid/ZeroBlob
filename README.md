# RPIZeroFirmware

Open firmware for the Raspberry Pi Zero (BCM2835), to replace Broadcom's closed source `bootcode.bin`,
`start[_cd].elf` and `fixup[_cd].dat` and run [RPIZeroMonitor](../RPIZeroMonitor), with a picture
and sound over HDMI.

Code is mostly either from Linux (HDMI, scaler and clock code), or rpi-open-firmware and lk-overlay (RAM, core clock and ARM start-up code).

## Features
It's just basic firmware because I didn't want to have to run the Broadcom closed source firmware. This is also much much smaller (because it only supports a small subset of things the real firmware does).

It starts the clocks and RAM, loads `kernel.img` from the SD card, starts the CPU and answers the OS's first requests. The OS then has its console over HDMI, HDMI sound, a USB keyboard, the SD card and basic mailbox services like 'getting cpu temperature'.

It runs the ARM at 700mhz, (or throttles to 350 MHz from 80c until it gets back to 75c).

Unlike the broadcom firmware it doesn't support `config.txt`. Instead HDMI is always on, in HDMI mode with sound and without overscan, the kernel is always `kernel.img`, and the ARM always has 508 MB (remaining 4MB of memory for framebuffer and firmware itself)

## Not tested
Not tested serial output
Only tried one screen
Only tried it with my own RPIZeroMonitor OS, I doubt it'll boot a mainline O/S at the moment

## Oddities
- The 4MB GPU thing, (enough for the two 1280x720 16bpp frame buffer pages (1800kb each) and room for the firmware to run). Should run fine with 16MB or 64MB or whatever allocated for GPU instead though.


## Building
Only built on MacOS, but I would expect Linux should be easy enough to work out.

`brew install gmp mpfr libmpc`
`tools/build-toolchain.sh` 
(Only need to build the toolchain once, take a bit)
then just:
`make`.

## Trying bootcode.bin
There's a ready-built `bootcode.bin` at the top of this repo, so you don't need to build anything to try it (your own build goes in `build/bootcode.bin`).

Put `bootcode.bin` on an existing OS's SD card in place of Broadcom's (but keep broadcoms too because most likely this will only work with RPIZeroMonitor at the moment). It needs only `kernel.img` beside it, and doesn't read `config.txt`. It reports on the serial port (pin 8, 115200 baud) and the green LED:

| LED | |
|--|--|
| On briefly, then three quick flashes | The RAM works, and the second stage is running in it |
| Five flashes of 2 seconds each | The ARM wouldn't start, so we're trying again with its RAM uncached |
| Then off | Turning on power for USB and HDMI. If it stays off, that got stuck |
| Then on | Starting the screen. If it stays on, with no picture, that got stuck |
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
| `src/hdmi.c` | Screen timing, the HDMI encoder and infoframes |
| `src/vpu/stage1.c` | The first stage, in the L2 cache: core clock and RAM |
| `src/vpu/stage2.c` | The second, at the top of the RAM: SD card, kernel, screen, ARM, then the mailbox |
| `src/vpu/screen.c`, `edid.c` | The framebuffer, and choosing the screen's mode |
| `src/vpu/power.c`, `usb_phy.c` | Power for USB and HDMI, and the USB PHY |
| `src/vpu/temperature.c`, `cooling.c` | The temperature sensor, and slowing the ARM when it's hot. |

## Licence

GPL-2.0-only (`LICENSE`): the HDMI, scaler and clock code is derived from Linux's
drivers. The RAM, core clock and ARM start-up code is from rpi-open-firmware and lk-overlay
(GPL-2.0-or-later).
