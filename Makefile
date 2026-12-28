# PiZXNU top-level build.
#
#   make early   PiBoot + the early-boot ARM kernel -> build/kernel.img, build/piboot.elf
#   make qemu    boot build/piboot.elf on QEMU's raspi0 (serial on stdio; Ctrl-A X quits)
#   make test    boot it headless and check the serial log (boot/qemu-smoke.sh),
#                then send kernels into PiBoot's load window (boot/qemu-piload.sh)
#   make sdcard  build/sdcard/: everything for the FAT boot partition of a real Pi Zero
#                (PiBoot with the early kernel)
#   make full    build the real XNU mach_kernel (tools/xnu-make), a PiBoot image
#                with it embedded -> build/kernel.full.img, and the HFS+ ramdisk
#   make test-full  boot that full kernel on QEMU with the ramdisk and check it
#                reaches BSD init
#   make test-threads  boot it with threadtest=1: context switches, kernel
#                preemption and user-mode code (osfmk/arm/thread_test.c)
#   make test-syscalls  boot it with user/systest.c as /sbin/launchd: system calls,
#                Mach traps, fork, exec and faults in user programs
#   make test-v3d-checks  test on this computer how the kernel checks jobs for
#                the 3D unit (user/v3dcheck.c); needs no kernel
#   make test-pvrtc  test on this computer how the OpenGL ES engine unpacks
#                PVRTC textures (user/gles/pvrtctest.c); needs no kernel
#   make ios-repair-image  build/kernel.repair.img: gives the folders of an older
#                iOS card the right owners (user/fixowners.c)
#   make gltest-image  build/kernel.gl.img: draws with OpenGL ES 2.0 on a real Pi,
#                      with iOS's libraries from its card
#   make eagltest-image  build/kernel.eagl.img: the same through iOS's own
#                      OpenGLES.framework, with our engine in a ramdisk
#   make ios-gl-image  build/kernel.iosgl.img: kernel.img for a card, as
#                      sdcard-ios makes it, with the OpenGL ES engine
#   make app-image APP=<some.app>  build/kernel.app.img: iOS with an app in
#                      place of YouTube, from a ramdisk
#   make install-image APP=<some.app>  the same with an app that installs that
#                      one on the card
#   make cube-image    build/kernel.cube.img: all of iOS with that engine, and an
#                      app that turns a cube behind the YouTube icon
#   make systest-image  build/kernel.sys.img: the same test for a real Pi
#   make threadtest-image  build/kernel.threads.img: the same test for a real Pi;
#                run it with tools/piload --piboot build/kernel.threads.img
#   make usbdiag-image  build/kernel.usbdiag.img: a PiBoot that blinks how far
#                the USB connection gets (boot/piboot/usbdiag.c)
#   make test-sd    boot it with the HFS+ image as a raw SD card and check that
#                the SDHCI driver mounts it as disk0
#   make test-sd-mbr  boot it with an MBR disk whose second primary partition is
#                the HFS+ image and check that it mounts as disk0s2
#   make test-sd-embedded  boot the SD-card PiBoot image with the HFS+ ramdisk
#                embedded and check that it mounts as md0
#   make sdcard-full  build/sdcard-full/: the full kernel and ramdisk embedded in
#                kernel.img, plus the firmware for the FAT boot partition
#
# The early kernel is built straight from its xnu sources here; `make full` uses
# the full XNU build in xnu/.

TOOLS    := $(CURDIR)/tools/prefix/bin
BUILD    := $(CURDIR)/build
XNU      := $(CURDIR)/xnu
CLANGINC := $(shell clang -print-resource-dir)/include

# Kernel: armv6 Mach-O, ARM (not Thumb) instructions.
KCC      := $(TOOLS)/arm-apple-darwin10-clang
KLD      := $(TOOLS)/arm-apple-darwin10-ld
KCFLAGS  := -arch armv6 -mno-thumb -mkernel -static -ffreestanding -nostdinc -fno-builtin \
            -fno-common -fno-stack-protector -msoft-float -O2 -g -Wall -Wextra \
            -Wno-unused-parameter -isystem $(CLANGINC) \
            -I$(XNU)/osfmk -I$(XNU)/pexpert -DPIZXNU_EARLY_KERNEL
