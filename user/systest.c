/*
 * PiZXNU: system call self-test. It is a static armv6 program with no
 * libraries, installed as /sbin/launchd on a test ramdisk (make
 * test-syscalls), so it is process 1. It uses the calling convention of
 * iOS's libsyscall, reports on /dev/console and halts the machine.
 */

#include "v3d_jobs.h"
#include "v3d_user.h"

typedef unsigned char u8;
typedef unsigned int u32;
typedef unsigned long long u64;

struct result { u32 r0, r1, carry; };

/*
 * void trap(u32 number, const u32 args[10], struct result *res)
 * As libsyscall does: r0-r3 from registers, r4-r6 and r8 saved on the stack,
 * then r4-r6 (and r8, for Mach traps) loaded from the stack arguments. The
 * three words below the saved registers are the caller's copies of r4-r6, so
 * that word 7 is at sp + 28.
 */
void trap(u32 number, const u32 *args, struct result *res);
void trap_thumb(u32 number, const u32 *args, struct result *res);
/*
 * Returns r0 and r1. The child runs on our stack, so nothing here may be on
 * it: the parent comes back through lr, which the kernel restores.
 */
u64 raw_vfork(void) __attribute__((returns_twice));
__asm__(
	"	.text\n"
	"	.syntax unified\n"
	"	.code 32\n"
	"	.align 2\n"
	"	.globl _trap\n"
	"_trap:\n"
	"	push	{r2, r4-r8, r10, r11, lr}\n"
	"	mov	r12, r0\n"
	"	mov	lr, r1\n"
	"	add	r1, lr, #16\n"
	"	ldm	r1, {r4-r8, r10}\n"		/* args 4-9 */
	"	push	{r4-r8, r10}\n"
	"	sub	sp, sp, #16\n"			/* libsyscall's saved r4-r6, r8 */
	"	mov	r8, r7\n"			/* arg 7 */
	"	mov	r11, sp\n"
	"	ldm	lr, {r0-r3}\n"
	"	svc	#0x80\n"
	"	mrs	r3, cpsr\n"
	"	cmp	r11, sp\n"
	"	movne	r0, #0xde00\n"
	"	add	sp, r11, #40\n"
	"	pop	{r2}\n"
	"	str	r0, [r2]\n"
	"	str	r1, [r2, #4]\n"
	"	str	r3, [r2, #8]\n"
	"	pop	{r4-r8, r10, r11, pc}\n"
	"	.globl _trap_thumb\n"
	"_trap_thumb:\n"
	"	push	{r2, r4-r8, r10, r11, lr}\n"
	"	mov	r12, r0\n"
	"	ldm	r1, {r0-r3}\n"
	"	adr	r4, 1f + 1\n"
	"	bx	r4\n"
	"	.code 16\n"
	"1:	svc	#0x80\n"
	"	nop\n"			/* bx pc has to be 4-byte aligned */
	"	bx	pc\n"
	"	nop\n"
	"	.code 32\n"
	"	pop	{r2}\n"
	"	str	r0, [r2]\n"
	"	str	r1, [r2, #4]\n"
	"	pop	{r4-r8, r10, r11, pc}\n"
	"	.align	2\n"
	/* What libSystem's _sigtramp does: r0 handler, r1 style, r2-r3, [sp]. */
	"	.globl _sigtramp\n"
	"_sigtramp:\n"
	"	mov	r4, r1\n"
	"	ldr	r5, [sp]\n"
	"	mov	r12, r0\n"
	"	mov	r0, r2\n"
	"	mov	r1, r3\n"
	"	mov	r2, r5\n"
	"	blx	r12\n"
	"	mov	r0, r5\n"
	"	mov	r1, r4\n"
	"	mov	r12, #184\n"
	"	svc	#0x80\n"
	"	udf	#0\n"
	/*
	 * u32 regs_probe(u32 pid, u32 sig): kill(pid, sig) with known values
	 * in r4-r11 and d0-d15; returns 0 if all of them survive.
	 */
	"	.globl _regs_probe\n"
	"_regs_probe:\n"
	"	push	{r4-r11, lr}\n"
	"	mov	r4, #0x44\n"
	"	mov	r5, #0x55\n"
	"	mov	r6, #0x66\n"
	"	mov	r8, #0x88\n"
	"	mov	r9, #0x99\n"
	"	mov	r10, #0xaa\n"
	"	mov	r11, #0xbb\n"
	"	vmov	d0, r4, r5\n"
	"	vmov	d8, r6, r8\n"
	"	vmov	d15, r10, r11\n"
	"	mov	r2, #1\n"
	"	mov	r12, #37\n"
	"	svc	#0x80\n"
	"	eor	r0, r4, #0x44\n"
	"	eor	r1, r5, #0x55\n"
	"	orr	r0, r0, r1\n"
	"	eor	r1, r6, #0x66\n"
	"	orr	r0, r0, r1\n"
	"	eor	r1, r8, #0x88\n"
	"	orr	r0, r0, r1\n"
	"	eor	r1, r9, #0x99\n"
	"	orr	r0, r0, r1\n"
	"	eor	r1, r10, #0xaa\n"
	"	orr	r0, r0, r1\n"
	"	eor	r1, r11, #0xbb\n"
	"	orr	r0, r0, r1\n"
	"	vmov	r1, r2, d0\n"
	"	eor	r1, r1, r4\n"
	"	eor	r2, r2, r5\n"
	"	orr	r0, r0, r1\n"
	"	orr	r0, r0, r2\n"
	"	vmov	r1, r2, d8\n"
	"	eor	r1, r1, r6\n"
	"	eor	r2, r2, r8\n"
	"	orr	r0, r0, r1\n"
	"	orr	r0, r0, r2\n"
	"	vmov	r1, r2, d15\n"
	"	eor	r1, r1, r10\n"
	"	eor	r2, r2, r11\n"
	"	orr	r0, r0, r1\n"
	"	orr	r0, r0, r2\n"
	"	pop	{r4-r11, pc}\n"
	/* Load or store all of d0-d15. */
	"	.globl _vfp_load\n"
	"_vfp_load:\n"
	"	vldmia	r0, {d0-d15}\n"
	"	bx	lr\n"
	"	.globl _vfp_store\n"
	"_vfp_store:\n"
	"	vstmia	r0, {d0-d15}\n"
	"	bx	lr\n"
	"	.globl _raw_vfork\n"
	"_raw_vfork:\n"
	"	mov	r12, #66\n"
	"	svc	#0x80\n"
	"	movcs	r0, #0\n"		/* no child: pid 0, parent */
	"	movcs	r1, #0\n"
	"	bx	lr\n"
	"	.globl _start\n"
	"_start:\n"
	"	mov	r0, sp\n"
	"	bic	sp, sp, #7\n"
	"	bl	_main\n"
	"	udf	#0\n"
);

#define SYS_exit	1
#define SYS_fork	2
#define SYS_read	3
#define SYS_write	4
#define SYS_open	5
#define SYS_close	6
#define SYS_wait4	7
#define SYS_getpid	20
#define SYS_kill	37
#define SYS_getppid	39
#define SYS_pipe	42
#define SYS_reboot	55
#define SYS_execve	59
#define SYS_munmap	73
#define SYS_gettimeofday 116
#define SYS_pread	153
#define SYS_mmap	197
#define SYS_lseek	199
#define SYS_psynch_cvwait 305
#define SYS_semwait_signal 334

#define SYS_stack_snapshot 365
#define SYS_pid_hibernate 434
#define SYS_pid_shutdown_sockets 435

#define ENOENT		2
#define ESRCH		3
#define EBADF		9
#define EFAULT		14
#define ENOTSUP		45
#define ETIMEDOUT	60
#define SIGILL		4
#define SIGTRAP		5
#define SIGKILL		9
#define SIGBUS		10
#define SIGSEGV		11
#define SIGSYS		12

#define SELF		"/sbin/launchd"

static struct result	last;
static int		console = -1, checks, failures;

/* Up to ten argument words; the result is errno (carry set) or 0. */
static int
call(u32 number, u32 a, u32 b, u32 c, u32 d, u32 e, u32 f, u32 g, u32 h,
    u32 i, u32 j)
{
	u32 args[10] = { a, b, c, d, e, f, g, h, i, j };

	trap(number, args, &last);
	last.carry = (last.carry >> 29) & 1;
	return last.carry ? (int)last.r0 : 0;
}
#define call0(n)		call(n, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0)
#define call1(n, a)		call(n, (u32)(a), 0, 0, 0, 0, 0, 0, 0, 0, 0)
#define call2(n, a, b)		call(n, (u32)(a), (u32)(b), 0, 0, 0, 0, 0, 0, 0, 0)
#define call3(n, a, b, c)	call(n, (u32)(a), (u32)(b), (u32)(c), 0, 0, 0, 0, 0, 0, 0)

static void
put(const char *s)
{
	u32 n = 0;

	while (s[n])
		n++;
	call3(SYS_write, console, s, n);
}

static void
putnum(u32 v)
{
	char b[11];
	int i = 10;

	b[10] = 0;
	do {
		b[--i] = (char)('0' + v % 10);
		v /= 10;
	} while (v);
	put(b + i);
}

static void
check(int ok, const char *what)
{
	struct result r = last;

	checks++;
	if (ok)
		return;
	failures++;
	put("syscall self-test: FAILED check ");
	putnum((u32)checks);
	put(": ");
	put(what);
	put(" (r0 ");
	putnum(r.r0);
	put(" r1 ");
	putnum(r.r1);
	put(r.carry ? " error)\n" : ")\n");
}

static u64
now(void)
{
	call0((u32)-3);
	return ((u64)last.r1 << 32) | last.r0;
}

/* Returns the wait status of a child that runs fn. */
static u32
run_child(void (*fn)(void))
{
	u32 status = 0xffffffff, pid;

	if (call0(SYS_fork))
		return 0xfffffffe;
	if (last.r1) {
		fn();
		call1(SYS_exit, 99);
	}
	pid = last.r0;
	if (call(SYS_wait4, pid, (u32)&status, 0, 0, 0, 0, 0, 0, 0, 0) || last.r0 != pid)
		return 0xfffffffd;
	return status;
}

static volatile u32 shared_word = 5;

static void child_exit(void)
{
	/* A private copy of memory: the parent must still see 5. */
	shared_word = 6;
	call0(SYS_getppid);
	call1(SYS_exit, last.r0 == 1 && shared_word == 6 ? 7 : 8);
}
static void child_null(void)	{ *(volatile u32 *)16 = 1; }
static void child_unmapped(void) { *(volatile u32 *)0x10000000 = 1; }
static void child_text(void)	{ *(volatile u32 *)(u32)&trap = 0; }
static void child_udf(void)	{ __asm__ volatile("udf #0"); }
static void child_bkpt(void)	{ __asm__ volatile("bkpt #0"); }
static void child_badsys(void)	{ call0(1000); }
static void child_badtrap(void)	{ call0((u32)-1); }
static void child_kernel(void)	{ (void)*(volatile u32 *)0xC0001000; }
static void child_loop(void)	{ call3(SYS_kill, (call0(SYS_getpid), last.r0), SIGKILL, 1); for (;;) ; }

static void
test_unaligned(void)
{
	static u32 words[3] = { 0x03020100, 0x07060504, 0x0b0a0908 };
	u32 p = (u32)words, w, h;

	__asm__ volatile("ldr %0, [%1]" : "=r"(w) : "r"(p + 2) : "memory");
	__asm__ volatile("ldrh %0, [%1]" : "=r"(h) : "r"(p + 5) : "memory");
	check(w == 0x05040302 && h == 0x0605, "unaligned loads");
}

static void
test_bsd(void)
{
	static char buf[64];
	u32 fd, word = 0, r, w, status, page;
	u64 t0;
	const u32 *map;
	int e;

	check(call0(SYS_getpid) == 0 && last.r0 == 1, "getpid is 1");
	{
		u32 args[4] = { 0 };

		trap_thumb(SYS_getpid, args, &last);
		check(last.r0 == 1, "svc from Thumb code");
	}
	check(call1(0, SYS_getpid) == 0 && last.r0 == 1, "indirect getpid");
	check(call2(SYS_open, "/nonexistent", 0) == ENOENT, "open: ENOENT and carry");
	check(call1(SYS_close, -1) == EBADF, "close(-1): EBADF");
	check(call3(SYS_write, console, 0x10, 4) == EFAULT, "write from a bad address");
	check(call3(SYS_write, console, 0xC0001000, 4) == EFAULT, "write from kernel memory");

	check(call2(SYS_open, SELF, 0) == 0, "open this program");
	fd = last.r0;
	check(call3(SYS_read, fd, &word, 4) == 0 && last.r0 == 4 &&
	    word == 0xfeedface, "read its Mach-O magic");
	check(call3(SYS_read, fd, 0xC0001000, 4) == EFAULT, "read into kernel memory");
	/* 64-bit arguments and results. */
	check(call(SYS_lseek, fd, 4, 1, 0, 0, 0, 0, 0, 0, 0) == 0 &&
	    last.r0 == 4 && last.r1 == 1, "lseek to 4 GB + 4");
	check(call(0, SYS_lseek, fd, 8, 2, 0, 0, 0, 0, 0, 0) == 0 &&
	    last.r0 == 8 && last.r1 == 2, "indirect lseek");
	word = 0;
	check(call(SYS_pread, fd, (u32)&word, 4, 0, 0, 0, 0, 0, 0, 0) == 0 &&
	    last.r0 == 4 && word == 0xfeedface, "pread at 0");
	check(call(SYS_pread, fd, (u32)&word, 4, 0, 1, 0, 0, 0, 0, 0) == 0 &&
	    last.r0 == 0, "pread at 4 GB is end of file");
	call(SYS_pread, fd, (u32)&page, 4, 4096, 0, 0, 0, 0, 0, 0);
	e = call(SYS_mmap, 0, 4096, 1, 2, fd, 4096, 0, 0, 0, 0);
	map = (const u32 *)last.r0;
	check(e == 0 && *map == page, "mmap this program at 4096");
	check(call2(SYS_munmap, map, 4096) == 0, "munmap");
	call1(SYS_close, fd);
	e = call(SYS_mmap, 0, 0x200000, 3, 0x1002, (u32)-1, 0, 0, 0, 0, 0);
	map = (const u32 *)last.r0;
	if (e == 0) {
		u32 i;

		for (i = 0; i < 0x200000 / 4; i += 1024)
			((u32 *)map)[i] = i;
		for (i = 0; i < 0x200000 / 4 && map[i] == i; i += 1024)
			;
		e = i != 0x200000 / 4;
	}
	check(e == 0, "2 MB of anonymous memory");

	/* fork, wait and exit statuses. */
	status = run_child(child_exit);
	check(status == 7 << 8 && shared_word == 5, "fork, exit and wait4");
	/* Page 0 is mapped with no access (__PAGEZERO). */
	check((run_child(child_null) & 0x7f) == SIGBUS, "null pointer: SIGBUS");
	check((run_child(child_unmapped) & 0x7f) == SIGSEGV, "unmapped address: SIGSEGV");
	check((run_child(child_text) & 0x7f) == SIGBUS, "write to code: SIGBUS");
	r = run_child(child_kernel) & 0x7f;
	check(r == SIGSEGV || r == SIGBUS, "read of kernel memory is stopped");
	check((run_child(child_udf) & 0x7f) == SIGILL, "undefined instruction: SIGILL");
	check((run_child(child_bkpt) & 0x7f) == SIGTRAP, "bkpt: SIGTRAP");
	check((run_child(child_badsys) & 0x7f) == SIGSYS, "unknown system call: SIGSYS");
	check((run_child(child_badtrap) & 0x7f) == SIGSYS, "unknown Mach trap: SIGSYS");
	check((run_child(child_loop) & 0x7f) == SIGKILL, "kill");

	/* A blocking read, woken by the child's write. */
	check(call0(SYS_pipe) == 0, "pipe");
	r = last.r0;
	w = last.r1;
	call0(SYS_fork);
	if (last.r1) {
		u64 t = now() + 50000;

		call2((u32)-90, (u32)t, (u32)(t >> 32));
		call3(SYS_write, w, "ping", 4);
		call1(SYS_exit, 0);
	}
	t0 = now();
	e = call3(SYS_read, r, buf, sizeof(buf));
	check(e == 0 && last.r0 == 4 && buf[0] == 'p' && buf[3] == 'g' &&
	    now() - t0 > 20000, "blocking read from a child");
	call(SYS_wait4, (u32)-1, 0, 0, 0, 0, 0, 0, 0, 0, 0);

	/* exec, after fork and after vfork, with arguments. */
	{
		static const char *argv[] = { "launchd", "exec-child", 0 };
		static const char *envp[] = { "A=1", 0 };

		call0(SYS_fork);
		if (last.r1) {
			call3(SYS_execve, SELF, argv, envp);
			call1(SYS_exit, 1);
		}
		status = 0;
		call(SYS_wait4, last.r0, (u32)&status, 0, 0, 0, 0, 0, 0, 0, 0);
		check(status == 42 << 8, "execve with arguments");
	}
}

