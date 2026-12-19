/*
 * PiBoot: the stage the Pi firmware starts, in iBoot's role. It loads the
 * embedded Mach-O kernel at KERNEL_PHYS_BASE + (vmaddr - 0xC0000000), builds
 * an Apple device tree and boot_args after it, and enters the kernel with the
 * MMU off and r0 = &boot_args (physical).
 *
 * Physical layout from KERNEL_PHYS_BASE:
 *   [page 0: unused, the kernel links at virtBase + 0x1000]
 *   [kernel segments][device tree][boot_args]  <- topOfKernelData
 */
#include "piboot.h"

extern const uint8_t kernel_blob_start[], kernel_blob_end[];

int usb_powered;

#define ATAG_CORE	0x54410001u
#define ATAG_CMDLINE	0x54410009u
#define ATAG_NONE	0u

static const char *atags_cmdline(uint32_t atags)
{
	/* Only trust a pointer into low RAM that starts with ATAG_CORE. */
	if (atags == 0 || (atags & 3) || atags >= KERNEL_PHYS_BASE)
		return 0;
	const uint32_t *t = (const uint32_t *)atags;
	if (t[1] != ATAG_CORE)
		return 0;
	while (t[0] != 0 && t[1] != ATAG_NONE && (uint32_t)t < KERNEL_PHYS_BASE) {
		if (t[1] == ATAG_CMDLINE)
			return (const char *)&t[2];
		t += t[0];
	}
	return 0;
}

void piboot_main(uint32_t r0, uint32_t machine, uint32_t atags)
{
	(void)r0;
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
	if (mem_base != 0 || mem_size <= KERNEL_PHYS_BASE)
		panic("unexpected memory layout");

	uint32_t blob_size = (uint32_t)(kernel_blob_end - kernel_blob_start);
	printf("Loading Mach-O kernel (%u bytes):\n", blob_size);
	struct loaded_kernel k;
	macho_load(kernel_blob_start, blob_size, ARM_KERNEL_VIRT_BASE, KERNEL_PHYS_BASE, &k);

	uint32_t dt_phys = round_page(k.phys_end);
	printf("Handing over to the kernel\n");
	uint32_t dt_len = devtree_build((void *)dt_phys, 64 * 1024 + PIBOOT_LOG_SIZE, KERNEL_PHYS_BASE,
					mem_base + mem_size - KERNEL_PHYS_BASE, rev,
					piboot_log, piboot_log_len);
	uint32_t ba_phys = round_page(dt_phys + dt_len);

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
	const char *cmd = atags_cmdline(atags);
	strlcpy_(ba->CommandLine, cmd ? cmd : "debug=0x8 serial=3", BOOT_LINE_LENGTH);

	printf("Device tree %p (%u bytes), boot_args %p, top of kernel data %p\n",
	       dt_phys, dt_len, ba_phys, ba->topOfKernelData);
	printf("Command line: %s\n", ba->CommandLine);
	printf("Entering kernel at %p\n\n", k.entry_phys);
	piboot_jump(k.entry_phys, ba_phys);
}
