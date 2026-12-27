#   make            build/bootcode.bin, and a copy of it here (needs tools/build-toolchain.sh)
#   make test       our own code, on this computer (macOS)
#   make build/speedtest.bin   to use as bootcode.bin: what makes drawing slow? (needs arm-none-eabi-gcc)
#   make clean

.PHONY: all test clean
# Every time, even if it's older: git may have put back another one since.
all: build/bootcode.bin
	cp $< bootcode.bin

VPU         := toolchain/bin/vc4-elf-
VPU_CFLAGS  := -std=gnu11 -O2 -g -Wall -Wextra -ffreestanding -fno-common \
               -fno-tree-loop-distribute-patterns -Isrc -Isrc/vpu -MMD -MP
VPU_COMMON  := start.S runtime.c led.c uart.c ramtest.c core.c
STAGE1      := $(VPU_COMMON) stage1.c sdram.c stage2_image.S
STAGE2      := $(VPU_COMMON) stage2.c cache.c sd.c fat.c arm.c mailbox.c power.c screen.c usb_phy.c edid.c \
               temperature.c speed.c config.c boot.c chip.c gpio.c tree.c libc.c display.c trial.c
STAGE2_SHARED := $(patsubst %,build/vpu-obj/src/%.o,hdmi.c modes.c clocks.c scaler.c)
# Other people's code, unchanged: optimised for size, and without what we don't use.
THIRD_PARTY := $(patsubst %,src/third_party/%,libfdt/fdt.c libfdt/fdt_ro.c libfdt/fdt_rw.c libfdt/fdt_sw.c \
               libfdt/fdt_wip.c libfdt/fdt_strerror.c libfdt/fdt_empty_tree.c dtoverlay/dtoverlay.c)
THIRD_PARTY_INCLUDE := $(patsubst %,-I$(CURDIR)/src/third_party/%,libfdt dtoverlay)
THIRD_PARTY_OBJS := $(patsubst %,build/vpu-obj/%.o,$(THIRD_PARTY))
VPU_CFLAGS  += -ffunction-sections -Isrc/third_party/include $(THIRD_PARTY_INCLUDE)
vpu_objs     = $(patsubst %,build/vpu-obj/src/vpu/%.o,$(1))
VPU_OBJS    := $(call vpu_objs,$(sort $(STAGE1) $(STAGE2))) $(STAGE2_SHARED) $(THIRD_PARTY_OBJS)
vpu_link     = $(VPU)gcc -nostdlib -Wl,--gc-sections -T $(filter %.ld,$^) $(filter %.o,$^) -lgcc -o $@

$(THIRD_PARTY_OBJS): VPU_CFLAGS += -Os -w
# The date of the build, so it's compiled again whenever anything else in the firmware changes.
build/vpu-obj/src/vpu/mailbox.c.o: VPU_CFLAGS += -DFIRMWARE_DATE=$(shell date +%s)u
build/vpu-obj/src/vpu/mailbox.c.o: $(wildcard src/*.[ch] src/vpu/* src/third_party/*/*)

build/%.bin: build/%.elf
	$(VPU)objcopy -O binary $< $@

build/bootcode.elf: $(call vpu_objs,$(STAGE1)) src/vpu/bootcode.ld
	$(vpu_link)

build/stage2.elf: $(call vpu_objs,$(STAGE2)) $(STAGE2_SHARED) $(THIRD_PARTY_OBJS) src/vpu/stage2.ld
	$(vpu_link)

build/vpu-obj/src/vpu/stage2_image.S.o: build/stage2.bin

# The second stage by itself, elsewhere in the RAM, for src/vpu/trial.h.
build/trial.ld: src/vpu/stage2.ld Makefile
	sed 's/0xDFFC0/0xDFF80/g; s/256K/224K/' $< > $@
build/trial.elf: $(call vpu_objs,$(STAGE2)) $(STAGE2_SHARED) $(THIRD_PARTY_OBJS) build/trial.ld
	$(vpu_link)

# The speed test: the same, but for what the second stage does.
ARM         ?= arm-none-eabi-
SPEEDTEST   := $(filter-out stage2.c arm.c mailbox.c speed.c boot.c tree.c libc.c fat.c sd.c usb_phy.c gpio.c config.c display.c trial.c chip.c,$(STAGE2)) chip.c
SPEEDTEST_OWN := $(patsubst %,build/vpu-obj/src/speedtest/%.o,main.c arm_image.S)
build/speedtest-arm.elf: $(addprefix src/speedtest/,arm_main.c arm.ld shared.h work.h)
	@mkdir -p $(@D)
	$(ARM)gcc -std=gnu11 -O2 -Wall -Wextra -ffreestanding -nostdlib -mcpu=arm1176jzf-s -marm -mfpu=vfp -mfloat-abi=hard \
	    -T src/speedtest/arm.ld -Wl,--no-warn-rwx-segments src/speedtest/arm_main.c -lgcc -o $@
build/speedtest-arm.bin: build/speedtest-arm.elf
	$(ARM)objcopy -O binary $< $@
build/vpu-obj/src/speedtest/arm_image.S.o: build/speedtest-arm.bin
build/speedtest2.elf: $(call vpu_objs,$(SPEEDTEST)) $(SPEEDTEST_OWN) $(STAGE2_SHARED) src/vpu/stage2.ld
	$(vpu_link)
build/vpu-obj/speedtest_image.S.o: src/vpu/stage2_image.S build/speedtest2.bin Makefile
	@mkdir -p $(@D)
	$(VPU)gcc $(VPU_CFLAGS) -DSTAGE2_IMAGE='"build/speedtest2.bin"' -c $< -o $@
build/speedtest.elf: $(filter-out %/stage2_image.S.o,$(call vpu_objs,$(STAGE1))) build/vpu-obj/speedtest_image.S.o src/vpu/bootcode.ld
	$(vpu_link)