static void
test_vfork(void)
{
	static const char *argv[] = { "launchd", "exec-child", 0 };
	static const char *envp[] = { "A=1", 0 };
	static u32 status;
	static u64 res;

	res = raw_vfork();
	if (res >> 32) {
		call3(SYS_execve, SELF, argv, envp);
		call1(SYS_exit, 1);
	}
	call(SYS_wait4, (u32)res, (u32)&status, 0, 0, 0, 0, 0, 0, 0, 0);
	check((u32)res != 0 && status == 42 << 8 && last.r0 == (u32)res,
	    "vfork and execve");
	/* A child that only exits. */
	res = raw_vfork();
	if (res >> 32)
		call1(SYS_exit, 3);
	call(SYS_wait4, (u32)res, (u32)&status, 0, 0, 0, 0, 0, 0, 0, 0);
	check((u32)res != 0 && status == 3 << 8, "vfork and exit");
}

/* ---- floating point ---- */

void	vfp_load(const u32 *);
void	vfp_store(u32 *);
u32	regs_probe(u32 pid, u32 sig);

/* Keeps its own values in every VFP register for ms; returns 1 if they last. */
static u32
vfp_hold(u32 seed, u32 ms)
{
	u32 in[32], out[32], i, ok = 1, rounds = 0;
	u64 end = now() + ms * 1000;

	do {
		for (i = 0; i < 32; i++)
			in[i] = seed + rounds * 64 + i;
		vfp_load(in);
		/* Long enough for the timer to switch processes sometimes. */
		for (i = 0; i < 20000; i++)
			__asm__ volatile("");
		vfp_store(out);
		for (i = 0; i < 32; i++)
			ok &= in[i] == out[i];
		rounds++;
	} while (ok && now() < end);
	return ok;
}

static void child_vfp(void)
{
	u32 regs[32], i, ok = 1;

	vfp_store(regs);			/* the parent's, through fork */
	for (i = 0; i < 32; i++)
		ok &= regs[i] == 0x1000 + i;
	call1(SYS_exit, ok && vfp_hold(0x40000000, 300) ? 5 : 6);
}

static void
test_vfp(void)
{
	u32 regs[32], i, status = 0, fpscr, lo, hi, pid;

	__asm__ volatile("vmrs %0, fpscr" : "=r"(fpscr));
	check(fpscr == 0x03000000, "FPSCR starts in RunFast mode");
	/* 1.5 * 2.25 + 1.5 = 4.875 */
	__asm__ volatile("vmov d0, %2, %3\n vmov d1, %2, %4\n vmul.f64 d2, d0, d1\n"
	    "vadd.f64 d2, d2, d0\n vmov %0, %1, d2" : "=&r"(lo), "=&r"(hi) :
	    "r"(0), "r"(0x3ff80000), "r"(0x40020000) : "d0", "d1", "d2");
	check(lo == 0 && hi == 0x40138000, "double arithmetic");

	for (i = 0; i < 32; i++)
		regs[i] = 0x1000 + i;
	vfp_load(regs);
	call0(SYS_fork);
	if (last.r1)
		child_vfp();
	pid = last.r0;
	i = vfp_hold(0x20000000, 300);
	call(SYS_wait4, pid, (u32)&status, 0, 0, 0, 0, 0, 0, 0, 0);
	check(i && status == 5 << 8, "two processes keep their VFP registers");
}

/* ---- signal handlers ---- */

#define SYS_sigaction	46
#define SYS_sigprocmask	48
#define SYS_sigaltstack	53
#define SYS_setitimer	83
#define SIGALRM		14
#define SIGCHLD		20
#define SIGUSR1		30
#define SIGUSR2		31
#define SA_ONSTACK	1
#define SA_RESTART	2
#define SA_SIGINFO	0x40
#define EINTR		4

void	sigtramp(void);
static volatile u32 sig_count, sig_number, sig_addr, sig_code, sig_sp, sig_pid;

static void
handler(u32 sig, const u32 *info, u32 *uctx)
{
	u32 junk[32], i;
	u32 *mctx = (u32 *)uctx[7];

	sig_count++;
	sig_number = sig;
	sig_code = info[2];
	sig_pid = info[3];
	sig_addr = info[6];
	sig_sp = (u32)&i;
	for (i = 0; i < 32; i++)
		junk[i] = 0xdeadbeef;
	vfp_load(junk);
	/* Skip the instruction that faulted: pc is after es and r0-lr. */
	if (sig == SIGSEGV || sig == SIGILL)
		mctx[3 + 15] += 4;
}

static int
catch_signal(u32 sig, u32 flags)
{
	u32 act[4] = { (u32)handler, (u32)sigtramp, 0, flags };

	sig_count = 0;
	return call3(SYS_sigaction, sig, act, 0);
}

/* Not in process 1: the kernel leaves the child's pid out for init. */
static void child_sigchld(void)
{
	u32 pid;

	catch_signal(SIGCHLD, SA_SIGINFO | SA_RESTART);
	call0(SYS_fork);
	if (last.r1)
		call1(SYS_exit, 9);
	pid = last.r0;
	call(SYS_wait4, pid, 0, 0, 0, 0, 0, 0, 0, 0, 0);
	call0(SYS_getpid);
	call1(SYS_exit, sig_count == 1 && sig_number == SIGCHLD && sig_pid == pid ? 5 : 6);
}

static void
test_signals(void)
{
	static u32 altstack[4096];
	u32 ss[3] = { (u32)altstack, sizeof(altstack), 0 };
	u32 timer[4] = { 0, 0, 0, 30000 }, r, w, c = 0, set, pid, sum;
	int e;

	catch_signal(SIGUSR1, SA_SIGINFO);
	r = regs_probe(1, SIGUSR1);
	check(sig_count == 1 && sig_number == SIGUSR1, "a handler runs");
	check(r == 0, "registers survive a handler, VFP included");

	catch_signal(SIGSEGV, SA_SIGINFO);
	*(volatile u32 *)0x10000000 = 1;
	check(sig_count == 1 && sig_addr == 0x10000000 && sig_code == 1,
	    "SIGSEGV handler: address, code, changed pc");
	catch_signal(SIGILL, SA_SIGINFO);
	__asm__ volatile("udf #0");
	check(sig_count == 1, "SIGILL handler");

	call2(SYS_sigaltstack, ss, 0);
	catch_signal(SIGUSR2, SA_SIGINFO | SA_ONSTACK);
	call3(SYS_kill, 1, SIGUSR2, 1);
	check(sig_count == 1 && sig_sp > (u32)altstack &&
	    sig_sp < (u32)altstack + sizeof(altstack), "alternate signal stack");
	call3(SYS_kill, 1, SIGUSR2, 1);
	check(sig_count == 2 && sig_sp > (u32)altstack &&
	    sig_sp < (u32)altstack + sizeof(altstack), "alternate stack again");

	set = 1u << (SIGUSR1 - 1);
	catch_signal(SIGUSR1, 0);
	call3(SYS_sigprocmask, 1, &set, 0);	/* SIG_BLOCK */
	call3(SYS_kill, 1, SIGUSR1, 1);
	sum = sig_count;
	call3(SYS_sigprocmask, 2, &set, 0);	/* SIG_UNBLOCK */
	check(sum == 0 && sig_count == 1, "a blocked signal waits");

	/* A timer interrupts code that makes no system calls. */
	catch_signal(SIGALRM, SA_SIGINFO);
	call3(SYS_setitimer, 0, timer, 0);
	{
		u32 regs[32], out[32], i, ok = 1;

		for (i = 0; i < 32; i++)
			regs[i] = 0x7000 + i;
		vfp_load(regs);
		for (i = 0; i < 400000000 && sig_count == 0; i++)
			;
		vfp_store(out);
		for (i = 0; i < 32; i++)
			ok &= out[i] == regs[i];
		check(sig_count == 1, "a timer signal interrupts a loop");
		check(ok, "VFP registers survive a timer signal");
	}

	call0(SYS_pipe);
	r = last.r0;
	w = last.r1;
	catch_signal(SIGALRM, 0);
	call3(SYS_setitimer, 0, timer, 0);
	e = call3(SYS_read, r, &c, 1);
	check(e == EINTR && sig_count == 1, "read is interrupted: EINTR");
	catch_signal(SIGALRM, SA_RESTART);
	call0(SYS_fork);
	if (last.r1) {
		u64 t = now() + 100000;

		call2((u32)-90, (u32)t, (u32)(t >> 32));
		call3(SYS_write, w, "x", 1);
		call1(SYS_exit, 9);
	}
	pid = last.r0;
	call3(SYS_setitimer, 0, timer, 0);
	e = call3(SYS_read, r, &c, 1);
	check(e == 0 && last.r0 == 1 && c == 'x' && sig_count >= 1,
	    "SA_RESTART restarts read");
	call(SYS_wait4, pid, 0, 0, 0, 0, 0, 0, 0, 0, 0);
	check(run_child(child_sigchld) == 5 << 8, "SIGCHLD says which child");
}

