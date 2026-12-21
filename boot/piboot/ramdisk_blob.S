/* The HFS+ root image embedded in the SD-card PiBoot variant. */
	.section .ramdisk, "a"
	.balign 4096
	.globl ramdisk_blob_start, ramdisk_blob_end
ramdisk_blob_start:
	.incbin RAMDISK_FILE
ramdisk_blob_end:
