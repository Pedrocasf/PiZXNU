/*
 * PiZXNU: ARM boot interface between the loader (PiBoot, in the role of
 * iBoot) and the kernel. Laid out like the iOS 4 boot_args so the kernel
 * side matches what iOS expects.
 *
 * Distributed under the Apple Public Source License 2.0, like the rest of xnu.
 */
#ifndef _PEXPERT_ARM_BOOT_H_
#define _PEXPERT_ARM_BOOT_H_

#include <stdint.h>

#define BOOT_LINE_LENGTH	256

/* Video information */
struct Boot_Video {
	uint32_t	v_baseAddr;	/* Base address of video memory (physical) */
	uint32_t	v_display;	/* Display Code (if applicable) */
	uint32_t	v_rowBytes;	/* Number of bytes per pixel row */
	uint32_t	v_width;	/* Width */
	uint32_t	v_height;	/* Height */
	uint32_t	v_depth;	/* Pixel Depth and other parameters */
};
typedef struct Boot_Video Boot_Video;

#define kBootArgsRevision	1
#define kBootArgsVersion1	1
#define kBootArgsVersion2	2
#define kBootArgsVersion3	3
#define kBootArgsVersion	kBootArgsVersion3

typedef struct boot_args {
	uint16_t	Revision;		/* Revision of boot_args structure */
	uint16_t	Version;		/* Version of boot_args structure */
	uint32_t	virtBase;		/* Virtual base of the kernel's RAM window */
	uint32_t	physBase;		/* Physical address that virtBase maps to */
	uint32_t	memSize;		/* Bytes of RAM from physBase */
	uint32_t	topOfKernelData;	/* Physical end of kernel, device tree, boot_args */
	Boot_Video	Video;			/* Video information */
	uint32_t	machineType;		/* Machine type */
	void		*deviceTreeP;		/* Base of flattened device tree (virtual) */
	uint32_t	deviceTreeLength;	/* Length of flattened tree */
	char		CommandLine[BOOT_LINE_LENGTH];	/* Passed in command line */
} boot_args;

/* machineType values. */
#define kBootMachineBCM2835	0x2835	/* Raspberry Pi Zero / Zero W / 1 */

/*
 * Kernel virtual layout. virtBase is fixed: the kernel links at
 * ARM_KERNEL_VIRT_BASE + 0x1000 (see LDFLAGS_KERNEL_*ARM in makedefs).
 */
#define ARM_KERNEL_VIRT_BASE	0xC0000000u

#endif /* _PEXPERT_ARM_BOOT_H_ */