/* ---- commpage ---- */

#define COMMPAGE	0x40000000
#define SYS_gettimeofday 116

static void child_commpage_write(void) { *(volatile u32 *)COMMPAGE = 1; }

static void child_commpage_read(void)
{
	call1(SYS_exit, *(volatile u32 *)(COMMPAGE + 0x20) == 0x00018490 ? 5 : 6);
}

/* The steps of libSystem's __commpage_gettimeofday(); 0 if it can't say. */
static int
commpage_time(u32 *sec, u32 *usec)
{
	volatile u32 *t = (volatile u32 *)(COMMPAGE + 0x40);
	u32 lo, hi, s, us, limit, magic, add, shift, q;
	u64 delta;

	do {
		lo = t[0];
		hi = t[1];
		s = t[2];
		us = t[3];
		limit = t[4];
		magic = t[6];
		add = t[8];
		shift = t[9];
	} while (t[0] != lo || t[1] != hi);
	if ((lo | hi) == 0)
		return 0;
	delta = now() - ((u64)hi << 32 | lo);
	if (delta >= limit)
		return 0;
	q = (u32)((delta * magic) >> 32);
	q = add ? ((((u32)delta - q) >> 1) + q) >> (shift - 1) : q >> shift;
	*sec = s;
	*usec = us + q;
	return 1;
}

static void
test_commpage(void)
{
	u32 s0, u0, s1 = 0, u1 = 0, s2, u2, i, good = 0, bad = 0, tv[2];
	u64 a, b, c;

	check(*(volatile u32 *)(COMMPAGE + 0x20) == 0x00018490,
	    "commpage: CPU capabilities");
	check(*(volatile unsigned short *)(COMMPAGE + 0x26) == 32,
	    "commpage: cache line size");
	check(run_child(child_commpage_read) == 5 << 8, "commpage after fork");
	check((run_child(child_commpage_write) & 0x7f) == SIGBUS,
	    "commpage is read-only");

	/* Its clock lies between two system calls; 1.2 s crosses a second. */
	for (i = 0; i < 1200; i++) {
		u64 end = now() + 1000;

		call2(SYS_gettimeofday, tv, 0);
		s0 = last.r0;
		u0 = last.r1;
		if (commpage_time(&s1, &u1)) {
			call2(SYS_gettimeofday, tv, 0);
			s2 = last.r0;
			u2 = last.r1;
			a = (u64)s0 * 1000000 + u0;
			b = (u64)s1 * 1000000 + u1;
			c = (u64)s2 * 1000000 + u2;
			if (a <= b && b <= c && u1 < 1000000)
				good++;
			else
				bad++;
		}
		while (now() < end)
			;
	}
	check(good > 1100 && bad == 0, "commpage: time of day");
}

static void
test_mach(void)
{
	static struct {
		u32 bits, size, remote, local, reserved, id, body[4], trailer[16];
	} msg, in;
	u32 port, info[2] = { 0 }, tp;
	static u32 cv[4];
	u64 t0, t1;
	int e;

	call0((u32)-28);
	check(last.r0 != 0, "task_self_trap");
	call0((u32)-26);
	port = last.r0;
	check(port != 0, "mach_reply_port");
	call1((u32)-89, info);
	check(last.r0 == 0 && info[0] != 0 && info[1] != 0, "mach_timebase_info");

	/* Seven argument words: send to ourselves and receive. */
	msg.bits = 21;				/* MACH_MSG_TYPE_MAKE_SEND_ONCE */
	msg.size = 40;
	msg.remote = port;
	msg.id = 1234;
	msg.body[3] = 0xcafe;
	call((u32)-31, (u32)&msg, 1 | 2, 40, sizeof(msg), port, 0, 0, 0, 0, 0);
	check(last.r0 == 0 && msg.id == 1234 && msg.body[3] == 0xcafe &&
	    msg.local == port, "mach_msg to ourselves");
	/* The eighth word, in r8: receive into another buffer. */
	msg.bits = 21;
	msg.size = 40;
	msg.remote = port;
	msg.local = 0;
	msg.id = 4321;
	call((u32)-32, (u32)&msg, 1 | 2, 40, sizeof(in), port, 0, 0, (u32)&in, 0, 0);
	check(last.r0 == 0 && in.id == 4321 && msg.id == 4321 && msg.local == 0,
	    "mach_msg_overwrite, eight arguments");
	/* MACH_RCV_TIMEOUT with a 30 ms limit. */
	t0 = now();
	call((u32)-31, (u32)&msg, 2 | 0x100, 0, sizeof(msg), port, 30, 0, 0, 0, 0);
	t1 = now() - t0;
	check(last.r0 != 0 && t1 >= 0 && t1 < 1000000, "mach_msg receive timeout");

	t0 = now();
	t1 = t0 + 100000;			/* the clock counts microseconds */
	call2((u32)-90, (u32)t1, (u32)(t1 >> 32));
	t1 = now() - t0;
	check(t1 >= 100000 && t1 < 300000, "mach_wait_until, 100 ms");

	/* Seven words, one argument in the middle 64 bits wide: 50 ms. */
	t0 = now();
	e = call(SYS_semwait_signal, 0, 0, 1, 1, 0, 0, 50000000, 0, 0, 0);
	t1 = now() - t0;
	check(e != 0 && t1 < 1000000, "__semwait_signal without a semaphore fails");

	/* Ten words, so three come from the stack: a 1 s wait. */
	t0 = now();
	e = call(SYS_psynch_cvwait, (u32)cv, 0x100, 0, 0, 0, 0, 1, 0, 0, 0);
	t1 = now() - t0;
	check((e & 0xff) == ETIMEDOUT && t1 >= 900000 && t1 < 2000000,
	    "psynch_cvwait, ten argument words");

	/* The thread pointer survives a system call that switches threads. */
	call(0x80000000, 0x12345678, 0, 0, 2, 0, 0, 0, 0, 0, 0);
	(void)run_child(child_exit);
	__asm__ volatile("mrc p15, 0, %0, c13, c0, 3" : "=r"(tp));
	check(tp == 0x12345678, "thread pointer");
	call(0x80000000, 0, 0, 0, 3, 0, 0, 0, 0, 0, 0);
	check(last.r0 == 0x12345678, "thread pointer from the kernel");

	/* Code written at run time, after sys_icache_invalidate. */
	{
		volatile u32 *code;
		u32 i, bad = 0;

		e = call(SYS_mmap, 0, 4096, 7, 0x1002, (u32)-1, 0, 0, 0, 0, 0);
		code = (volatile u32 *)last.r0;
		for (i = 0; e == 0 && i < 100; i++) {
			code[0] = 0xe3a00000 | i;	/* mov r0, #i */
			code[1] = 0xe12fff1e;		/* bx lr */
			call(0x80000000, (u32)code, 8, 0, 0, 0, 0, 0, 0, 0, 0);
			bad += ((u32 (*)(void))(u32)code)() != i;
		}
		check(e == 0 && bad == 0, "generated code");
	}
}

/*
 * The display and the picture memory, through the calls iOS makes. Mach
 * messages are put together by hand: these are what libSystem and IOKit send.
 */
#define MSG_COMPLEX	0x80000000u
#define MSG_BITS	(19 | 21 << 8)		/* copy send, make send-once */
#define PORT_COPY_SEND	(19u << 16)		/* disposition of a port */

