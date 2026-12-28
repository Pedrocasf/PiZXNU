/*
 * PiBoot: the stage the Pi firmware starts, in iBoot's role. It loads the
 * embedded Mach-O kernel at KERNEL_PHYS_BASE + (vmaddr - 0xC0000000), builds
 * an Apple device tree and boot_args after it, and enters the kernel with the
 * MMU off and r0 = &boot_args (physical).
 *
 * Before that it opens a load window (loader.c) in which a host can send a
 * kernel, or a whole new PiBoot image, over USB or the UART instead.
 *
 * Physical layout from KERNEL_PHYS_BASE:
 *   [page 0: unused, the kernel links at virtBase + 0x1000]
 *   [kernel segments][ramdisk (if an initrd)][device tree][boot_args]
 *                                                <- topOfKernelData
 *   ...
 *   [STAGING_BASE: an image received by the loader, up to STAGING_MAX]
 */
#include "piboot.h"
#include <pexpert/arm/usbserial.h>

extern const uint8_t kernel_blob_start[], kernel_blob_end[];
#ifdef PIBOOT_EMBED_RAMDISK
extern const uint8_t ramdisk_blob_start[], ramdisk_blob_end[];
#endif

int usb_powered;

#define STAGING_BASE	0x08000000u	/* 128 MB: kernels must end below this */
#define STAGING_MAX	(64u << 20)

extern char __image_end[];	/* piboot.ld */
#define LOAD_WINDOW_S	3		/* default; "piload=<seconds>" on the command line */

static int strncmp_(const char *a, const char *b, size_t n)
{
	for (; n; n--, a++, b++)
		if (*a != *b || !*a)
			return (unsigned char)*a - (unsigned char)*b;
	return 0;
}

/* Value of "key=<decimal>" in the command line, or def. */
static uint32_t cmdline_uint(const char *cmd, const char *key, uint32_t def)
{
	size_t kl = strlen(key);
	for (const char *p = cmd; p && *p; p++) {
		if ((p == cmd || p[-1] == ' ') && strncmp_(p, key, kl) == 0 && p[kl] == '=') {
			uint32_t v = 0;
			for (p += kl + 1; *p >= '0' && *p <= '9'; p++)
				v = v * 10 + (uint32_t)(*p - '0');
			return v;
		}
	}
	return def;
}

#define ATAG_CORE	0x54410001u
#define ATAG_CMDLINE	0x54410009u
#define ATAG_INITRD2	0x54420005u
#define ATAG_NONE	0u

struct atag_info {
	const char *cmdline;
	uint32_t initrd_start;
	uint32_t initrd_size;
};

static void atags_parse(uint32_t atags, struct atag_info *info)
{
	memset(info, 0, sizeof(*info));

	/* Only trust a pointer into low RAM that starts with ATAG_CORE. */
	if (atags == 0 || (atags & 3) || atags >= KERNEL_PHYS_BASE)
		return;
	const uint32_t *t = (const uint32_t *)atags;
	if (t[1] != ATAG_CORE)
		return;
	while ((uint32_t)t < KERNEL_PHYS_BASE) {
		uint32_t size = t[0];
		uint32_t type = t[1];

		if (size == 0 || type == ATAG_NONE)
			break;
		if (size < 2)
			break;
		if (type == ATAG_CMDLINE && size >= 3)
			info->cmdline = (const char *)&t[2];
		else if (type == ATAG_INITRD2 && size >= 4) {
			info->initrd_start = t[2];
			info->initrd_size = t[3];
		}
		t += size;
	}
}

/* True if "key=..." is a whitespace-separated token of the command line. */
static int cmdline_has_key(const char *cmd, const char *key)
{
	size_t kl = strlen(key);

	for (const char *p = cmd; p && *p; p++) {
		if ((p == cmd || p[-1] == ' ') && strncmp_(p, key, kl) == 0 &&
		    p[kl] == '=')
			return 1;
	}
	return 0;
}

