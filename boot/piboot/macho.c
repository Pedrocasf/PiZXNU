/* Loads a 32-bit ARM Mach-O kernel (MH_EXECUTE, static) into physical memory. */
#include "piboot.h"

#define MH_MAGIC		0xfeedfaceu
#define CPU_TYPE_ARM		12
#define LC_SEGMENT		0x1u
#define LC_UNIXTHREAD		0x5u
#define ARM_THREAD_STATE	1u

struct mach_header {
	uint32_t magic, cputype, cpusubtype, filetype, ncmds, sizeofcmds, flags;
};
struct load_command {
	uint32_t cmd, cmdsize;
};
struct segment_command {
	uint32_t cmd, cmdsize;
	char segname[16];
	uint32_t vmaddr, vmsize, fileoff, filesize, maxprot, initprot, nsects, flags;
};
struct thread_command {
	uint32_t cmd, cmdsize, flavor, count;
	uint32_t r[13], sp, lr, pc, cpsr;
};

int macho_load(const void *image, size_t size, uint32_t virt_base, uint32_t phys_base,
	       uint32_t phys_limit, struct loaded_kernel *out)
{
	const uint8_t *base = image;
	const struct mach_header *mh = image;
	uint32_t entry_virt = 0;

	if (size < sizeof(*mh) || mh->magic != MH_MAGIC || mh->cputype != CPU_TYPE_ARM)
		panic("kernel is not a 32-bit ARM Mach-O (magic %x cputype %x)",
		      mh->magic, mh->cputype);

	out->phys_end = phys_base;
	const uint8_t *p = base + sizeof(*mh);
	for (uint32_t i = 0; i < mh->ncmds; i++) {
		const struct load_command *lc = (const void *)p;
		if (lc->cmd == LC_SEGMENT) {
			const struct segment_command *sc = (const void *)p;
			if (sc->vmsize == 0)
				goto next;
			if (sc->vmaddr < virt_base)
				panic("segment %s at %p is below virtBase", sc->segname, sc->vmaddr);
			if (sc->fileoff + sc->filesize > size)
				panic("segment %s runs past the end of the image", sc->segname);
			uint32_t pa = sc->vmaddr - virt_base + phys_base;
			if (sc->vmsize > phys_limit - pa || pa >= phys_limit)
				panic("segment %s (%p + %x) runs past %p", sc->segname, pa,
				      sc->vmsize, phys_limit);
			printf("  %s%s %p -> phys %p (%x file, %x vm)\n", sc->segname,
			       strlen(sc->segname) < 8 ? "\t" : "", sc->vmaddr, pa,
			       sc->filesize, sc->vmsize);
			memcpy((void *)pa, base + sc->fileoff, sc->filesize);
			if (sc->vmsize > sc->filesize)
				memset((void *)(pa + sc->filesize), 0, sc->vmsize - sc->filesize);
			if (pa + sc->vmsize > out->phys_end)
				out->phys_end = pa + sc->vmsize;
		} else if (lc->cmd == LC_UNIXTHREAD) {
			const struct thread_command *tc = (const void *)p;
			if (tc->flavor == ARM_THREAD_STATE)
				entry_virt = tc->pc;
		}
next:
		p += lc->cmdsize;
	}
	if (entry_virt == 0)
		panic("kernel has no LC_UNIXTHREAD entry point");
	out->entry_phys = entry_virt - virt_base + phys_base;
	return 0;
}
