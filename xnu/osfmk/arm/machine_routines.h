/*
 * Copyright (c) 2000-2006 Apple Computer, Inc. All rights reserved.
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
 * PiZXNU: ARM machine routines. The interface is the one 1504's shared code
 * calls, as declared by the 32-bit PowerPC port (osfmk/ppc/machine_routines.h),
 * without PowerPC's power, nap and clock-tuning calls. Implemented in
 * osfmk/arm/machine_routines.c.
 */
#ifndef	_ARM_MACHINE_ROUTINES_H_
#define	_ARM_MACHINE_ROUTINES_H_

#include <mach/mach_types.h>
#include <mach/boolean.h>
#include <kern/kern_types.h>
#include <pexpert/pexpert.h>

#include <sys/cdefs.h>
#include <sys/appleapiopts.h>

__BEGIN_DECLS

/* Get Interrupts Enabled */
extern boolean_t	ml_get_interrupts_enabled(void);

/* Set Interrupts Enabled */
extern boolean_t	ml_set_interrupts_enabled(boolean_t enable);

/* Check if running at interrupt context */
extern boolean_t	ml_at_interrupt_context(void);

#ifdef KERNEL_PRIVATE

/* Generate a fake interrupt */
extern void		ml_cause_interrupt(void);

/* Type for the IPI Hander */
typedef void (*ipi_handler_t)(void);

/* Type for the Time Base Enable function */
typedef void (*time_base_enable_t)(cpu_id_t cpu_id, boolean_t enable);

/* Put the processor to sleep */
extern void		ml_arm_sleep(void);

extern void		ml_get_timebase(unsigned long long *timstamp);

extern void		ml_static_mfree(vm_offset_t vaddr, vm_size_t size);

/* Init Interrupts */
extern void		ml_install_interrupt_handler(
				void			*nub,
				int			source,
				void			*target,
				IOInterruptHandler	handler,
				void			*refCon);

extern vm_offset_t	ml_static_ptovirt(vm_offset_t paddr);
extern vm_offset_t	ml_vtophys(vm_offset_t vaddr);

vm_size_t ml_nofault_copy(vm_offset_t virtsrc, vm_offset_t virtdst, vm_size_t size);

/* Read physical address byte, half, word and double */
extern unsigned int		ml_phys_read_byte(vm_offset_t paddr);
extern unsigned int		ml_phys_read_byte_64(addr64_t paddr);
extern unsigned int		ml_phys_read_half(vm_offset_t paddr);
extern unsigned int		ml_phys_read_half_64(addr64_t paddr);
extern unsigned int		ml_phys_read(vm_offset_t paddr);
extern unsigned int		ml_phys_read_64(addr64_t paddr);
extern unsigned int		ml_phys_read_word(vm_offset_t paddr);
extern unsigned int		ml_phys_read_word_64(addr64_t paddr);
extern unsigned long long	ml_phys_read_double(vm_offset_t paddr);
extern unsigned long long	ml_phys_read_double_64(addr64_t paddr);

/* Write physical address byte, half, word and double */
extern void	ml_phys_write_byte(vm_offset_t paddr, unsigned int data);
extern void	ml_phys_write_byte_64(addr64_t paddr, unsigned int data);
extern void	ml_phys_write_half(vm_offset_t paddr, unsigned int data);
extern void	ml_phys_write_half_64(addr64_t paddr, unsigned int data);
extern void	ml_phys_write(vm_offset_t paddr, unsigned int data);
extern void	ml_phys_write_64(addr64_t paddr, unsigned int data);
extern void	ml_phys_write_word(vm_offset_t paddr, unsigned int data);
extern void	ml_phys_write_word_64(addr64_t paddr, unsigned int data);
extern void	ml_phys_write_double(vm_offset_t paddr, unsigned long long data);
extern void	ml_phys_write_double_64(addr64_t paddr, unsigned long long data);

