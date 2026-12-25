/* PiBoot runs from where the firmware puts kernel.img. */
ENTRY(_start)

/* The kernel's RAM window starts here; PiBoot and its payload must stay below. */
KERNEL_PHYS_BASE = 0x01000000;

SECTIONS
{
	. = 0x8000;
	.text : { KEEP(*(.text.start)) *(.text .text.*) }
	.rodata : { *(.rodata .rodata.*) }
	.data : { *(.data .data.*) }
	. = ALIGN(4096);
	.kernel : { KEEP(*(.kernel)) }
	. = ALIGN(4096);
	.ramdisk : { KEEP(*(.ramdisk)) }
	. = ALIGN(16);
	__image_end = .;
	__bss_start = .;
	.bss (NOLOAD) : { *(.bss .bss.* COMMON) }
	. = ALIGN(16);
	__bss_end = .;
	. += 0x4000;
	__stack_top = .;
	/DISCARD/ : { *(.ARM.exidx*) *(.comment) }
}

/* start.S relocates through a scratch copy at 32 MB. */
ASSERT(__image_end - 0x8000 <= 0x02000000 - 0x10000, "PiBoot image too large to relocate through 32 MB")
ASSERT(__stack_top <= KERNEL_PHYS_BASE, "PiBoot and its payload overlap the kernel's RAM window")
