#   make            build/bootcode.bin (needs tools/build-toolchain.sh)
#   make clean

.PHONY: all clean
all: build/bootcode.bin

VPU         := toolchain/bin/vc4-elf-
VPU_CFLAGS  := -std=gnu11 -O2 -g -Wall -Wextra -ffreestanding -fno-common \
               -fno-tree-loop-distribute-patterns -Isrc -Isrc/vpu -MMD -MP
VPU_COMMON  := start.S runtime.c led.c uart.c ramtest.c core.c
STAGE1      := $(VPU_COMMON) stage1.c sdram.c stage2_image.S
STAGE2      := $(VPU_COMMON) stage2.c cache.c sd.c fat.c arm.c mailbox.c power.c screen.c usb_phy.c edid.c \
               temperature.c cooling.c
STAGE2_SHARED := $(patsubst %,build/vpu-obj/src/%.o,hdmi.c clocks.c scaler.c)
vpu_objs     = $(patsubst %,build/vpu-obj/src/vpu/%.o,$(1))
VPU_OBJS    := $(call vpu_objs,$(sort $(STAGE1) $(STAGE2))) $(STAGE2_SHARED)
vpu_link     = $(VPU)gcc -nostdlib -T $(filter %.ld,$^) $(filter %.o,$^) -lgcc -o $@

build/vpu-obj/src/vpu/mailbox.c.o: VPU_CFLAGS += -DFIRMWARE_DATE=$(shell date +%s)u

build/%.bin: build/%.elf
	$(VPU)objcopy -O binary $< $@

build/bootcode.elf: $(call vpu_objs,$(STAGE1)) src/vpu/bootcode.ld
	$(vpu_link)

build/stage2.elf: $(call vpu_objs,$(STAGE2)) $(STAGE2_SHARED) src/vpu/stage2.ld
	$(vpu_link)

build/vpu-obj/src/vpu/stage2_image.S.o: build/stage2.bin

build/vpu-obj/%.o: % Makefile
	@mkdir -p $(dir $@)
	$(VPU)gcc $(VPU_CFLAGS) -c $< -o $@

clean:
	rm -rf build

-include $(VPU_OBJS:.o=.d)
