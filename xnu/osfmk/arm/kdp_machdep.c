/*
 * Copyright (c) 2000-2008 Apple Computer, Inc. All rights reserved.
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
 * PiZXNU: minimal ARM KDP machine layer and Debugger().
 *
 * KDP over the serial console is not wired to the ARM vector handlers yet.
 * The entry points exist and fail cleanly; kern/panic code can call
 * Debugger(), which prints and returns so panic() reaches its halt loop.
 * The real kdp_exception() hook belongs with the exception handlers (phase 4).
 */

#include <mach/mach_types.h>
#include <mach/boolean.h>
#include <mach/processor_info.h>
#include <kern/mach_param.h>
#include <kern/processor.h>
#include <kern/machine.h>
#include <mach/mach_time.h>
#include <kdp/kdp_internal.h>
#include <kdp/kdp_callout.h>
#include <arm/proc_reg.h>

extern int kern_dump(void);

void
Debugger(const char *message)
{
	extern const char *panicstr;
	extern char debug_buf[];
	extern void arm_console_hold(boolean_t, const char *) __attribute__((noreturn));

	printf("Debugger(%s)\n", message ? message : "");
	/* A panic ends here, with the panic log readable over USB. */
	if (panicstr != NULL)
		arm_console_hold(FALSE, debug_buf);
}

void
kdp_panic(const char *msg)
{
	printf("kdp panic: %s\n", msg ? msg : "");
	for (;;)
		__asm__ volatile("mcr p15, 0, %0, c7, c0, 4" :: "r"(0) : "memory");
}

void
kdp_call(void)
{
}

int
kdp_getc(void)
{
	return 0;
}

void
kdp_register_callout(kdp_callout_fn_t fn, void *arg)
{
	(void)fn;
	(void)arg;
}

void
kdp_exception(unsigned char *pkt, int *len, unsigned short *reply_port,
    unsigned int type, unsigned int code, unsigned int subcode)
{
	(void)pkt;
	(void)len;
	(void)reply_port;
	(void)type;
	(void)code;
	(void)subcode;
}

boolean_t
kdp_exception_ack(unsigned char *pkt, int len)
{
	(void)pkt;
	(void)len;
	return FALSE;
}

void
kdp_machine_reboot(void)
{
	halt_all_cpus(TRUE);
}

void
kdp_us_spin(int usec)
{
	uint64_t end = mach_absolute_time() + ((uint64_t)(uint32_t)usec);

	while (mach_absolute_time() < end)
		;
}

kdp_error_t
kdp_machine_read_regs(unsigned int cpu, unsigned int flavor, char *data,
    int *size)
{
	(void)cpu;
	(void)flavor;
	(void)data;
	(void)size;
	return KDPERR_BADFLAVOR;
}

kdp_error_t
kdp_machine_write_regs(unsigned int cpu, unsigned int flavor, char *data,
    int *size)
{
	(void)cpu;
	(void)flavor;
	(void)data;
	(void)size;
	return KDPERR_BADFLAVOR;
}

void
kdp_machine_hostinfo(kdp_hostinfo_t *hostinfo)
{
	hostinfo->cpus_mask = 1;
	hostinfo->cpu_type = CPU_TYPE_ARM;
	hostinfo->cpu_subtype = CPU_SUBTYPE_ARM_V6;
}

void
kdp_sync_cache(void)
{
	arm_dcache_clean_all();
	arm_icache_inval_all();
}

void
kdp_machine_get_breakinsn(uint8_t *bytes, uint32_t *size)
{
	/* No debug break instruction mode yet. */
	*size = 0;
	(void)bytes;
}

void
kdp_ml_enter_debugger(void)
{
}

mach_vm_size_t
kdp_machine_vm_read(mach_vm_address_t src, caddr_t dst, mach_vm_size_t len)
{
	(void)src;
	(void)dst;
	(void)len;
	return 0;
}

mach_vm_size_t
kdp_machine_vm_write(caddr_t src, mach_vm_address_t dst, mach_vm_size_t len)
{
	(void)src;
	(void)dst;
	(void)len;
	return 0;
}

mach_vm_size_t
kdp_machine_phys_read(kdp_readphysmem64_req_t *rq, caddr_t data,
    uint16_t lcpu)
{
	(void)rq;
	(void)data;
	(void)lcpu;
	return 0;
}

mach_vm_size_t
kdp_machine_phys_write(kdp_writephysmem64_req_t *rq, caddr_t data,
    uint16_t lcpu)
{
	(void)rq;
	(void)data;
	(void)lcpu;
	return 0;
}

int
kdp_machine_ioport_read(kdp_readioport_req_t *rq, caddr_t data, uint16_t lcpu)
{
	(void)rq;
	(void)data;
	(void)lcpu;
	return -1;
}

int
kdp_machine_ioport_write(kdp_writeioport_req_t *rq, caddr_t data, uint16_t lcpu)
{
	(void)rq;
	(void)data;
	(void)lcpu;
	return -1;
}

int
kdp_machine_msr64_read(kdp_readmsr64_req_t *rq, caddr_t data, uint16_t lcpu)
{
	(void)rq;
	(void)data;
	(void)lcpu;
	return -1;
}

int
kdp_machine_msr64_write(kdp_writemsr64_req_t *rq, caddr_t data, uint16_t lcpu)
{
	(void)rq;
	(void)data;
	(void)lcpu;
	return -1;
}

int
kern_dump(void)
{
	return 0;
}