static u32	reply_port;
static u32	find_tries = 50;	/* tenths of a second */
static u32	big_msg[1200], big_reply[1200];	/* over 4096 bytes each */

/* Sends big_msg (words long) to port; the answer comes in big_reply. */
static int
rpc(u32 port, u32 id, u32 words, int complex)
{
	big_msg[0] = MSG_BITS | (complex ? MSG_COMPLEX : 0);
	big_msg[1] = words * 4;
	big_msg[2] = port;
	big_msg[3] = reply_port;
	big_msg[4] = 0;
	big_msg[5] = id;
	call((u32)-32, (u32)big_msg, 1 | 2, words * 4, sizeof(big_reply),
	    reply_port, 0, 0, (u32)big_reply, 0, 0);
	return last.r0 == 0 && big_reply[5] == id + 100;
}

/* The port in an answer, or 0 if it carries an error instead. */
static u32
rpc_port(void)
{
	return (big_reply[0] & MSG_COMPLEX) ? big_reply[7] : 0;
}

/* Data's type, as MIG wants it: little-endian, ASCII, IEEE. */
static void
put_ndr(u32 at)
{
	big_msg[at] = 0;
	big_msg[at + 1] = 1;
}

static u32
put_string(u32 *to, const char *s)
{
	char *c = (char *)to;
	u32 n = 0;

	do
		c[n] = s[n];
	while (s[n++]);
	return n;
}

/* The first service the matching dictionary fits. */
static u32
find_service(u32 master, const char *matching)
{
	u32 service = 0, tries, n;

	/* Drivers may still be starting. */
	for (tries = 0; tries < find_tries && service == 0; tries++) {
		put_ndr(6);
		big_msg[8] = 0;
		n = put_string(&big_msg[10], matching);
		big_msg[9] = n;
		if (rpc(master, 2804, 10 + (n + 3) / 4, 0) && rpc_port() != 0 &&
		    rpc(rpc_port(), 2802, 6, 0))
			service = rpc_port();
		if (service == 0 && find_tries > 1) {
			u64 t = now() + 100000;
			call2((u32)-90, (u32)t, (u32)(t >> 32));
		}
	}
	return service;
}

/* A connection to it. */
static u32
open_service(u32 master, u32 task, const char *matching)
{
	u32 service = find_service(master, matching);

	if (service == 0)
		return 0;
	big_msg[6] = 2;				/* descriptors */
	big_msg[7] = task;
	big_msg[8] = 0;
	big_msg[9] = PORT_COPY_SEND;
	big_msg[10] = 0;			/* no properties */
	big_msg[11] = 0;
	big_msg[12] = 1u << 24;			/* out-of-line memory */
	put_ndr(13);
	big_msg[15] = 0;			/* type */
	put_ndr(16);
	big_msg[18] = 0;
	return rpc(service, 2862, 19, 1) ? rpc_port() : 0;
}

/*
 * IOConnectCallMethod. The numbers in are 32-bit here, those out are left in
 * big_reply; returns where the structure is, or 0 for an error.
 */
static u32 *
method(u32 connection, u32 selector, const u32 *in, u32 nin,
    const void *structure, u32 size, u32 nout, u32 out_size)
{
	const char *from = structure;
	u32 i, at = 6;
	char *to;

	put_ndr(at);
	big_msg[at + 2] = selector;
	big_msg[at + 3] = nin;
	at += 4;
	for (i = 0; i < nin; i++) {
		big_msg[at++] = in[i];
		big_msg[at++] = 0;
	}
	big_msg[at++] = size;
	to = (char *)&big_msg[at];
	for (i = 0; i < size; i++)
		to[i] = from[i];
	at += (size + 3) / 4;
	big_msg[at++] = 0;
	big_msg[at++] = 0;
	big_msg[at++] = nout;
	big_msg[at++] = out_size;
	big_msg[at++] = 0;
	big_msg[at++] = 0;
	if (!rpc(connection, 2865, at, 0) || big_reply[8] != 0 ||
	    big_reply[9] != nout)
		return 0;
	return &big_reply[10 + nout * 2 + 1];
}

/* IOConnectMapMemory: where a connection's memory is now, or 0. */
static void *
map_memory(u32 connection, u32 task, u32 type)
{
	big_msg[6] = 1;
	big_msg[7] = task;
	big_msg[8] = 0;
	big_msg[9] = PORT_COPY_SEND;
	put_ndr(10);
	big_msg[12] = type;
	big_msg[13] = 0;
	big_msg[14] = 0;
	big_msg[15] = 1;			/* anywhere */
	if (rpc(connection, 2819, 16, 1) && big_reply[8] == 0)
		return (void *)big_reply[9];
	return 0;
}

/* IOConnectUnmapMemory */
static int
unmap_memory(u32 connection, u32 task, u32 type, void *address)
{
	big_msg[6] = 1;
	big_msg[7] = task;
	big_msg[8] = 0;
	big_msg[9] = PORT_COPY_SEND;
	put_ndr(10);
	big_msg[12] = type;
	big_msg[13] = (u32)address;
	return rpc(connection, 2853, 14, 1) && big_reply[8] == 0;
}

static const char picture[] =
    "<dict><key>IOSurfaceWidth</key><integer>320</integer>"
    "<key>IOSurfaceHeight</key><integer>480</integer>"
    "<key>IOSurfaceBytesPerRow</key><integer>1280</integer>"
    "<key>IOSurfacePixelFormat</key><integer>1111970369</integer></dict>";

/* Red, green, blue and white from dark to bright, in a white frame. */
static void
draw_pattern(volatile u32 *pixels)
{
	static const u32 colour[4] = { 0x010000, 0x000100, 0x000001, 0x010101 };
	u32 x, y;

	for (y = 0; y < 480; y++) {
		for (x = 0; x < 320; x++) {
			int edge = x < 2 || x > 317 || y < 2 || y > 477;
			pixels[y * 320 + x] = 0xff000000u |
			    (edge ? 0xffffff : colour[y / 120] * (x * 4 / 5));
		}
	}
}

static void
test_display(void)
{
	static struct {
		u32 id, surface[3], source[3][4], dest[3][4], mask, more[3],
		    turn[3];
	} swap;
	static struct { u32 word[40]; } frame;
	u32 host, task, master = 0, display, root, *out, id = 0, in[3], port;
	volatile u32 *pixels = 0;

	call0((u32)-26);
	reply_port = last.r0;
	call0((u32)-29);
	host = last.r0;
	call0((u32)-28);
	task = last.r0;

	/* No parent entry: the kernel has no port to give back. */
	big_msg[6] = 1;
	big_msg[7] = 0;
	big_msg[8] = 0;
	big_msg[9] = PORT_COPY_SEND;
	put_ndr(10);
	big_msg[12] = 4096;
	big_msg[13] = 0;
	big_msg[14] = (u32)&shared_word & ~4095u;
	big_msg[15] = 0;
	big_msg[16] = 1;
	check(rpc(task, 4817, 17, 1) && rpc_port() != 0,
	    "memory entry without a parent");

	check(call1(SYS_pid_hibernate, -1) == 0, "pid_hibernate");
	check(call3(SYS_stack_snapshot, -1, (u32)big_msg, 4096) == ENOTSUP,
	    "stack_snapshot is declined");
	check(call2(SYS_pid_shutdown_sockets, 99999, 2) == ESRCH,
	    "pid_shutdown_sockets of nobody");

	if (rpc(host, 205, 6, 0))		/* host_get_io_master */
		master = rpc_port();
	check(master != 0, "IOKit's master port");
	display = open_service(master, task, "<dict><key>IOProviderClass</key>"
	    "<string>IOMobileFramebuffer</string></dict>");
	check(display != 0, "a display");
	root = open_service(master, task, "<dict><key>IONameMatch</key>"
	    "<string>IOCoreSurfaceRoot</string></dict>");
	check(root != 0, "picture memory");
	if (display == 0 || root == 0)
		return;
	out = method(display, 8, 0, 0, 0, 0, 2, 0);
	check(out != 0 && big_reply[10] == 320 && big_reply[12] == 480,
	    "the display's size");

	out = method(root, 0, 0, 0, picture, sizeof(picture), 0, 0x4bc);
	if (out != 0) {
		pixels = (volatile u32 *)out[0];
		id = out[1];
	}
	check(id != 0 && pixels != 0 && out[3] == 320 && out[4] == 480 &&
	    out[5] == 1280 && (out[11] & 0xffff) == 4, "a picture of 320x480");
	if (pixels == 0)
		return;
	draw_pattern(pixels);
	in[0] = id;
	in[1] = 0;
	out = method(root, 6, in, 1, 0, 0, 0, 0x4bc);
	check(out != 0 && out[0] == (u32)pixels && out[1] == id,
	    "the same picture by number");
	in[0] = 0x7fffffff;
	check(method(root, 6, in, 1, 0, 0, 0, 0x4bc) == 0,
	    "no picture by a wrong number");

	/* The display tells when a frame begins. */
	call0((u32)-26);
	port = last.r0;
	big_msg[6] = 1;
	big_msg[7] = port;
	big_msg[8] = 0;
	big_msg[9] = 20u << 16;			/* make send */
	put_ndr(10);
	big_msg[12] = 0;			/* type */
	big_msg[13] = 0;
	check(rpc(display, 2818, 14, 1) && big_reply[8] == 0,
	    "a port for frames");
	in[0] = 0x1234;
	in[1] = 0x5678;
	out = method(display, 9, in, 2, 0, 0, 0, 0);
	call((u32)-31, (u32)&frame, 2 | 0x100, 0, sizeof(frame), port, 500, 0,
	    0, 0, 0);
	check(out != 0 && last.r0 == 0 && frame.word[5] == 53, "a frame begins");
	in[0] = in[1] = 0;
	check(method(display, 9, in, 2, 0, 0, 0, 0) != 0, "no more frames");

	out = method(display, 4, 0, 0, 0, 0, 1, 0);
	swap.id = out != 0 ? big_reply[10] : 0;
	swap.surface[0] = id;
	swap.source[0][2] = swap.dest[0][2] = 320;
	swap.source[0][3] = swap.dest[0][3] = 480;
	swap.mask = 7;
	check(out != 0 && method(display, 5, 0, 0, &swap, sizeof(swap), 0, 0) != 0,
	    "show the picture");
	swap.mask = 2;				/* outside of the picture */
	swap.surface[1] = id;
	swap.source[1][1] = 1;
	swap.source[1][2] = swap.dest[1][2] = 320;
	swap.source[1][3] = swap.dest[1][3] = 480;
	check(method(display, 5, 0, 0, &swap, sizeof(swap), 0, 0) == 0,
	    "nothing outside of a picture");
}

