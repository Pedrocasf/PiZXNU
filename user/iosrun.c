/*
 * PiZXNU: runs one program with iOS's own libraries, but without the rest of
 * iOS: a static armv6 program, installed as /sbin/launchd on a ramdisk that has
 * the other as /program (make gltest-image). It mounts iOS's system volume from
 * the card, for reading only, makes it the root, and starts the program from
 * outside of it. When that ends, so does this. Nothing on the card changes.
 *
 * If a second volume follows in the ramdisk, it is put over the folder of iOS's
 * OpenGLES.framework, to try that without writing it to the card.
 */

typedef unsigned char u8;
typedef unsigned int u32;

#define MOUNT_POINT	"/sbin"		/* the ramdisk has no better one */

#define SYS_fork	2
#define SYS_write	4
#define SYS_open	5
#define SYS_wait4	7
#define SYS_execve	59
#define SYS_chroot	61
#define SYS_dup2	90
#define SYS_reboot	55
#define SYS_gettimeofday 116
#define SYS_mount	167
#define SYS_access	33

#define MNT_RDONLY	1
#define RB_NOSYNC	4
#define RB_HALT		8

__asm__(
	"	.text\n"
	"	.syntax unified\n"
	"	.code 32\n"
	"	.align 2\n"
	"	.globl _start\n"
	"_start:\n"
	"	bic	sp, sp, #7\n"
	"	bl	_main\n"
	"	udf	#0\n"
);

#define OPENGLES	MOUNT_POINT "/System/Library/Frameworks/OpenGLES.framework"

static int console;

/* Returns the result, or minus the error. */
static int
call(u32 number, u32 a, u32 b, u32 c, u32 d)
{
	register u32 r0 __asm__("r0") = a;
	register u32 r1 __asm__("r1") = b;
	register u32 r2 __asm__("r2") = c;
	register u32 r3 __asm__("r3") = d;
	register u32 r12 __asm__("r12") = number;

	__asm__ volatile("svc #0x80\n\trsbcs r0, r0, #0"
	    : "+r"(r0), "+r"(r1), "+r"(r2), "+r"(r3), "+r"(r12)
	    : : "r9", "lr", "cc", "memory");
	return (int)r0;
}

static void
put(const char *text)
{
	u32 length = 0;

	while (text[length])
		length++;
	call(SYS_write, (u32)console, (u32)text, length, 0);
}

static void
put_error(int error)
{
	char text[] = ": error 000\n";
	int digit;

	for (digit = 10; digit > 7; digit--) {
		int tens = 0;

		for (; error >= 10; error -= 10)
			tens++;
		text[digit] = (char)('0' + error);
		error = tens;
	}
	put(text);
}

static void
wait_seconds(u32 seconds)
{
	/* As in iOS, the seconds come back in r0, not in the structure. */
	static u32 time[2];
	u32 start = (u32)call(SYS_gettimeofday, (u32)time, 0, 0, 0);

	while ((u32)call(SYS_gettimeofday, (u32)time, 0, 0, 0) - start < seconds)
		;
}

/* 0 in the child; the kernel says which it is in r1. */
static int
fork_program(void)
{
	register u32 r0 __asm__("r0");
	register u32 r1 __asm__("r1");
	register u32 r12 __asm__("r12") = SYS_fork;

	__asm__ volatile("svc #0x80\n\trsbcs r0, r0, #0\n\tmovcs r1, #0"
	    : "=r"(r0), "=r"(r1), "+r"(r12) : : "r2", "r3", "r9", "lr", "cc",
	    "memory");
	return r1 == 1 ? 0 : (int)r0;
}

int
main(void)
{
	/* struct hfs_mount_args: the device; the rest is for plain HFS. */
	static u32 args[12];
	/* On a card for a Pi the boot files come first. */
	static const char *const devices[] = { "/dev/disk0s1", "/dev/disk0s2" };
	static const char *const argv[] = { "./program", 0 };
	static const char *const envp[] = { "PATH=/usr/bin:/bin", "HOME=/", 0 };
	int error = 0, child, status = 0;
	u32 tries;

	console = call(SYS_open, (u32)"/dev/console", 2, 0, 0);
	put("iosrun: start\n");
	for (tries = 0; tries < 60; tries++) {
		args[0] = (u32)devices[tries % 2];
		error = call(SYS_mount, (u32)"hfs", (u32)MOUNT_POINT,
		    MNT_RDONLY, (u32)args);
		if (error == 0)
			break;
		if (tries % 2)
			wait_seconds(1);	/* it may not be there yet */
	}
	if (error == 0)
		error = call(SYS_mount, (u32)"devfs", (u32)MOUNT_POINT "/dev",
		    0, 0);
	if (error != 0) {
		put("iosrun: FAILED, cannot mount iOS");
		put_error(-error);
		goto halt;
	}
	put(args[0] == (u32)devices[0] ? "iosrun: iOS is on disk0s1\n" :
	    "iosrun: iOS is on disk0s2\n");
	if (call(SYS_access, (u32)"/dev/md1", 0, 0, 0) == 0) {
		args[0] = (u32)"/dev/md1";
		error = call(SYS_mount, (u32)"hfs", (u32)OPENGLES, MNT_RDONLY,
		    (u32)args);
		put("iosrun: our OpenGLES.framework");
		if (error != 0)
			put_error(-error);
		else
			put("\n");
	}
	child = fork_program();
	if (child == 0) {
		call(SYS_dup2, (u32)console, 0, 0, 0);
		call(SYS_dup2, (u32)console, 1, 0, 0);
		call(SYS_dup2, (u32)console, 2, 0, 0);
		/* The current folder stays where it is, outside. */
		error = call(SYS_chroot, (u32)MOUNT_POINT, 0, 0, 0);
		if (error == 0)
			error = call(SYS_execve, (u32)argv[0], (u32)argv,
			    (u32)envp, 0);
		put("iosrun: FAILED, cannot start the program");
		put_error(-error);
		for (;;)
			;
	}
	while ((error = call(SYS_wait4, (u32)child, (u32)&status, 0, 0)) == -4)
		;
	if (error < 0) {
		put("iosrun: wait");
		put_error(-error);
	}
	put(status == 0 ? "iosrun: done\n" :
	    (status & 0x7f) ? "iosrun: FAILED, stopped by signal" :
	    "iosrun: FAILED, result");
	if (status != 0)
		put_error((status & 0x7f) ? status & 0x7f : status >> 8 & 0xff);
halt:
	call(SYS_reboot, RB_HALT | RB_NOSYNC, 0, 0, 0);
	for (;;)
		;
}