void piboot_main(uint32_t r0, uint32_t machine, uint32_t atags)
{
	led_init();
	led_set(1);		/* solid: PiBoot is running */
	uart_init();
	printf("\nPiBoot for PiZXNU (BCM2835), machine %x, atags %p\n", machine, atags);

	uint32_t mem_base = 0, mem_size = 0, rev = 0;
	if (mbox_get_arm_memory(&mem_base, &mem_size) != 0)
		panic("mailbox: cannot read ARM memory size");
	mbox_get_board_revision(&rev);
	/* The kernel's USB console needs the OTG controller powered. */
	usb_powered = mbox_power_on(MBOX_POWER_USB) == 0;
	printf("ARM RAM %p-%p (%u MB), board revision %x, USB %s\n", mem_base,
	       mem_base + mem_size, mem_size >> 20, rev, usb_powered ? "powered" : "unavailable");
	if (mem_base != 0 || mem_size < STAGING_BASE + STAGING_MAX)
		panic("unexpected memory layout");
#ifndef PIBOOT_USB_DIAG		/* else usb_diag_window() brings it up */
	console_usb_start();
#endif

	struct atag_info ai;
	atags_parse(atags, &ai);
	const char *cmd = ai.cmdline;
	uint32_t mem_end = mem_base + mem_size;
	const char *initrd_source = "ATAG";

#ifdef PIBOOT_EMBED_RAMDISK
	/*
	 * The real Pi firmware can pass no ATAGS at all (atags == 0), so the
	 * SD-card PiBoot image embeds the HFS+ root image as a fallback.
	 */
	if (ai.initrd_size == 0) {
		ai.initrd_start = (uint32_t)(uintptr_t)ramdisk_blob_start;
		ai.initrd_size = (uint32_t)(ramdisk_blob_end - ramdisk_blob_start);
		initrd_source = "embedded image";
	}
#endif

#ifdef PIBOOT_APPENDED_RAMDISK
	/*
	 * A ramdisk too large for the image follows it: "PZRD", its size, the
	 * size inverted, 0. It is still where the PiBoot before us received it,
	 * since start.S moves only the image. For tools/piload, not for cards.
	 */
	uint32_t *appended = (uint32_t *)(uintptr_t)(STAGING_BASE +
	    ((uint32_t)(uintptr_t)__image_end - 0x8000));
	if (ai.initrd_size == 0 && appended[0] == 0x44525a50 &&
	    appended[2] == ~appended[1]) {
		ai.initrd_start = (uint32_t)(uintptr_t)&appended[4];
		ai.initrd_size = appended[1];
		initrd_source = "received image";
		appended[0] = 0;
	}
#endif

	/*
	 * The firmware/QEMU may pass an initrd as ATAG_INITRD2; the SD-card
	 * image uses the embedded fallback above. Validate it now because the
	 * load window and the kernel load can both overwrite memory.
	 */
	if (ai.initrd_size) {
		if (ai.initrd_start < mem_base || ai.initrd_start >= mem_end ||
		    ai.initrd_size > mem_end - ai.initrd_start)
			panic("bad %s initrd %p/%u", initrd_source,
			    ai.initrd_start, ai.initrd_size);
		printf("Initrd from %s: %p, %u bytes\n", initrd_source,
		    (void *)(uintptr_t)ai.initrd_start, ai.initrd_size);
	}

	const uint8_t *image = kernel_blob_start;
	uint32_t image_len = (uint32_t)(kernel_blob_end - kernel_blob_start);
	uint32_t phys_limit = mem_end;
	const char *source = "embedded";
	struct loaded_image li;
#ifdef PIBOOT_USB_DIAG
	usb_diag_window(STAGING_BASE, STAGING_MAX, &li);
	int received = 1;
#else
	int received = 0;
#endif
	int initrd_overlaps_staging = ai.initrd_size &&
	    ai.initrd_start < STAGING_BASE + STAGING_MAX &&
	    ai.initrd_start + ai.initrd_size > STAGING_BASE;
	if (!received && initrd_overlaps_staging) {
		printf("Initrd overlaps the load window; not opening it\n");
	} else if (received || loader_window(cmdline_uint(cmd, "piload", LOAD_WINDOW_S) * 1000000u,
				 STAGING_BASE, STAGING_MAX, &li) == 0) {
		if (li.type == 1) {
			printf("Starting the received PiBoot\n\n");
			usbser_shutdown(200000);
			piboot_chain((uint32_t)li.data, r0, machine, atags);
		}
		image = li.data;
		image_len = li.len;
		phys_limit = STAGING_BASE;
		source = "received";
	}

	printf("Loading %s Mach-O kernel (%u bytes):\n", source, image_len);
	struct loaded_kernel k;
	macho_load(image, image_len, ARM_KERNEL_VIRT_BASE, KERNEL_PHYS_BASE, phys_limit, &k);

	/* If the kernel load reached the ATAG initrd, it has already been lost. */
	if (ai.initrd_size && ai.initrd_start < round_page(k.phys_end) &&
	    ai.initrd_start + ai.initrd_size > KERNEL_PHYS_BASE)
		panic("kernel load overlaps the initrd");

	uint32_t next_phys = round_page(k.phys_end);
	uint32_t ramdisk_phys = 0;
	uint32_t ramdisk_size = 0;
	if (ai.initrd_size) {
		ramdisk_phys = next_phys;
		ramdisk_size = round_page(ai.initrd_size);
		if (ramdisk_phys > phys_limit ||
		    ramdisk_size > phys_limit - ramdisk_phys)
			panic("ramdisk does not fit below %p", phys_limit);
		if (ramdisk_phys < ai.initrd_start + ai.initrd_size &&
		    ai.initrd_start < ramdisk_phys + ramdisk_size)
			panic("initrd source overlaps the ramdisk destination");
		printf("Copying initrd %u bytes from %p to %p\n",
		       ai.initrd_size, ai.initrd_start, ramdisk_phys);
		memcpy((void *)ramdisk_phys, (const void *)ai.initrd_start,
		       ai.initrd_size);
		if (ramdisk_size > ai.initrd_size)
			memset((void *)(ramdisk_phys + ai.initrd_size), 0,
			       ramdisk_size - ai.initrd_size);
		next_phys = ramdisk_phys + ramdisk_size;
	}

	char cmdline[BOOT_LINE_LENGTH];
	strlcpy_(cmdline, cmd ? cmd : "debug=0x8 serial=3", sizeof(cmdline));
#ifdef PIBOOT_EXTRA_ARGS
	/* The firmware may not pass cmdline.txt at all. */
	if (strlen(cmdline) + strlen(PIBOOT_EXTRA_ARGS) >= sizeof(cmdline))
		panic("command line too long for the extra arguments");
	strlcat_(cmdline, PIBOOT_EXTRA_ARGS, sizeof(cmdline));
#endif
	if (ramdisk_size &&
	    !cmdline_has_key(cmdline, "rd") && !cmdline_has_key(cmdline, "rootdev")) {
		if (strlen(cmdline) + strlen(" rd=md0") >= sizeof(cmdline))
			panic("command line too long for rd=md0");
		strlcat_(cmdline, " rd=md0", sizeof(cmdline));
	}

	uint32_t dt_phys = round_page(next_phys);
	if (dt_phys > phys_limit ||
	    phys_limit - dt_phys < 64 * 1024 + PIBOOT_LOG_SIZE)
		panic("not enough room for the device tree");
	printf("Handing over to the kernel\n");
	uint32_t dt_len = devtree_build((void *)dt_phys, 64 * 1024 + PIBOOT_LOG_SIZE, KERNEL_PHYS_BASE,
					mem_base + mem_size - KERNEL_PHYS_BASE, rev,
					ramdisk_phys, ramdisk_size,
					piboot_log, piboot_log_len, cmdline);
	uint32_t ba_phys = round_page(dt_phys + dt_len);
	if (ba_phys > phys_limit || phys_limit - ba_phys < sizeof(boot_args))
		panic("not enough room for boot_args");

	boot_args *ba = (boot_args *)ba_phys;
	memset(ba, 0, sizeof(*ba));
	ba->Revision = kBootArgsRevision;
	ba->Version = kBootArgsVersion;
	ba->virtBase = ARM_KERNEL_VIRT_BASE;
	ba->physBase = KERNEL_PHYS_BASE;
	ba->memSize = mem_base + mem_size - KERNEL_PHYS_BASE;
	ba->topOfKernelData = round_page(ba_phys + sizeof(*ba));
	ba->machineType = kBootMachineBCM2835;
	ba->deviceTreeP = (void *)(dt_phys - KERNEL_PHYS_BASE + ARM_KERNEL_VIRT_BASE);
	ba->deviceTreeLength = dt_len;
	strlcpy_(ba->CommandLine, cmdline, BOOT_LINE_LENGTH);

	printf("Device tree %p (%u bytes), boot_args %p, top of kernel data %p\n",
	       dt_phys, dt_len, ba_phys, ba->topOfKernelData);
	printf("Command line: %s\n", ba->CommandLine);
	printf("Entering kernel at %p\n\n", k.entry_phys);
	/* The kernel brings the USB console up again; the host sees a replug. */
	usbser_shutdown(200000);
	piboot_jump(k.entry_phys, ba_phys);
}