/*
 * The 3D unit, which QEMU does not have: jobs as a program sends them
 * (v3d_user.h). The kernel must refuse a bad one, and survive an endless one.
 */
static u32	v3d;			/* the connection */
static struct job job;

/* A call with numbers only; its results are in big_reply[10], [12] ... */
static int
v3d_call(u32 selector, u32 a, u32 b, u32 nin, u32 nout)
{
	u32 in[2];

	in[0] = a;
	in[1] = b;
	return method(v3d, selector, in, nin, 0, 0, nout, 0) != 0;
}

static u32
v3d_shader(const uint32_t *code, u32 size)
{
	return v3d_call(V3D_CALL_CREATE_SHADER, (u32)code, size, 2, 1) ?
	    big_reply[10] : 0;
}

/* Hands the job in; its number, or 0. */
static u32
v3d_submit(void)
{
	return method(v3d, V3D_CALL_SUBMIT, 0, 0, &job.args, sizeof(job.args),
	    1, 0) != 0 ? big_reply[10] : 0;
}

static int
v3d_run(void)
{
	u32 number = v3d_submit();

	return number != 0 &&
	    v3d_call(V3D_CALL_WAIT_JOB, number, 5000000, 2, 0);
}

static u32
v3d_failures(void)
{
	return v3d_call(V3D_CALL_FAILURES, 0, 0, 0, 1) ? big_reply[10] : 99;
}

static int
v3d_picture_good(volatile u32 *picture)
{
	u32 i, k;
	int good = 1;

	for (i = 0; i < sizeof(job_points) / sizeof(job_points[0]); i++) {
		u32 p = picture[job_points[i].y * JOB_WIDTH + job_points[i].x];

		for (k = 0; k < 32; k += 8) {
			int off = (int)(p >> k & 0xff) -
			    (int)(job_points[i].colour >> k & 0xff);
			good &= off > -12 && off < 12;
		}
		if (!good) {
			put("syscall self-test: 3D: pixel ");
			putnum(i);
			put(" is ");
			putnum(p);
			put("; tiles with a drawing:");
			for (i = 0; i < 64; i++) {
				u32 x, y, n = 0;

				for (y = 0; y < 64; y++)
					for (x = 0; x < 64; x++)
						n += (i >> 3) * 64 + y < 480 &&
						    picture[((i >> 3) * 64 + y)
						    * JOB_WIDTH + (i & 7) * 64
						    + x] != JOB_GREY &&
						    (i & 7) < 5;
				if ((i & 7) == 0)
					put(" /");
				if ((i & 7) < 5) {
					put(" ");
					putnum(n);
				}
			}
			put("\n");
			break;
		}
	}
	return good;
}

static void
test_3d(void)
{
	u32 host, task, master = 0, handles[BO_COUNT], i, n, last_job = 0;
	volatile u32 *picture, *vertices;
	volatile unsigned short *indices;
	const u32 *from = (const u32 *)job_vertices;
	u32 free_bytes, endless;
	u64 start;

	call0((u32)-29);
	host = last.r0;
	call0((u32)-28);
	task = last.r0;
	if (rpc(host, 205, 6, 0))
		master = rpc_port();
	find_tries = 1;			/* it has had the time to start */
	v3d = open_service(master, task, "<dict><key>IOProviderClass</key>"
	    "<string>BCM2835V3D</string></dict>");
	find_tries = 50;
	if (v3d == 0) {
		put("syscall self-test: no 3D unit\n");
		return;
	}
	check(v3d_call(V3D_CALL_INFO, 0, 0, 0, 5) &&
	    big_reply[10] == 0x02443356 && big_reply[16] >= 8 << 20,
	    "3D: what it is");
	free_bytes = big_reply[18];

	for (i = 0; i < 2; i++)
		handles[i] = v3d_call(V3D_CALL_CREATE, i == BO_PICTURE ?
		    JOB_WIDTH * JOB_HEIGHT * 4 : 256 + 60000 * 2, 0, 1, 2) ?
		    big_reply[10] : 0;
	handles[BO_PIXEL] = v3d_shader(pixel_shader, sizeof(pixel_shader));
	handles[BO_VERTEX] = v3d_shader(vertex_shader, sizeof(vertex_shader));
	handles[BO_COORDINATE] = v3d_shader(coordinate_shader,
	    sizeof(coordinate_shader));
	check(handles[0] && handles[1] && handles[2] && handles[3] &&
	    handles[4], "3D: memory and shaders");
	picture = map_memory(v3d, task, handles[BO_PICTURE]);
	vertices = map_memory(v3d, task, handles[BO_VERTICES]);
	check(picture != 0 && vertices != 0, "3D: memory mapped");
	if (picture == 0 || vertices == 0)
		return;
	for (i = 0, n = 0; i < JOB_WIDTH * JOB_HEIGHT; i++)
		n |= picture[i];
	check(n == 0, "3D: memory is empty at first");
	check(map_memory(v3d, task, handles[BO_PIXEL]) == 0,
	    "3D: a shader can't be mapped");
	for (i = 0; i < sizeof(job_vertices) / 4; i++)
		vertices[i] = from[i];
	indices = (volatile unsigned short *)vertices + 128;
	for (i = 0, n = 0; i < 60000; i++) {
		indices[i] = (unsigned short)n;
		n = n == 2 ? 0 : n + 1;
	}

#define NEW_JOB(count) do {					\
		job_triangle(&job, count);			\
		for (u32 h = 0; h < BO_COUNT; h++)		\
			job.handles[h] = handles[h];		\
	} while (0)
	NEW_JOB(0);
	check(v3d_run() && v3d_failures() == 0, "3D: a job is done");
	check(v3d_picture_good(picture), "3D: its picture");

	NEW_JOB(0);
	job.commands[job.at_shader] = 65;
	check(v3d_submit() == 0, "3D: refuse an unchecked shader record");
	NEW_JOB(0);
	job.args.height = 512;
	check(v3d_submit() == 0, "3D: refuse to draw outside of a picture");
	NEW_JOB(0);
	job.handles[BO_PICTURE] = 1000;
	check(v3d_submit() == 0, "3D: refuse memory that isn't there");
	NEW_JOB(0);
	job.args.bin_cl = 0xC0001000;
	check(v3d_submit() == 0, "3D: refuse commands in kernel memory");
	check(v3d_shader(dma_shader, sizeof(dma_shader)) == 0,
	    "3D: refuse a shader with DMA");

	/* 1000 triangles: more than the binner has at first. */
	for (i = 0; i < JOB_WIDTH * JOB_HEIGHT; i++)
		picture[i] = 0;
	NEW_JOB(3000);
	check(v3d_run() && v3d_failures() == 0 && v3d_picture_good(picture),
	    "3D: a thousand triangles");

	/* One after another, as fast as they go. */
	start = now();
	for (i = 0; i < 200; i++) {
		NEW_JOB(0);
		last_job = v3d_submit();
		if (last_job == 0)
			break;
	}
	check(i == 200 && v3d_call(V3D_CALL_WAIT_JOB, last_job, 5000000, 2, 0),
	    "3D: 200 jobs");
	put("syscall self-test: 3D: 200 pictures in ");
	putnum((u32)(now() - start));
	put(" us\n");
	NEW_JOB(0);
	(void)v3d_submit();
	check(v3d_call(V3D_CALL_WAIT_MEMORY, handles[BO_PICTURE], 5000000, 2,
	    0) && v3d_picture_good(picture), "3D: wait for a picture");

	/* A shader that never ends, twice; then a good job. */
	endless = v3d_shader(endless_shader, sizeof(endless_shader));
	for (i = 0; i < 2; i++) {
		NEW_JOB(0);
		job.handles[BO_PIXEL] = endless;
		job.args.uniforms_size = 4;
		check(endless != 0 && v3d_run() && v3d_failures() == i + 1,
		    "3D: an endless job is stopped");
	}
	for (i = 0; i < JOB_WIDTH * JOB_HEIGHT; i++)
		picture[i] = 0;
	NEW_JOB(0);
	check(v3d_run() && v3d_failures() == 2 && v3d_picture_good(picture),
	    "3D: it works again after that");

	/* 500000 triangles: their lists are far larger than 2 MB. */
	NEW_JOB(60000);
	job_repeat(&job, 25);
	check(v3d_run() && v3d_failures() == 3,
	    "3D: too many triangles for the binner");
	NEW_JOB(0);
	check(v3d_run() && v3d_failures() == 3 && v3d_picture_good(picture),
	    "3D: and again");

	/* What a program unmaps and closes is given back. */
	(void)v3d_call(V3D_CALL_CLOSE, endless, 0, 1, 0);
	check(unmap_memory(v3d, task, handles[BO_PICTURE], (void *)picture) &&
	    unmap_memory(v3d, task, handles[BO_VERTICES], (void *)vertices),
	    "3D: unmap");
	for (i = 0; i < BO_COUNT; i++)
		check(v3d_call(V3D_CALL_CLOSE, handles[i], 0, 1, 0),
		    "3D: close a handle");
	check(v3d_call(V3D_CALL_INFO, 0, 0, 0, 5) &&
	    big_reply[18] == free_bytes, "3D: all memory is given back");
}