build/vpu-obj/%.o: % Makefile
	@mkdir -p $(dir $@)
	$(VPU)gcc $(VPU_CFLAGS) -c $< -o $@

# First tests/host, for its own hw.h.
HOST_CC     := cc -std=gnu11 -O1 -g -Wall -Wextra -fsanitize=address,undefined -I$(CURDIR)/tests/host -I$(CURDIR)/src/vpu

build/tests/%: tests/%.c $(wildcard src/vpu/*.[ch]) tests/host/hw.h
	@mkdir -p $(dir $@)
	$(HOST_CC) $< $(HOST_SOURCES_$*) -o $@
HOST_SOURCES_fat_tool  := src/vpu/fat.c
HOST_SOURCES_test_sd   := src/vpu/sd.c
HOST_SOURCES_test_chip := src/vpu/chip.c
HOST_SOURCES_test_speed := $(addprefix src/vpu/,speed.c arm.c core.c config.c)
HOST_SOURCES_boot_tool := $(addprefix src/vpu/,fat.c config.c boot.c gpio.c tree.c display.c) src/modes.c
HOST_SOURCES_test_display := $(addprefix src/vpu/,display.c config.c edid.c) src/modes.c
build/tests/boot_tool build/tests/boot_tool_own_libc: HOST_CC += -Isrc -I$(CURDIR)/src $(THIRD_PARTY_INCLUDE)
build/tests/test_display: HOST_CC += -Isrc
build/tests/test_display build/tests/boot_tool: src/modes.c src/hdmi.h
# Our own code gets every warning, and other people's none.
build/tests/boot_tool: build/tests/third_party.a
build/tests/boot_tool: HOST_SOURCES_boot_tool += build/tests/third_party.a
build/tests/third_party.a: $(THIRD_PARTY)
	@mkdir -p $(@D)/third_party
	cd $(@D)/third_party && $(HOST_CC) -w -c $(patsubst %,../../../%,$^)
	ar rcs $@ $(@D)/third_party/*.o
# The same with src/vpu/libc.c, and its malloc, which is what the Zero has.
OWN_LIBC := -DOWN_LIBC -include $(CURDIR)/tests/host/own_libc.h -I$(CURDIR)/src/third_party/include
OWN_SOURCES := $(addprefix src/vpu/,fat.c config.c boot.c gpio.c tree.c libc.c display.c) src/modes.c
build/tests/boot_tool_own_libc: tests/boot_tool.c $(OWN_SOURCES) $(THIRD_PARTY) $(wildcard src/vpu/*.h tests/host/*.h src/third_party/*/*.h)
	@mkdir -p $(@D)/own
	$(HOST_CC) -DOWN_LIBC -c tests/boot_tool.c -o $(@D)/own/boot_tool.o
	cd $(@D)/own && $(HOST_CC) $(OWN_LIBC) -w -c $(patsubst %,../../../%,$(OWN_SOURCES) $(THIRD_PARTY))
	$(HOST_CC) $(@D)/own/*.o -o $@
build/tests/test_libc: tests/test_libc.c src/vpu/libc.c tests/host/own_libc.h
	@mkdir -p $(@D)
	$(HOST_CC) $(OWN_LIBC) -c src/vpu/libc.c -o $(@D)/libc.o
	$(HOST_CC) $(@D)/libc.o $< -o $@
# These include src/vpu/arm.c; mailbox.c and screen.c; and power.c and src/clocks.c.
build/tests/test_display_power: HOST_CC += -Isrc
build/tests/test_mailbox: HOST_CC += -Isrc -DFIRMWARE_DATE=1u
build/tests/test_speedtest: HOST_CC += -ffp-contract=off
build/tests/test_speedtest: src/speedtest/shared.h src/speedtest/work.h
# (arm.c has the VPU's addresses, which are half the size of a Mac's; this test never uses them.)
build/tests/test_speed: HOST_CC += -Wno-int-to-pointer-cast
build/tests/test_arm: HOST_CC := $(filter-out -fsanitize=%,$(HOST_CC))

# They don't depend on each other, so they all run at once.
TESTS := test-sd test-fat16 test-fat32 test-boot test-arm test-libc test-mailbox test-options test-chip test-log test-display test-display-power test-speed test-speedtest test-tree-small test-tree-real
.PHONY: $(TESTS)
test:
	@$(MAKE) --no-print-directory -j$(words $(TESTS)) $(TESTS)
test-sd: build/tests/test_sd
	@$<
test-fat16: build/tests/fat_tool
	@python3 tests/test_fat.py $< 16
test-fat32: build/tests/fat_tool
	@python3 tests/test_fat.py $< 32
test-boot: build/tests/boot_tool
	@python3 tests/test_boot.py $<
test-display-power: build/tests/test_display_power
	$<
test-options:
	@python3 tests/test_options.py
test-display: build/tests/test_display
	@$<
test-speedtest: build/tests/test_speedtest
	@$<
test-log: build/tests/test_log
	@python3 tests/test_log.py
test-chip: build/tests/test_chip
	@$<
test-speed: build/tests/test_speed
	@$<
test-mailbox: build/tests/test_mailbox
	@if [ -f captures/default.tar.gz ]; then tar xzOf captures/default.tar.gz default/mailbox; fi | $<
test-libc: build/tests/test_libc
	@$<
test-tree-small test-tree-real: test-tree-%: build/tests/boot_tool build/tests/boot_tool_own_libc
	@python3 tests/test_tree.py $^ $*
test-arm: build/tests/test_arm
	@$< build/tests/ram

clean:
	rm -rf build

-include $(VPU_OBJS:.o=.d) $(SPEEDTEST_OWN:.o=.d)
