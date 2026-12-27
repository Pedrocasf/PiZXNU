/*
 * PiZXNU: a report on every thread, for a system that seems stuck. Ctrl-T on
 * the serial or USB console asks for it. It comes from its own timer
 * interrupt (compare 3), so it works when the scheduler or the event timer
 * does not, as long as interrupts are on. The same interrupt keeps the USB
 * console alive.
 *
 * Distributed under the Apple Public Source License 2.0, like the rest of xnu.
 */
#include <stdarg.h>
#include <mach/mach_types.h>
#include <kern/kern_types.h>
#include <kern/thread.h>
#include <kern/task.h>
#include <kern/queue.h>
#include <kern/misc_protos.h>
#include <vm/vm_page.h>
#include <arm/thread.h>
#include <arm/rtclock.h>
#include <arm/bcm2835_timer.h>
#include <pexpert/arm/bcm2835.h>
#include <pexpert/arm/usbserial.h>

#define TICK_US		10000		/* 100 times a second */

extern int	pe_arm_console_tick(void);
extern void	pe_arm_console_start_interrupts(void);
extern void	cnputc(char c);
extern int	proc_pid(void *p);
extern char	*proc_name_address(void *p);
extern queue_head_t threads;

void	arm_console_tick_start(void);
void	arm_console_tick_intr(arm_saved_state_t *state);

static void
put(char c)
{
	if (c == '\n')
		cnputc('\r');
	cnputc(c);
}

/* Not printf(): the interrupted thread may hold its lock. */
static void
say(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	_doprnt(fmt, &ap, put, 16);
	va_end(ap);
}

/*
 * With the boot argument profile=1: where the processor is, 100 times a
 * second, to the USB console only, since the serial line is too slow for it.
 * "PF process kind pc lr user-pc user-lr thread", kind being i(dle), u(ser) or
 * k(ernel). tools/profile.py adds it up. "PP" gives the pictures so far.
 */
int	arm_profile;
uint32_t	arm_profile_pictures;	/* put on the screen so far */

static void
put_usb(char c)
{
	usbser_putc(c);
}

static void
say_usb(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	_doprnt(fmt, &ap, put_usb, 16);
	va_end(ap);
}

static void
sample(arm_saved_state_t *state)
{
	thread_t self = current_thread();
	task_t task = self->task;
	arm_saved_state_t *user = self->machine.upcb;
	int user_mode = (state->cpsr & 0x1F) == 0x10;
	static int ticks;

	if (++ticks % 100 == 0)
		say_usb("PP %d\r\n", arm_profile_pictures);
	say_usb("PF %d %c %x %x %x %x %x\r\n",
	    task && task->bsd_info ? proc_pid(task->bsd_info) : 0,
	    (self->state & TH_IDLE) ? 'i' : user_mode ? 'u' : 'k',
	    state->pc | ((state->cpsr >> 5) & 1), state->lr,
	    user != NULL && !user_mode ? user->pc : 0,
	    user != NULL && !user_mode ? user->lr : 0,
	    (uint32_t)self);
}

static void
report(arm_saved_state_t *state)
{
	thread_t self = current_thread(), thread;

	say("\nST! %u ms, pc %x lr %x cpsr %x, pages free %d active %d inactive %d wired %d\n",
	    (uint32_t)(arm_systimer_now() / 1000), state->pc, state->lr,
	    state->cpsr, vm_page_free_count, vm_page_active_count,
	    vm_page_inactive_count, vm_page_wire_count);
	queue_iterate(&threads, thread, thread_t, threads) {
		task_t task = thread->task;
		arm_saved_state_t *user = thread->machine.upcb;

		say("ST %d %s %x%s state %x pri %d cpu %u ms event %x",
		    task && task->bsd_info ? proc_pid(task->bsd_info) : 0,
		    task && task->bsd_info ? proc_name_address(task->bsd_info) : "kernel",
		    (uint32_t)thread, thread == self ? "*" : "", thread->state,
		    thread->sched_pri,
		    (uint32_t)((timer_grab(&thread->user_timer) +
		    timer_grab(&thread->system_timer)) / 1000),
		    (uint32_t)thread->wait_event);
		if (user != NULL)
			say(" user pc %x lr %x r12 %d r7 %x", user->pc, user->lr,
			    user->r[12], user->r[7]);
		if (thread->continuation != NULL)
			say(" cont %x", (uint32_t)thread->continuation);
		else if (thread != self && thread->kernel_stack != 0) {
			struct arm_kernel_saved_state *k = (void *)
			    thread->machine.kstackptr;
			uint32_t fp = k->r[3], lo = thread->kernel_stack;
			int n;

			say(" kernel %x", k->lr);
			for (n = 0; n < 10 && fp >= lo && (fp & 3) == 0 &&
			    fp <= lo + KERNEL_STACK_SIZE - 8; n++) {
				uint32_t *f = (uint32_t *)fp;

				say(" %x", f[1]);
				if (f[0] <= fp)
					break;
				fp = f[0];
			}
		}
		say("\n");
	}
	say("ST. end\n");
}

void
arm_console_tick_start(void)
{
	arm_systimer_write_compare(3, (uint32_t)arm_systimer_now() + TICK_US);
	pe_arm_console_start_interrupts();
	arm_irq_enable1(BCM2835_IRQ_SYSTIMER3 | BCM2835_IRQ_USB);
	arm_irq_enable2(BCM2835_IRQ2_UART0);
}

void
arm_console_tick_intr(arm_saved_state_t *state)
{
	arm_systimer_ack(SYSTIMER_CS_M3);
	if (arm_profile)
		sample(state);
	if (pe_arm_console_tick())
		report(state);
	arm_systimer_write_compare(3, (uint32_t)arm_systimer_now() + TICK_US);
}