/* Struct for ml_processor_register */
struct ml_processor_info {
	cpu_id_t		cpu_id;
	boolean_t		boot_cpu;
	vm_offset_t		start_paddr;
	time_base_enable_t	time_base_enable;
};
typedef struct ml_processor_info ml_processor_info_t;

/* Register a processor */
extern kern_return_t	ml_processor_register(
				ml_processor_info_t	*ml_processor_info,
				processor_t		*processor,
				ipi_handler_t		*ipi_handler);

/* Zero bytes starting at a physical address */
extern void		bzero_phys(addr64_t phys_address, uint32_t length);
extern void		bzero_phys_nc(addr64_t phys_address, uint32_t length);

vm_offset_t ml_stack_remaining(void);

/* IOService latency hints; no meaning on the BCM2835 */
extern void		ml_set_maxsnoop(uint32_t maxdelay);
extern unsigned		ml_get_maxsnoop(void);
extern void		ml_set_maxbusdelay(uint32_t mdelay);
extern uint32_t		ml_get_maxbusdelay(void);
extern void		ml_set_maxintdelay(uint64_t mdelay);
extern uint64_t		ml_get_maxintdelay(void);

#endif /* KERNEL_PRIVATE */

#ifdef	XNU_KERNEL_PRIVATE
#if	defined(PEXPERT_KERNEL_PRIVATE) || defined(MACH_KERNEL_PRIVATE)

/* Map memory map IO space */
extern vm_offset_t	ml_io_map(vm_offset_t phys_addr, vm_size_t size);

void	ml_get_bouncepool_info(vm_offset_t *phys_addr, vm_size_t *size);

/* boot memory allocation */
extern vm_offset_t	ml_static_malloc(vm_size_t size);

#endif /* PEXPERT_KERNEL_PRIVATE || MACH_KERNEL_PRIVATE */

#ifdef	MACH_KERNEL_PRIVATE
extern void		ml_init_interrupt(void);
extern void		ml_init_lock_timeout(void);
boolean_t		machine_timeout_suspended(void);
#endif /* MACH_KERNEL_PRIVATE */

#endif /* XNU_KERNEL_PRIVATE */

#ifdef  KERNEL_PRIVATE
extern void		ml_thread_policy(
				thread_t	thread,
				unsigned	policy_id,
				unsigned	policy_info);

#define MACHINE_GROUP			0x00000001
#define MACHINE_NETWORK_GROUP		0x10000000
#define MACHINE_NETWORK_WORKLOOP	0x00000001
#define MACHINE_NETWORK_NETISR		0x00000002

/* Initialize the maximum number of CPUs */
extern void		ml_init_max_cpus(unsigned int max_cpus);

/* Return the maximum number of CPUs set by ml_init_max_cpus() */
extern unsigned int	ml_get_max_cpus(void);

extern void		ml_cpu_up(void);
extern void		ml_cpu_down(void);

/* Struct for ml_cpu_get_info */
struct ml_cpu_info {
	unsigned long		vector_unit;
	unsigned long		cache_line_size;
	unsigned long		l1_icache_size;
	unsigned long		l1_dcache_size;
	unsigned long		l2_settings;
	unsigned long		l2_cache_size;
	unsigned long		l3_settings;
	unsigned long		l3_cache_size;
};
typedef struct ml_cpu_info ml_cpu_info_t;

/* Get processor info */
extern void		ml_cpu_get_info(ml_cpu_info_t *ml_cpu_info);

/* Cache topology for sysctl hw.cacheconfig / hw.cachesize */
extern uint64_t		ml_cpu_cache_size(unsigned int level);
extern uint64_t		ml_cpu_cache_sharing(unsigned int level);

extern void		ml_set_processor_speed(unsigned long speed);

#endif /* KERNEL_PRIVATE */

__END_DECLS

#endif /* _ARM_MACHINE_ROUTINES_H_ */