/*
 * The touch panel, as iOS's input plug-in uses it. Whoever runs this has to
 * send "tap 80 120" over the console (tools/pi_input.py); without one in 10
 * seconds that part is left out.
 */
static void
test_input(void)
{
	static const u32 options[2] = { 0x30001, 1 };	/* down, up */
	volatile u32 *queue = 0, *e;
	u32 host, task, master = 0, touch, tries, n, i;
	int good = 1;

	call0((u32)-29);
	host = last.r0;
	call0((u32)-28);
	task = last.r0;
	if (rpc(host, 205, 6, 0))
		master = rpc_port();
	touch = open_service(master, task, "<dict><key>IOPropertyMatch</key>"
	    "<dict><key>HIDServiceSupport</key><true/>"
	    "<key>PrimaryUsagePage</key><integer>13</integer></dict></dict>");
	check(touch != 0, "a touch panel");
	check(find_service(master, "<dict><key>IOProviderClass</key>"
	    "<string>IOPMPowerSource</string><key>IOPropertyMatch</key><dict>"
	    "<key>CurrentCapacity</key><integer>100</integer>"
	    "<key>MaxCapacity</key><integer>100</integer>"
	    "<key>ExternalConnected</key><true/>"
	    "<key>FullyCharged</key><true/></dict></dict>") != 0,
	    "a full battery");
	if (touch == 0)
		return;
	check(method(touch, 0, &master, 1, 0, 0, 0, 0) != 0, "open the panel");
	queue = map_memory(touch, task, 0);
	check(queue != 0, "the panel's queue");
	if (queue == 0)
		return;

	put("syscall self-test: waiting for a tap\n");
	/* Each entry: its size, a header, and two events. */
	n = 4 + 24 + 2 * 92;
	for (tries = 0; tries < 100 && queue[2] < 2 * n; tries++) {
		u64 t = now() + 100000;
		call2((u32)-90, (u32)t, (u32)(t >> 32));
	}
	if (queue[2] == 0) {
		put("syscall self-test: nobody tapped\n");
		return;
	}
	for (i = 0; i < 2 && good; i++) {
		e = &queue[3 + i * n / 4];
		good = e[0] == n - 4 && e[6] == 2 &&
		    e[7] == 92 && e[8] == 11 && e[11] == options[i] &&
		    e[12] == 0x4000 && e[13] == 0x4000 && e[16] == 0x23 &&
		    e[18] == 7 &&
		    e[30] == 92 && e[31] == 11 && e[34] == options[i] &&
		    e[35] == 0x4000 && e[36] == 0x4000 && e[39] == 0x22;
	}
	check(good, "a tap at a quarter of the screen");
	if (good)
		put("syscall self-test: tap received\n");
	/* Whoever taps with tools/piload also sends the time. */
	check(call2(SYS_gettimeofday, (u32)&n, 0) == 0 &&
	    last.r0 > 1790000000, "the time, from the PC");
}

/*
 * The sound device, as iOS's CoreAudio uses it: two seconds of four rising
 * notes, written just ahead of where its clock says the device is.
 */
#define SOUND_RING	4096u			/* frames */
#define SOUND_AHEAD	2048u

static void
test_sound(void)
{
	static const u32 note[4] = { 440, 554, 659, 880 };	/* Hz */
	const u32 frames = 2 * 44100;
	volatile struct { u64 sample, time, seed; } *clock;
	volatile short *ring;
	u32 host, task, master = 0, sound, in[2], done = 0, phase = 0, laps = 0;
	u32 seconds;
	u64 start, last_time = 0, last_sample = 0, t;
	int steady = 1;

	call0((u32)-29);
	host = last.r0;
	call0((u32)-28);
	task = last.r0;
	if (rpc(host, 205, 6, 0))
		master = rpc_port();
	sound = open_service(master, task, "<dict><key>IOProviderClass</key>"
	    "<string>IOAudio2Device</string></dict>");
	check(sound != 0, "a sound device");
	if (sound == 0)
		return;
	clock = map_memory(sound, task, 0);
	ring = map_memory(sound, task, 0x10000001);
	check(clock != 0 && ring != 0, "the device's clock and ring");
	check(map_memory(sound, task, 0x10000002) == 0, "no other stream");
	if (clock == 0 || ring == 0)
		return;
	in[0] = 2;				/* the volume */
	in[1] = 1000;
	check(method(sound, 2, in, 2, 0, 0, 1, 0) != 0 && big_reply[10] == 64,
	    "the volume, limited to the loudest");

	put("syscall self-test: playing four notes\n");
	start = now();
	check(method(sound, 0, 0, 0, 0, 0, 0, 0) != 0, "start the sound");
	while (done < frames) {
		u64 at;
		u32 want;

		/* It can change while we read it. */
		do {
			at = clock->sample;
			t = clock->time;
		} while (at != clock->sample || t != clock->time);
		if (at != last_sample) {
			/* A lap takes 92880 us; allow for 2 ms of delay. */
			u32 lap = (u32)(t - last_time);
			if (at != last_sample + SOUND_RING || (last_sample != 0 &&
			    (lap < 90880 || lap > 94880)))
				steady = 0;
			laps++;
		}
		last_sample = at;
		last_time = t;
		want = (u32)at + (u32)(now() - t) * 441 / 10000 + SOUND_AHEAD;
		if (now() - start > 5000000)
			break;
		for (; done < want && done < frames; done++) {
			/* Nearly a sine: x (1 - |x|). */
			int x = (short)(phase >> 16), y;

			y = x * (32768 - (x < 0 ? -x : x)) >> 13;
			y >>= 2;
			phase += note[done / (frames / 4)] * 97391u;
			ring[done % SOUND_RING * 2] = (short)y;
			ring[done % SOUND_RING * 2 + 1] = (short)y;
		}
		t = now() + 10000;
		call2((u32)-90, (u32)t, (u32)(t >> 32));
	}
	seconds = (u32)(now() - start);
	check(steady && laps >= 19 && laps <= 23, "the sound's clock is steady");
	check(done == frames && seconds > 1900000 && seconds < 2200000,
	    "two seconds of sound take two seconds");
	t = now() + 100000;
	call2((u32)-90, (u32)t, (u32)(t >> 32));
	check(method(sound, 1, 0, 0, 0, 0, 0, 0) != 0, "stop the sound");
	check(ring[0] == 0 && ring[SOUND_RING] == 0, "silence is left behind");
}

static int
packed_byte_ok(const u8 *p, u32 i)
{
	return *p == (u8)((i >> 3) * 5 ^ (i >> 11));
}

/* The compressed files that tools/make-hfs-ramdisk.py --packed makes. */
static void
test_compressed(void)
{
	static const struct {
		const char *path;
		u32 size;
	} files[3] = {
		{ "/packed-a", 5000 },		/* in the attribute */
		{ "/packed-b", 1000 },		/* the same, not packed */
		{ "/packed-c", 150000 },	/* in the resource fork */
	};
	static u8 part[3000];
	u32 f, i, n, at, fd;
	const u8 *map;
	int e;

	for (f = 0; f < 3; f++) {
		check(call2(SYS_open, files[f].path, 0) == 0,
		    "open a compressed file");
		if (last.carry)
			return;
		fd = last.r0;
		check(call(SYS_lseek, fd, 0, 0, 2, 0, 0, 0, 0, 0, 0) == 0 &&
		    last.r0 == files[f].size, "size of a compressed file");
		/* Mapped first, so that reading does not bring the pages in. */
		e = call(SYS_mmap, 0, files[f].size, 1, 2, fd, 0, 0, 0, 0, 0);
		map = (const u8 *)last.r0;
		i = files[f].size / 2;
		check(e == 0 && packed_byte_ok(map + i, i),
		    "map a compressed file");
		call(SYS_lseek, fd, 0, 0, 0, 0, 0, 0, 0, 0, 0);
		for (at = 0; ; at += n) {
			if (call3(SYS_read, fd, part, sizeof(part)) != 0)
				break;
			n = last.r0;
			for (i = 0; i < n && packed_byte_ok(part + i, at + i);)
				i++;
			if (n == 0 || i < n)
				break;
		}
		check(at == files[f].size && last.r0 == 0 && !last.carry,
		    "read a compressed file");
		for (i = 0; e == 0 && i < files[f].size &&
		    packed_byte_ok(map + i, i);)
			i++;
		check(i == files[f].size, "all of a mapped compressed file");
		if (e == 0)
			call2(SYS_munmap, map, files[f].size);
		call1(SYS_close, fd);
	}
}

/*
 * The network of tools/piload --net --net-echo: its router returns what port
 * 7 gets. There is no DHCP client here, so set the address it would give.
 */
#define SYS_ioctl	54
#define SYS_socket	97
#define SYS_connect	98
#define SIOCAIFADDR	0x8040691au
#define SIOCSIFFLAGS	0x80206910u
#define SIOCGIFFLAGS	0xc0206911u
#define SIOCGIFMEDIA	0xc0286938u
#define ECHO_BYTES	(512u * 1024)

static u8
echo_byte(u32 i)
{
	return (u8)(i ^ i >> 8 ^ i >> 16);
}

static void
test_network(void)
{
	static const u8 address[64] = "en0\0\0\0\0\0\0\0\0\0\0\0\0\0"
	    "\20\2\0\0\12\117\0\2\0\0\0\0\0\0\0\0"
	    "\20\2\0\0\12\117\0\377\0\0\0\0\0\0\0\0"
	    "\20\2\0\0\377\377\377\0\0\0\0\0\0\0\0";
	static const u8 router[16] = "\20\2\0\7\12\117\0\1";
	static u8 buffer[16384];
	volatile u32 media[10], request[8];
	u32 s, i, n, tries, pid, good = 1;
	u64 start;

	media[0] = request[0] = 'e' | 'n' << 8 | '0' << 16;
	for (i = 1; i < 10; i++)
		media[i] = 0;
	for (i = 1; i < 8; i++)
		request[i] = 0;
	call3(SYS_socket, 2, 2, 0);
	s = last.r0;
	check(call3(SYS_ioctl, s, SIOCGIFFLAGS, request) == 0,
	    "a network interface");
	request[4] |= 1;			/* IFF_UP */
	check(call3(SYS_ioctl, s, SIOCSIFFLAGS, request) == 0 &&
	    call3(SYS_ioctl, s, SIOCAIFADDR, address) == 0, "set it up");
	for (tries = 0; tries < 50 && media[6] != 3; tries++) {
		u64 t = now() + 100000;

		media[8] = 0;
		if (call3(SYS_ioctl, s, SIOCGIFMEDIA, media))
			break;
		call2((u32)-90, (u32)t, (u32)(t >> 32));
	}
	call1(SYS_close, s);
	check(media[6] == 3, "the PC shares its network");
	if (media[6] != 3)
		return;

	call3(SYS_socket, 2, 1, 0);
	s = last.r0;
	check(call3(SYS_connect, s, router, 16) == 0, "connect to the PC");
	start = now();
	call0(SYS_fork);
	if (last.r1) {
		for (i = 0; i < ECHO_BYTES; i += n) {
			for (n = 0; n < sizeof(buffer); n++)
				buffer[n] = echo_byte(i + n);
			if (call3(SYS_write, s, buffer, n) || last.r0 != n)
				break;
		}
		call1(SYS_exit, 0);
	}
	pid = last.r0;
	for (i = 0; i < ECHO_BYTES && good; i += n) {
		n = call3(SYS_read, s, buffer, sizeof(buffer)) ? 0 : last.r0;
		good = n != 0;
		for (u32 j = 0; j < n; j++)
			good &= buffer[j] == echo_byte(i + j);
	}
	check(good && i == ECHO_BYTES, "what the PC sends back");
	put("syscall self-test: network ");
	/* There is no function for a division by a variable here. */
	n = (u32)(now() - start) >> 10;		/* 1.024 ms each */
	for (i = 0; (i + 1) * (n + 1) <= ECHO_BYTES / 1024 * 977; i++)
		__asm__ volatile("");		/* or it becomes a division */
	putnum(i);
	put(" KB/s each way\n");
	if (!good)
		call2(SYS_kill, pid, SIGKILL);
	call(SYS_wait4, pid, 0, 0, 0, 0, 0, 0, 0, 0, 0);
	call1(SYS_close, s);
}

static int
same(const char *a, const char *b)
{
	while (*a && *a == *b)
		a++, b++;
	return *a == *b;
}

void
main(u32 *sp)
{
	u32 argc = sp[0];
	const char **argv = (const char **)&sp[1], **envp = argv + argc + 1;

	if (argc == 2) {
		/* We are the child of an exec test. */
		call1(SYS_exit, same(argv[0], "launchd") && same(argv[1], "exec-child") &&
		    argv[2] == 0 && envp[0] && same(envp[0], "A=1") && !envp[1] ? 42 : 43);
	}
	call2(SYS_open, "/dev/console", 2);
	console = (int)last.r0;
	put("syscall self-test: start\n");
	check(argc == 1 && same(argv[0], SELF), "arguments of process 1");
	test_unaligned();
	test_bsd();
	test_compressed();
	test_vfork();
	test_mach();
	test_display();
	test_3d();
	test_input();
	test_network();
	test_sound();
	test_commpage();
	test_vfp();
	test_signals();
	if (failures) {
		put("syscall self-test: FAILED ");
		putnum((u32)failures);
		put(" of ");
		putnum((u32)checks);
		put(" checks\n");
	} else {
		put("syscall self-test: ok (");
		putnum((u32)checks);
		put(" checks)\n");
	}
	call2(SYS_reboot, 8, 0);		/* RB_HALT */
	for (;;)
		call2((u32)-90, 0xffffffff, 0xffff);
}
