/* The Mach-O kernel PiBoot loads, embedded at build time. */
	.section .kernel, "a"
	.balign 4096
	.globl kernel_blob_start, kernel_blob_end
kernel_blob_start:
	.incbin KERNEL_FILE
kernel_blob_end:
