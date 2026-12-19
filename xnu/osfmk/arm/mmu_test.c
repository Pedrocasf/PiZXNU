/*
 * Copyright (c) 2000-2007 Apple Computer, Inc. All rights reserved.
 *
 * @APPLE_OSREFERENCE_LICENSE_HEADER_START@
 * 
 * This file contains Original Code and/or Modifications of Original Code
 * as defined in and that are subject to the Apple Public Source License
 * Version 2.0 (the 'License'). You may not use this file except in
 * compliance with the License. The rights granted to you under the License
 * may not be used to create, or enable the creation or redistribution of,
 * unlawful or unlicensed copies of an Apple operating system, or to
 * circumvent, violate, or enable the circumvention or violation of, any
 * terms of an Apple operating system software license agreement.
 * 
 * Please obtain a copy of the License at
 * http://www.opensource.apple.com/apsl/ and read it before using this file.
 * 
 * The Original Code and all software distributed under the License are
 * distributed on an 'AS IS' basis, WITHOUT WARRANTY OF ANY KIND, EITHER
 * EXPRESS OR IMPLIED, AND APPLE HEREBY DISCLAIMS ALL SUCH WARRANTIES,
 * INCLUDING WITHOUT LIMITATION, ANY WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE, QUIET ENJOYMENT OR NON-INFRINGEMENT.
 * Please see the License for the specific language governing rights and
 * limitations under the License.
 * 
 * @APPLE_OSREFERENCE_LICENSE_HEADER_END@
 */


/*
 * PiZXNU: MMU self-test, linked only into the early kernel and run at boot;
 * `make test` checks it on QEMU. It checks what pmap.c relies on, with the
 * same descriptor constants (arm/proc_reg.h):
 *
 *   - high vectors through a coarse table in the top megabyte
 *   - the TTBCR.N = 1 split: an 8 KB user table in TTBR0, the boot table
 *     in TTBR1, and an all-fault TTBR0 table for kernel threads
 *   - each access-permission encoding, for privileged accesses and for
 *     user ones (LDRT/STRT), including the no-access and read-only states
 *     the reference/modify emulation uses
 *   - XN (reported, not required: QEMU doesn't enforce it before ARMv7),
 *     and non-global mappings told apart by ASID across pmap_switch's
 *     TTBR0/CONTEXTIDR sequence
 *
 * Faults are caught by a vector page at 0xFFFF0000, which records the
 * fault status and resumes after the faulting instruction.
 */

#include <stdint.h>
#include <arm/proc_reg.h>

int	arm_mmu_selftest(uint32_t virt_base, uint32_t phys_base, uint32_t *bootpt,
	    unsigned int *failed);

/* Fault status left by the handlers: 0, or 0x80000000 | FSR. */
volatile uint32_t	mmu_probe_fault;
volatile uint32_t	mmu_probe_far;
volatile uint32_t	mmu_probe_resume;	/* where a prefetch abort returns */
uint32_t		mmu_selftest_status;	/* fault status at the first failed check */
int			mmu_selftest_xn;	/* executing from an XN page faulted */

uint32_t	mmu_probe_read(uint32_t va, uint32_t *val);	/* privileged */
uint32_t	mmu_probe_write(uint32_t va, uint32_t val);
uint32_t	mmu_probe_read_user(uint32_t va, uint32_t *val);	/* LDRT */
uint32_t	mmu_probe_write_user(uint32_t va, uint32_t val);	/* STRT */
uint32_t	mmu_probe_exec(uint32_t va);			/* calls va(), a "bx lr" */
void		mmu_vec_dabt(void);
void		mmu_vec_pabt(void);
void		mmu_vec_hang(void);

__asm__(
	".text\n"
	".align 2\n"
	".globl _mmu_probe_read\n"
"_mmu_probe_read:\n"
	"	ldr	r2, Lmp_fault\n"
	"	mov	r3, #0\n"
	"	str	r3, [r2]\n"
	"	ldr	r3, [r0]\n"
	"	str	r3, [r1]\n"
	"	ldr	r0, [r2]\n"
	"	bx	lr\n"
	".globl _mmu_probe_write\n"
"_mmu_probe_write:\n"
	"	ldr	r2, Lmp_fault\n"
	"	mov	r3, #0\n"
	"	str	r3, [r2]\n"
	"	str	r1, [r0]\n"
	"	ldr	r0, [r2]\n"
	"	bx	lr\n"
	".globl _mmu_probe_read_user\n"
"_mmu_probe_read_user:\n"
	"	ldr	r2, Lmp_fault\n"
	"	mov	r3, #0\n"
	"	str	r3, [r2]\n"
	"	ldrt	r3, [r0]\n"
	"	str	r3, [r1]\n"
	"	ldr	r0, [r2]\n"
	"	bx	lr\n"
	".globl _mmu_probe_write_user\n"
"_mmu_probe_write_user:\n"
	"	ldr	r2, Lmp_fault\n"
	"	mov	r3, #0\n"
	"	str	r3, [r2]\n"
	"	strt	r1, [r0]\n"
	"	ldr	r0, [r2]\n"
	"	bx	lr\n"
	".globl _mmu_probe_exec\n"
"_mmu_probe_exec:\n"
	"	push	{r4, lr}\n"
	"	ldr	r2, Lmp_fault\n"
	"	mov	r3, #0\n"
	"	str	r3, [r2]\n"
	"	ldr	r3, Lmp_resume\n"
	"	adr	r1, 1f\n"
	"	str	r1, [r3]\n"
	"	blx	r0\n"
"1:	ldr	r2, Lmp_fault\n"
	"	ldr	r0, [r2]\n"
	"	pop	{r4, pc}\n"

	/* Data abort: record DFSR and DFAR, skip the faulting instruction. */
	".globl _mmu_vec_dabt\n"
"_mmu_vec_dabt:\n"
	"	push	{r0, r1}\n"
	"	mrc	p15, 0, r0, c5, c0, 0\n"
	"	orr	r0, r0, #0x80000000\n"
	"	ldr	r1, Lmp_fault\n"
	"	str	r0, [r1]\n"
	"	mrc	p15, 0, r0, c6, c0, 0\n"
	"	ldr	r1, Lmp_far\n"
	"	str	r0, [r1]\n"
	"	pop	{r0, r1}\n"
	"	subs	pc, lr, #4\n"

	/* Prefetch abort: record IFSR, return to mmu_probe_exec. */
	".globl _mmu_vec_pabt\n"
"_mmu_vec_pabt:\n"
	"	mrc	p15, 0, lr, c5, c0, 1\n"
	"	orr	lr, lr, #0x80000000\n"
	"	str	lr, [sp, #-4]!\n"
	"	ldr	lr, Lmp_fault\n"
	"	push	{r0}\n"
	"	ldr	r0, [sp, #4]\n"
	"	str	r0, [lr]\n"
	"	pop	{r0}\n"
	"	add	sp, sp, #4\n"
	"	ldr	lr, Lmp_resume\n"
	"	ldr	lr, [lr]\n"
	"	movs	pc, lr\n"

	".globl _mmu_vec_hang\n"
"_mmu_vec_hang:\n"
	"	b	_mmu_vec_hang\n"

	".align 2\n"
"Lmp_fault:	.long	_mmu_probe_fault\n"
"Lmp_far:	.long	_mmu_probe_far\n"
"Lmp_resume:	.long	_mmu_probe_resume\n"
);

#define HIGH_VECTORS	0xFFFF0000u
#define TEST_VA		0x00100000u	/* a user address */
#define UNMAPPED_KVA	0xE0000000u	/* nothing there in the early kernel */

#define FSR_STATUS(f)	((f) & 0x40F)
#define FSR_TRANS_SECT	0x5
#define FSR_PERM_PAGE	0xF
#define FAULTED(f, st)	(((f) & 0x80000000u) && FSR_STATUS(f) == (st))

static uint32_t vec_page[1024] __attribute__((aligned(4096)));
static uint32_t hi_l2[256] __attribute__((aligned(1024)));
static uint32_t user_l1_a[2048] __attribute__((aligned(8192)));
static uint32_t user_l1_b[2048] __attribute__((aligned(8192)));
static uint32_t empty_l1[2048] __attribute__((aligned(8192)));
static uint32_t user_l2_a[256] __attribute__((aligned(1024)));
static uint32_t user_l2_b[256] __attribute__((aligned(1024)));
static uint32_t page_a[1024] __attribute__((aligned(4096)));
static uint32_t page_b[1024] __attribute__((aligned(4096)));
static uint32_t abt_stack[64] __attribute__((aligned(8)));

static uint32_t v2p_off;

static inline uint32_t
v2p(const void *va)
{
	return (uint32_t)va - v2p_off;
}

static void
clean(const void *va, uint32_t len)
{
	uint32_t a;

	for (a = (uint32_t)va & ~31u; a < (uint32_t)va + len; a += 32)
		arm_dcache_clean_line(a);
	arm_dsb();
}

static uint32_t
read_sctlr(void)
{
	uint32_t v;
	__asm__ volatile("mrc p15, 0, %0, c1, c0, 0" : "=r"(v));
	return v;
}

static void
write_sctlr(uint32_t v)
{
	__asm__ volatile("mcr p15, 0, %0, c1, c0, 0" :: "r"(v) : "memory");
	arm_isb();
}

static void
set_abort_stack(void *top)
{
	uint32_t cpsr;
	__asm__ volatile(
	    "mrs	%0, cpsr\n\t"
	    "cps	#0x17\n\t"		/* abort mode */
	    "mov	sp, %1\n\t"
	    "msr	cpsr_c, %0\n\t"
	    : "=&r"(cpsr) : "r"(top) : "memory");
}

static void
icache_inval(void)
{
	__asm__ volatile(
	    "mcr p15, 0, %0, c7, c5, 0\n\tmcr p15, 0, %0, c7, c5, 0\n\t"
	    "mcr p15, 0, %0, c7, c5, 0\n\tmcr p15, 0, %0, c7, c5, 0\n\t"
	    "nop\n\tnop\n\tnop\n\tnop\n\tnop\n\tnop\n\tnop\n\tnop\n\tnop\n\tnop\n\tnop\n\t"
	    "mcr p15, 0, %0, c7, c5, 6\n\t"
	    :: "r"(0) : "memory");
	arm_isb();
}

/* pmap_switch's sequence, through the reserved ASID 0. */
static void
switch_ttbr0(uint32_t *l1, unsigned int asid)
{
	arm_set_contextidr(0);
	arm_isb();
	arm_set_ttbr0(v2p(l1) | ARM_TTBR_ATTR);
	arm_isb();
	arm_set_contextidr(asid);
	arm_isb();
}

static void
set_pte(uint32_t *pte, uint32_t val, uint32_t va, unsigned int asid)
{
	*pte = val;
	arm_sync_tt(pte);
	arm_tlb_flush_mva(va, asid);
}

int
arm_mmu_selftest(uint32_t virt_base, uint32_t phys_base, uint32_t *bootpt,
    unsigned int *failed)
{
	uint32_t sctlr = read_sctlr(), f = 0, v, i;
	uint32_t *pte_a = &user_l2_a[(TEST_VA >> 12) & 0xFF];
	const uint32_t user_page = ARM_PTE_SMALL | ARM_PTE_MEM_WB | ARM_PTE_NG;
	int n = 0;

	*failed = 0;
#define CHECK(cond)	do { n++; if (!(cond) && *failed == 0) { *failed = n; mmu_selftest_status = f; } } while (0)

	v2p_off = virt_base - phys_base;
	set_abort_stack(&abt_stack[64]);

	/* Vector page: "ldr pc, [pc, #24]" to a table of handlers. */
	for (i = 0; i < 8; i++)
		vec_page[i] = 0xE59FF018;
	vec_page[8 + 0] = (uint32_t)mmu_vec_hang;	/* reset */
	vec_page[8 + 1] = (uint32_t)mmu_vec_hang;	/* undefined */
	vec_page[8 + 2] = (uint32_t)mmu_vec_hang;	/* SWI */
	vec_page[8 + 3] = (uint32_t)mmu_vec_pabt;
	vec_page[8 + 4] = (uint32_t)mmu_vec_dabt;
	vec_page[8 + 5] = (uint32_t)mmu_vec_hang;
	vec_page[8 + 6] = (uint32_t)mmu_vec_hang;	/* IRQ */
	vec_page[8 + 7] = (uint32_t)mmu_vec_hang;	/* FIQ */
	clean(vec_page, 64);
	icache_inval();

	/* Top megabyte: a coarse table with the vectors, privileged read-only. */
	hi_l2[(HIGH_VECTORS >> 12) & 0xFF] = v2p(vec_page) | ARM_PTE_SMALL |
	    ARM_PTE_MEM_WB | ARM_PTE_AP_KRO;
	clean(hi_l2, sizeof(hi_l2));
	bootpt[0xFFF] = v2p(hi_l2) | ARM_TTE_TYPE_TABLE;
	arm_sync_tt(&bootpt[0xFFF]);
	arm_tlb_flush_all();
	write_sctlr(sctlr | (1u << 13));		/* SCTLR.V: high vectors */

	f = mmu_probe_read(UNMAPPED_KVA, &v);		/* 1: faults are caught */
	CHECK(FAULTED(f, FSR_TRANS_SECT) && mmu_probe_far == UNMAPPED_KVA);
	f = mmu_probe_read(HIGH_VECTORS, &v);		/* 2: vectors readable */
	CHECK(f == 0 && v == 0xE59FF018);
	f = mmu_probe_write(HIGH_VECTORS + 0x40, 0);	/* 3: ...but not writable */
	CHECK(FAULTED(f, FSR_PERM_PAGE));

	/* Split the address space; user table A maps TEST_VA to page_a. */
	page_a[0] = 0xA0A0A0A0;
	page_b[0] = 0xB0B0B0B0;
	clean(page_a, 4);
	clean(page_b, 4);
	user_l1_a[TEST_VA >> 20] = v2p(user_l2_a) | ARM_TTE_TYPE_TABLE;
	user_l1_b[TEST_VA >> 20] = v2p(user_l2_b) | ARM_TTE_TYPE_TABLE;
	user_l2_a[(TEST_VA >> 12) & 0xFF] = v2p(page_a) | user_page | ARM_PTE_AP_RW;
	user_l2_b[(TEST_VA >> 12) & 0xFF] = v2p(page_b) | user_page | ARM_PTE_AP_RW;
	clean(user_l1_a, sizeof(user_l1_a));
	clean(user_l1_b, sizeof(user_l1_b));
	clean(empty_l1, sizeof(empty_l1));
	clean(user_l2_a, sizeof(user_l2_a));
	clean(user_l2_b, sizeof(user_l2_b));
	/* Split first: until TTBCR.N = 1, TTBR0 translates the kernel too. */
	arm_set_ttbr1(v2p(bootpt) | ARM_TTBR_ATTR);
	arm_set_ttbcr(1);
	arm_isb();
	switch_ttbr0(user_l1_a, 1);
	arm_tlb_flush_all();

	f = mmu_probe_read(TEST_VA, &v);		/* 4: TTBR0 translates user space */
	CHECK(f == 0 && v == 0xA0A0A0A0);
	f = mmu_probe_read(HIGH_VECTORS, &v);		/* 5: TTBR1 the kernel */
	CHECK(f == 0 && v == 0xE59FF018);

	/* Access permissions: user RW. */
	f = mmu_probe_read_user(TEST_VA, &v);		/* 6 */
	CHECK(f == 0 && v == 0xA0A0A0A0);
	f = mmu_probe_write_user(TEST_VA + 4, 0x11);	/* 7 */
	CHECK(f == 0 && page_a[1] == 0x11);

	/* Read-only for both: the not-yet-modified state. */
	set_pte(pte_a, v2p(page_a) | user_page | ARM_PTE_AP_RO, TEST_VA, 1);
	f = mmu_probe_read_user(TEST_VA, &v);		/* 8 */
	CHECK(f == 0 && v == 0xA0A0A0A0);
	f = mmu_probe_write_user(TEST_VA + 4, 0x22);	/* 9 */
	CHECK(FAULTED(f, FSR_PERM_PAGE) && page_a[1] == 0x11);
	f = mmu_probe_write(TEST_VA + 4, 0x22);		/* 10: the kernel can't write either */
	CHECK(FAULTED(f, FSR_PERM_PAGE) && page_a[1] == 0x11);

	/* No access: the not-yet-referenced state. */
	set_pte(pte_a, v2p(page_a) | user_page | ARM_PTE_AP_NONE, TEST_VA, 1);
	f = mmu_probe_read_user(TEST_VA, &v);		/* 11 */
	CHECK(FAULTED(f, FSR_PERM_PAGE));
	f = mmu_probe_read(TEST_VA, &v);		/* 12 */
	CHECK(FAULTED(f, FSR_PERM_PAGE));

	/* Kernel-only RW and RO. */
	set_pte(pte_a, v2p(page_a) | user_page | ARM_PTE_AP_KRW, TEST_VA, 1);
	f = mmu_probe_write(TEST_VA + 4, 0x33);		/* 13 */
	CHECK(f == 0 && page_a[1] == 0x33);
	f = mmu_probe_read_user(TEST_VA, &v);		/* 14 */
	CHECK(FAULTED(f, FSR_PERM_PAGE));
	set_pte(pte_a, v2p(page_a) | user_page | ARM_PTE_AP_KRO, TEST_VA, 1);
	f = mmu_probe_read(TEST_VA, &v);		/* 15 */
	CHECK(f == 0 && v == 0xA0A0A0A0);
	f = mmu_probe_write(TEST_VA + 4, 0x44);		/* 16 */
	CHECK(FAULTED(f, FSR_PERM_PAGE) && page_a[1] == 0x33);

	/* Execute: a "bx lr" in page_a, with and without XN. */
	page_a[2] = 0xE12FFF1E;
	clean(&page_a[2], 4);
	icache_inval();
	set_pte(pte_a, v2p(page_a) | user_page | ARM_PTE_AP_RW, TEST_VA, 1);
	f = mmu_probe_exec(TEST_VA + 8);		/* 17 */
	CHECK(f == 0);
	set_pte(pte_a, v2p(page_a) | user_page | ARM_PTE_AP_RW | ARM_PTE_XN, TEST_VA, 1);
	/*
	 * 18: XN. A real ARM1176 faults; QEMU ignores XN before ARMv7, so
	 * either outcome passes and the result is reported separately.
	 */
	f = mmu_probe_exec(TEST_VA + 8);
	mmu_selftest_xn = FAULTED(f, FSR_PERM_PAGE);
	CHECK(f == 0 || mmu_selftest_xn);
	set_pte(pte_a, v2p(page_a) | user_page | ARM_PTE_AP_RW, TEST_VA, 1);

	/* ASIDs: the same address, two tables. */
	f = mmu_probe_read(TEST_VA, &v);		/* 19 */
	CHECK(f == 0 && v == 0xA0A0A0A0);
	switch_ttbr0(user_l1_b, 2);
	f = mmu_probe_read(TEST_VA, &v);		/* 20 */
	CHECK(f == 0 && v == 0xB0B0B0B0);
	switch_ttbr0(user_l1_a, 1);
	f = mmu_probe_read(TEST_VA, &v);		/* 21: back, no flush */
	CHECK(f == 0 && v == 0xA0A0A0A0);
	set_pte(pte_a, v2p(page_b) | user_page | ARM_PTE_AP_RW, TEST_VA, 1);
	f = mmu_probe_read(TEST_VA, &v);		/* 22: after flushing (va, asid 1) */
	CHECK(f == 0 && v == 0xB0B0B0B0);
	arm_tlb_flush_asid(1);

	/* Kernel threads: the all-fault table, ASID 0. */
	switch_ttbr0(empty_l1, 0);
	f = mmu_probe_read(TEST_VA, &v);		/* 23 */
	CHECK(FAULTED(f, FSR_TRANS_SECT));
	f = mmu_probe_read(HIGH_VECTORS, &v);		/* 24: the kernel is still there */
	CHECK(f == 0 && v == 0xE59FF018);

	/* Back to the boot state: one table for everything, low vectors. */
	arm_set_ttbr0(v2p(bootpt) | ARM_TTBR_ATTR);
	arm_isb();
	arm_set_ttbcr(0);
	arm_set_contextidr(0);
	arm_isb();
	write_sctlr(sctlr);
	bootpt[0xFFF] = 0;
	arm_sync_tt(&bootpt[0xFFF]);
	arm_tlb_flush_all();
#undef CHECK
	return n;
}