KLDFLAGS := -arch armv6 -static -e __start -pagezero_size 0 -image_base 0xC0001000 \
            -sectalign __TEXT __text 0x1000 -dead_strip -no_uuid

EARLY_KERNEL_SRCS := $(XNU)/osfmk/arm/start.s $(XNU)/osfmk/arm/arm_init.c \
                     $(XNU)/pexpert/arm/pe_serial.c $(XNU)/pexpert/arm/pe_bcm2835.c \
                     $(XNU)/pexpert/arm/pe_usbserial.c \
                     $(XNU)/osfmk/arm/atomic.c $(XNU)/osfmk/arm/atomic_test.c \
                     $(XNU)/osfmk/arm/mmu_test.c \
                     $(XNU)/osfmk/arm/compiler_rt.c $(XNU)/osfmk/arm/string.c \
                     $(XNU)/osfmk/arm/crt_test.c \
                     $(XNU)/osfmk/arm/bcm2835_timer.c $(XNU)/osfmk/arm/timer_test.c
EARLY_KERNEL_OBJS := $(patsubst $(XNU)/%,$(BUILD)/early/%.o,$(EARLY_KERNEL_SRCS))

# PiBoot: bare-metal ELF for the ARM1176, linked at 0x8000.
BCC      := clang --target=armv6kz-none-eabi -mcpu=arm1176jzf-s -marm -mfloat-abi=soft
BCFLAGS  := -ffreestanding -nostdlib -fno-builtin -O2 -g -Wall -Wextra -I$(XNU)/pexpert
PIBOOT_SRCS := $(wildcard boot/piboot/*.c) boot/piboot/start.S
PIBOOT_OBJS := $(patsubst boot/piboot/%,$(BUILD)/piboot/%.o,$(PIBOOT_SRCS)) \
               $(BUILD)/piboot/pe_usbserial.c.o

QEMU     := $(TOOLS)/qemu-system-arm

# Full XNU mach_kernel (built by tools/xnu-make, not by this Makefile's early rules).
XNU_FULL_KERNEL := $(BUILD)/xnu/obj/DEVELOPMENT_ARM_BCM2835/mach_kernel
FULL_PIBOOT_ELF := $(BUILD)/piboot_full.elf
FULL_KERNEL_IMG := $(BUILD)/kernel.full.img
SD_PIBOOT_ELF := $(BUILD)/piboot_sd.elf
SD_KERNEL_IMG := $(BUILD)/kernel.sd.img
RAMDISK_IMG := $(BUILD)/ramdisk.img

# Raspberry Pi GPU firmware for the SD card. Broadcom's licence allows
# redistribution with LICENCE.broadcom, which goes on the card too.
FW_TAG   := 1.20260915
FW_URL   := https://raw.githubusercontent.com/raspberrypi/firmware/$(FW_TAG)/boot
FW_FILES := bootcode.bin start.elf fixup.dat LICENCE.broadcom
FW_CACHE := $(CURDIR)/tools/src/firmware-$(FW_TAG)

.PHONY: all early qemu test sdcard sdcard-full sdcard-ios full ramdisk test-full test-threads threadtest-image usbdiag-image systest-image gltest-image eagltest-image cube-image app-image install-image ios-gl-image ios-repair-image test-syscalls test-v3d-checks test-pvrtc test-sd test-sd-mbr test-sd-embedded clean
all: early
early: $(BUILD)/kernel.img

$(BUILD)/early/%.s.o: $(XNU)/%.s
	@mkdir -p $(dir $@)
	$(KCC) $(KCFLAGS) -x assembler-with-cpp -c $< -o $@

$(BUILD)/early/%.c.o: $(XNU)/%.c $(wildcard $(XNU)/pexpert/pexpert/arm/*.h) $(XNU)/osfmk/arm/early_io.h
	@mkdir -p $(dir $@)
	$(KCC) $(KCFLAGS) -c $< -o $@

$(BUILD)/mach_kernel.early: $(EARLY_KERNEL_OBJS)
	$(KLD) $(KLDFLAGS) -o $@ $^ 2>&1 | grep -v 'directory not found for option' || true
	@test -f $@

$(BUILD)/piboot/%.c.o: boot/piboot/%.c boot/piboot/piboot.h $(XNU)/pexpert/pexpert/arm/bcm2835.h
	@mkdir -p $(dir $@)
	$(BCC) $(BCFLAGS) -c $< -o $@

# The USB console driver is shared with the kernel.
$(BUILD)/piboot/pe_usbserial.c.o: $(XNU)/pexpert/arm/pe_usbserial.c $(XNU)/pexpert/pexpert/arm/usbserial.h
	@mkdir -p $(dir $@)
	$(BCC) $(BCFLAGS) -c $< -o $@

$(BUILD)/piboot/%.S.o: boot/piboot/%.S
	@mkdir -p $(dir $@)
	$(BCC) $(BCFLAGS) -c $< -o $@

$(BUILD)/piboot/kernel_blob.o: boot/piboot/kernel_blob.S $(BUILD)/mach_kernel.early
	$(BCC) $(BCFLAGS) -DKERNEL_FILE='"$(BUILD)/mach_kernel.early"' -c $< -o $@

$(BUILD)/piboot.elf: $(filter-out %/kernel_blob.S.o,$(PIBOOT_OBJS)) $(BUILD)/piboot/kernel_blob.o boot/piboot/piboot.ld
	ld.lld -T boot/piboot/piboot.ld -o $@ $(filter %.o,$^)

$(BUILD)/kernel.img: $(BUILD)/piboot.elf
	llvm-objcopy -O binary $< $@

qemu: $(BUILD)/kernel.img
	$(QEMU) -M raspi0 -kernel $(BUILD)/piboot.elf -serial mon:stdio -display none

test: $(BUILD)/kernel.img
	boot/qemu-smoke.sh
	boot/qemu-piload.sh

# The full XNU kernel. Always run tools/xnu-make (incremental) so header/source
# changes reach mach_kernel; then rebuild the PiBoot image that embeds it.
full:
	tools/xnu-make
	$(MAKE) $(FULL_KERNEL_IMG) $(RAMDISK_IMG)

ramdisk: $(RAMDISK_IMG)

$(RAMDISK_IMG): tools/make-hfs-ramdisk.py
	@mkdir -p $(dir $@)
	python3 tools/make-hfs-ramdisk.py --output $@

$(BUILD)/piboot/kernel_blob_full.o: boot/piboot/kernel_blob.S $(XNU_FULL_KERNEL)
	@mkdir -p $(dir $@)
	$(BCC) $(BCFLAGS) -DKERNEL_FILE='"$(XNU_FULL_KERNEL)"' -c $< -o $@

$(BUILD)/piboot/ramdisk_blob.o: boot/piboot/ramdisk_blob.S $(RAMDISK_IMG)
	@mkdir -p $(dir $@)
	$(BCC) $(BCFLAGS) -DRAMDISK_FILE='"$(RAMDISK_IMG)"' -c $< -o $@

$(BUILD)/piboot/main_embed.o: boot/piboot/main.c boot/piboot/piboot.h $(XNU)/pexpert/pexpert/arm/bcm2835.h
	@mkdir -p $(dir $@)
	$(BCC) $(BCFLAGS) -DPIBOOT_EMBED_RAMDISK -c $< -o $@

$(FULL_PIBOOT_ELF): $(PIBOOT_OBJS) $(BUILD)/piboot/kernel_blob_full.o boot/piboot/piboot.ld
	ld.lld -T boot/piboot/piboot.ld -o $@ $(PIBOOT_OBJS) $(BUILD)/piboot/kernel_blob_full.o

$(FULL_KERNEL_IMG): $(FULL_PIBOOT_ELF)
	llvm-objcopy -O binary $< $@

$(SD_PIBOOT_ELF): $(filter-out $(BUILD)/piboot/main.c.o,$(PIBOOT_OBJS)) $(BUILD)/piboot/main_embed.o $(BUILD)/piboot/kernel_blob_full.o $(BUILD)/piboot/ramdisk_blob.o boot/piboot/piboot.ld
	ld.lld -T boot/piboot/piboot.ld -o $@ $(filter %.o,$^)

$(SD_KERNEL_IMG): $(SD_PIBOOT_ELF)
	llvm-objcopy -O binary $< $@

test-full: full $(RAMDISK_IMG)
	boot/qemu-full.sh

$(BUILD)/piboot/main_threads.o: boot/piboot/main.c boot/piboot/piboot.h $(XNU)/pexpert/pexpert/arm/bcm2835.h
	@mkdir -p $(dir $@)
	$(BCC) $(BCFLAGS) -DPIBOOT_EXTRA_ARGS='" threadtest=2"' -c $< -o $@

$(BUILD)/piboot_threads.elf: $(filter-out $(BUILD)/piboot/main.c.o,$(PIBOOT_OBJS)) $(BUILD)/piboot/main_threads.o $(BUILD)/piboot/kernel_blob_full.o boot/piboot/piboot.ld
	ld.lld -T boot/piboot/piboot.ld -o $@ $(filter %.o,$^)

$(BUILD)/kernel.threads.img: $(BUILD)/piboot_threads.elf
	llvm-objcopy -O binary $< $@

# For a card with iOS on it (tools/make-ios-sd.py --boot): the firmware passes
# no arguments on the real Pi, so they are in the image.
IOS_ARGS ?= rd=disk0s1 hfsfirst=1 iosdev=N72DEV,iPod2,1
$(BUILD)/piboot/main_ios.o: boot/piboot/main.c boot/piboot/piboot.h $(XNU)/pexpert/pexpert/arm/bcm2835.h Makefile
	@mkdir -p $(dir $@)
	$(BCC) $(BCFLAGS) -DPIBOOT_EXTRA_ARGS='" $(IOS_ARGS)"' -c $< -o $@

$(BUILD)/piboot_ios.elf: $(filter-out $(BUILD)/piboot/main.c.o,$(PIBOOT_OBJS)) $(BUILD)/piboot/main_ios.o $(BUILD)/piboot/kernel_blob_full.o boot/piboot/piboot.ld
	ld.lld -T boot/piboot/piboot.ld -o $@ $(filter %.o,$^)

$(BUILD)/kernel.ios.img: $(BUILD)/piboot_ios.elf
	llvm-objcopy -O binary $< $@

# The boot partition's files for that card, with the OpenGL ES engine in the
# kernel's image. tools/install-sd makes all of the card.
sdcard-ios: full $(BUILD)/gltest $(addprefix $(FW_CACHE)/,$(FW_FILES)) boot/config.txt boot/cmdline.txt
	rm -f $(BUILD)/piboot/main_gles.o	# it may be from other IOS_ARGS
	$(MAKE) $(BUILD)/kernel.iosgl.img
	rm -rf $(BUILD)/sdcard-ios && mkdir -p $(BUILD)/sdcard-ios
	cp $(addprefix $(FW_CACHE)/,$(FW_FILES)) boot/config.txt boot/cmdline.txt \
	   $(BUILD)/sdcard-ios/
	cp $(BUILD)/kernel.iosgl.img $(BUILD)/sdcard-ios/kernel.img

# PiBoot with USB diagnostics on the LED and a load window that stays open.
$(BUILD)/piboot/main_usbdiag.o: boot/piboot/main.c boot/piboot/piboot.h $(XNU)/pexpert/pexpert/arm/bcm2835.h
	@mkdir -p $(dir $@)
	$(BCC) $(BCFLAGS) -DPIBOOT_USB_DIAG -c $< -o $@

$(BUILD)/piboot_usbdiag.elf: $(filter-out $(BUILD)/piboot/main.c.o,$(PIBOOT_OBJS)) $(BUILD)/piboot/main_usbdiag.o $(BUILD)/piboot/kernel_blob.o boot/piboot/piboot.ld
	ld.lld -T boot/piboot/piboot.ld -o $@ $(filter %.o,$^)

$(BUILD)/kernel.usbdiag.img: $(BUILD)/piboot_usbdiag.elf
	llvm-objcopy -O binary $< $@

usbdiag-image: $(BUILD)/kernel.usbdiag.img

threadtest-image: full
	$(MAKE) $(BUILD)/kernel.threads.img

# System calls: user/systest.c as /sbin/launchd on its own ramdisk.
V3D := $(XNU)/iokit/Drivers/graphics/drvBCM2835V3D
$(BUILD)/systest: user/systest.c user/v3d_jobs.h $(V3D)/v3d_user.h
	$(KCC) -arch armv6 -marm -static -ffreestanding -fno-builtin -fno-stack-protector \
	    -Os -Wall -Wextra -I$(V3D) -c -o $@.o $<
	$(KLD) -arch armv6 -static -e _start -o $@ $@.o

$(BUILD)/ramdisk.sys.img: $(BUILD)/systest tools/make-hfs-ramdisk.py
	python3 tools/make-hfs-ramdisk.py --init $(BUILD)/systest --packed --size-mb 1 --output $@

$(BUILD)/piboot/ramdisk_blob_sys.o: boot/piboot/ramdisk_blob.S $(BUILD)/ramdisk.sys.img
	@mkdir -p $(dir $@)
	$(BCC) $(BCFLAGS) -DRAMDISK_FILE='"$(BUILD)/ramdisk.sys.img"' -c $< -o $@

$(BUILD)/piboot_sys.elf: $(filter-out $(BUILD)/piboot/main.c.o,$(PIBOOT_OBJS)) $(BUILD)/piboot/main_embed.o $(BUILD)/piboot/kernel_blob_full.o $(BUILD)/piboot/ramdisk_blob_sys.o boot/piboot/piboot.ld
	ld.lld -T boot/piboot/piboot.ld -o $@ $(filter %.o,$^)

$(BUILD)/kernel.sys.img: $(BUILD)/piboot_sys.elf
	llvm-objcopy -O binary $< $@

# A program with iOS's libraries from the card, but without the rest of iOS:
# user/iosrun.c. build/gltest is what runs unless PROGRAM names another.
PROGRAM ?= $(BUILD)/gltest
$(BUILD)/gltest: tools/build-mesa.sh tools/ios-sdk $(shell find user/gles -type f)
	tools/build-mesa.sh

$(BUILD)/iosrun: user/iosrun.c
	$(KCC) -arch armv6 -marm -static -ffreestanding -fno-builtin -fno-stack-protector \
	    -Os -Wall -Wextra -c -o $@.o $<
	$(KLD) -arch armv6 -static -e _start -o $@ $@.o

$(BUILD)/ramdisk.gl.img: $(BUILD)/iosrun $(PROGRAM) tools/make-hfs-ramdisk.py
	python3 tools/make-hfs-ramdisk.py --init $(BUILD)/iosrun --program $(PROGRAM) --size-mb 11 --output $@

# The same with our OpenGL ES engine in place, where iOS's own framework finds
# it: a second volume after the first. build/eagltest is what runs.
$(BUILD)/eagltest $(BUILD)/engine/GLEngine: $(BUILD)/gltest

$(BUILD)/ramdisk.gles.img: $(BUILD)/engine/GLEngine user/gles/engine/Info.plist tools/make-hfs-ramdisk.py
	rm -rf $(BUILD)/engine/OpenGLES.framework
	mkdir -p $(BUILD)/engine/OpenGLES.framework/GLEngine.bundle
	cp user/gles/engine/Info.plist $(BUILD)/engine/OpenGLES.framework
	cp $(BUILD)/engine/GLEngine $(BUILD)/engine/OpenGLES.framework/GLEngine.bundle
	mkdir $(BUILD)/engine/OpenGLES.framework/GLRendererFloatPi.bundle
	cp $(BUILD)/engine/GLRendererFloatPi $(BUILD)/engine/OpenGLES.framework/GLRendererFloatPi.bundle
	python3 tools/make-hfs-ramdisk.py --folder $(BUILD)/engine/OpenGLES.framework --output $@

$(BUILD)/ramdisk.eagl.img: $(BUILD)/iosrun $(BUILD)/eagltest $(BUILD)/ramdisk.gles.img
	python3 tools/make-hfs-ramdisk.py --init $(BUILD)/iosrun --program $(BUILD)/eagltest --size-mb 1 --output $@.first
	cat $@.first $(BUILD)/ramdisk.gles.img > $@

$(BUILD)/piboot/ramdisk_blob_eagl.o: boot/piboot/ramdisk_blob.S $(BUILD)/ramdisk.eagl.img
	@mkdir -p $(dir $@)
	$(BCC) $(BCFLAGS) -DRAMDISK_FILE='"$(BUILD)/ramdisk.eagl.img"' -c $< -o $@

$(BUILD)/piboot_eagl.elf: $(filter-out $(BUILD)/piboot/main.c.o,$(PIBOOT_OBJS)) $(BUILD)/piboot/main_embed.o $(BUILD)/piboot/kernel_blob_full.o $(BUILD)/piboot/ramdisk_blob_eagl.o boot/piboot/piboot.ld
	ld.lld -T boot/piboot/piboot.ld -o $@ $(filter %.o,$^)

$(BUILD)/kernel.eagl.img: $(BUILD)/piboot_eagl.elf
	llvm-objcopy -O binary $< $@

# For a card: iOS's kernel with the engine in it, since the system's volume has
# no room. iOS sees it in the framework's folder; its partitions stay as they are.
$(BUILD)/piboot/ramdisk_blob_gles.o: boot/piboot/ramdisk_blob.S $(BUILD)/ramdisk.gles.img
	@mkdir -p $(dir $@)
	$(BCC) $(BCFLAGS) -DRAMDISK_FILE='"$(BUILD)/ramdisk.gles.img"' -c $< -o $@

$(BUILD)/piboot/main_gles.o: boot/piboot/main.c boot/piboot/piboot.h $(XNU)/pexpert/pexpert/arm/bcm2835.h Makefile
	@mkdir -p $(dir $@)
	$(BCC) $(BCFLAGS) -DPIBOOT_EMBED_RAMDISK -DPIBOOT_EXTRA_ARGS='" $(IOS_ARGS) rdover=/System/Library/Frameworks/OpenGLES.framework"' -c $< -o $@

$(BUILD)/piboot_gles.elf: $(filter-out $(BUILD)/piboot/main.c.o,$(PIBOOT_OBJS)) $(BUILD)/piboot/main_gles.o $(BUILD)/piboot/kernel_blob_full.o $(BUILD)/piboot/ramdisk_blob_gles.o boot/piboot/piboot.ld
	ld.lld -T boot/piboot/piboot.ld -o $@ $(filter %.o,$^)

$(BUILD)/kernel.iosgl.img: $(BUILD)/piboot_gles.elf
	llvm-objcopy -O binary $< $@

# iOS from the card with one app from a directory, at most 50 MB, in place of
# YouTube: make app-image APP=<some.app>. The app follows the image, which
# tools/piload sends as one.
$(BUILD)/piboot/main_app.o: boot/piboot/main.c boot/piboot/piboot.h $(XNU)/pexpert/pexpert/arm/bcm2835.h Makefile
	@mkdir -p $(dir $@)
	$(BCC) $(BCFLAGS) -DPIBOOT_APPENDED_RAMDISK -DPIBOOT_EXTRA_ARGS='" $(IOS_ARGS) rdover=/System/Library/Frameworks/OpenGLES.framework,/Applications/YouTube.app"' -c $< -o $@

$(BUILD)/piboot_app.elf: $(filter-out $(BUILD)/piboot/main.c.o,$(PIBOOT_OBJS)) $(BUILD)/piboot/main_app.o $(BUILD)/piboot/kernel_blob_full.o boot/piboot/piboot.ld
	ld.lld -T boot/piboot/piboot.ld -o $@ $(filter %.o,$^)

# An app that installs APP for good: user/gles/installer.
install-image: $(BUILD)/gltest
	@test -f "$(APP)/Info.plist" || { echo "APP=<some.app>, please"; exit 1; }
	mkdir -p $(BUILD)/engine/Installer.app
	test ! -e $(BUILD)/engine/Installer.app/payload || rm -r $(BUILD)/engine/Installer.app/payload
	mkdir $(BUILD)/engine/Installer.app/payload
	cp user/gles/installer/Info.plist $(BUILD)/engine/Installer.app
	cp $(BUILD)/installer $(BUILD)/engine/Installer.app/YouTube
	cp -R "$(APP)" $(BUILD)/engine/Installer.app/payload
	find $(BUILD)/engine/Installer.app/payload -type f | wc -l > $(BUILD)/engine/Installer.app/count
	du -sk --apparent-size $(BUILD)/engine/Installer.app/payload | cut -f1 > $(BUILD)/engine/Installer.app/size
	basename "$(APP)" > $(BUILD)/engine/Installer.app/name
	python3 -c 'import plistlib, sys, uuid; print(str(uuid.uuid5(uuid.NAMESPACE_URL, plistlib.load(open(sys.argv[1], "rb"))["CFBundleIdentifier"])).upper())' "$(APP)/Info.plist" > $(BUILD)/engine/Installer.app/home
	$(MAKE) app-image APP=$(BUILD)/engine/Installer.app

app-image: full
	$(MAKE) $(BUILD)/piboot_app.elf $(BUILD)/ramdisk.gles.img
	python3 tools/make-hfs-ramdisk.py --folder "$(APP)" --output $(BUILD)/ramdisk.app.img.app
	cat $(BUILD)/ramdisk.gles.img $(BUILD)/ramdisk.app.img.app > $(BUILD)/ramdisk.app.img
	llvm-objcopy -O binary $(BUILD)/piboot_app.elf $(BUILD)/piboot_app.bin
	python3 tools/append-ramdisk.py $(BUILD)/piboot_app.elf $(BUILD)/piboot_app.bin $(BUILD)/ramdisk.app.img $(BUILD)/kernel.app.img

# All of iOS from the card, with our engine and, in place of YouTube, which has
# nothing to connect to any more, an app that draws: user/gles/cube.
$(BUILD)/cube: $(BUILD)/gltest

$(BUILD)/ramdisk.cube.img: Makefile $(BUILD)/cube user/gles/cube/Info.plist $(BUILD)/ramdisk.gles.img
	rm -rf $(BUILD)/engine/YouTube.app
	mkdir -p $(BUILD)/engine/YouTube.app
	cp user/gles/cube/Info.plist $(BUILD)/engine/YouTube.app
	cp $(BUILD)/cube $(BUILD)/engine/YouTube.app/YouTube
	python3 tools/make-hfs-ramdisk.py --folder $(BUILD)/engine/YouTube.app --output $@.app
	cat $(BUILD)/ramdisk.gles.img $@.app > $@

$(BUILD)/piboot/ramdisk_blob_cube.o: boot/piboot/ramdisk_blob.S $(BUILD)/ramdisk.cube.img
	@mkdir -p $(dir $@)
	$(BCC) $(BCFLAGS) -DRAMDISK_FILE='"$(BUILD)/ramdisk.cube.img"' -c $< -o $@

$(BUILD)/piboot/main_cube.o: boot/piboot/main.c boot/piboot/piboot.h $(XNU)/pexpert/pexpert/arm/bcm2835.h Makefile
	@mkdir -p $(dir $@)
	$(BCC) $(BCFLAGS) -DPIBOOT_EMBED_RAMDISK -DPIBOOT_EXTRA_ARGS='" $(IOS_ARGS) rdover=/System/Library/Frameworks/OpenGLES.framework,/Applications/YouTube.app"' -c $< -o $@

$(BUILD)/piboot_cube.elf: $(filter-out $(BUILD)/piboot/main.c.o,$(PIBOOT_OBJS)) $(BUILD)/piboot/main_cube.o $(BUILD)/piboot/kernel_blob_full.o $(BUILD)/piboot/ramdisk_blob_cube.o boot/piboot/piboot.ld
	ld.lld -T boot/piboot/piboot.ld -o $@ $(filter %.o,$^)

$(BUILD)/kernel.cube.img: $(BUILD)/piboot_cube.elf
	llvm-objcopy -O binary $< $@

$(BUILD)/piboot/ramdisk_blob_gl.o: boot/piboot/ramdisk_blob.S $(BUILD)/ramdisk.gl.img
	@mkdir -p $(dir $@)
	$(BCC) $(BCFLAGS) -DRAMDISK_FILE='"$(BUILD)/ramdisk.gl.img"' -c $< -o $@

$(BUILD)/piboot_gl.elf: $(filter-out $(BUILD)/piboot/main.c.o,$(PIBOOT_OBJS)) $(BUILD)/piboot/main_embed.o $(BUILD)/piboot/kernel_blob_full.o $(BUILD)/piboot/ramdisk_blob_gl.o boot/piboot/piboot.ld
	ld.lld -T boot/piboot/piboot.ld -o $@ $(filter %.o,$^)

$(BUILD)/kernel.gl.img: $(BUILD)/piboot_gl.elf
	llvm-objcopy -O binary $< $@

# Repairs a card made with wrong folder owners: user/fixowners.c.
$(BUILD)/fixowners: user/fixowners.c
	$(KCC) -arch armv6 -marm -static -ffreestanding -fno-builtin -fno-stack-protector \
	    -Os -Wall -Wextra -I$(V3D) -c -o $@.o $<
	$(KLD) -arch armv6 -static -e _start -o $@ $@.o

$(BUILD)/ramdisk.repair.img: $(BUILD)/fixowners tools/make-hfs-ramdisk.py
	python3 tools/make-hfs-ramdisk.py --init $(BUILD)/fixowners --packed --size-mb 1 --output $@

$(BUILD)/piboot/ramdisk_blob_repair.o: boot/piboot/ramdisk_blob.S $(BUILD)/ramdisk.repair.img
	@mkdir -p $(dir $@)
	$(BCC) $(BCFLAGS) -DRAMDISK_FILE='"$(BUILD)/ramdisk.repair.img"' -c $< -o $@

$(BUILD)/piboot_repair.elf: $(filter-out $(BUILD)/piboot/main.c.o,$(PIBOOT_OBJS)) $(BUILD)/piboot/main_embed.o $(BUILD)/piboot/kernel_blob_full.o $(BUILD)/piboot/ramdisk_blob_repair.o boot/piboot/piboot.ld
	ld.lld -T boot/piboot/piboot.ld -o $@ $(filter %.o,$^)

$(BUILD)/kernel.repair.img: $(BUILD)/piboot_repair.elf
	llvm-objcopy -O binary $< $@

ios-repair-image: full
	$(MAKE) $(BUILD)/kernel.repair.img

gltest-image: full $(BUILD)/gltest
	$(MAKE) $(BUILD)/kernel.gl.img

eagltest-image: full $(BUILD)/gltest
	$(MAKE) $(BUILD)/kernel.eagl.img

ios-gl-image: full $(BUILD)/gltest
	$(MAKE) $(BUILD)/kernel.iosgl.img

cube-image: full $(BUILD)/gltest
	$(MAKE) $(BUILD)/kernel.cube.img

systest-image: full
	$(MAKE) $(BUILD)/kernel.sys.img

test-syscalls: full $(BUILD)/ramdisk.sys.img
	boot/qemu-syscalls.sh

test-v3d-checks:
	$(CURDIR)/boot/test-v3d-checks.sh

test-pvrtc:
	$(CURDIR)/boot/test-pvrtc.sh

test-threads: full $(RAMDISK_IMG)
	boot/qemu-threads.sh

test-sd: full $(RAMDISK_IMG)
	boot/qemu-sd.sh

test-sd-mbr: full $(RAMDISK_IMG)
	boot/qemu-sd-mbr.sh

test-sd-embedded: full
	$(MAKE) $(SD_KERNEL_IMG)
	boot/qemu-sd-embedded.sh

$(FW_CACHE)/%:
	@mkdir -p $(FW_CACHE)
	curl -fsSL $(FW_URL)/$* -o $@.tmp && mv $@.tmp $@

sdcard: $(BUILD)/kernel.img $(addprefix $(FW_CACHE)/,$(FW_FILES)) boot/config.txt boot/cmdline.txt
	rm -rf $(BUILD)/sdcard && mkdir -p $(BUILD)/sdcard
	cp $(addprefix $(FW_CACHE)/,$(FW_FILES)) boot/config.txt boot/cmdline.txt \
	   $(BUILD)/kernel.img $(BUILD)/sdcard/
	@echo "SD card boot files in $(BUILD)/sdcard; see docs/REAL_HARDWARE.md"

sdcard-full: full $(addprefix $(FW_CACHE)/,$(FW_FILES)) boot/config.txt boot/cmdline.txt
	$(MAKE) $(SD_KERNEL_IMG)
	rm -rf $(BUILD)/sdcard-full && mkdir -p $(BUILD)/sdcard-full
	cp $(addprefix $(FW_CACHE)/,$(FW_FILES)) boot/config.txt boot/cmdline.txt \
	   $(BUILD)/sdcard-full/
	cp $(SD_KERNEL_IMG) $(BUILD)/sdcard-full/kernel.img
	@echo "Full-kernel SD card boot files in $(BUILD)/sdcard-full (HFS+ ramdisk embedded in kernel.img); see docs/REAL_HARDWARE.md"

clean:
	rm -rf $(BUILD)
