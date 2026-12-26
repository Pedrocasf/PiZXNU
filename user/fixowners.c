/*
 * PiZXNU: repairs the data volume of an iOS card that was made before
 * tools/make-ios-sd.py gave its folders the right owners. iOS's securityd,
 * for one, does not run as root and could not make a keychain.
 *
 * A static armv6 program with no libraries, installed as /sbin/launchd on a
 * ramdisk (make ios-repair-image). It changes the owners and modes of the
 * folders below, nothing else, and halts. It does not unmount the volume, so
 * that iOS checks all of it when it starts next.
 */

typedef unsigned char u8;
typedef unsigned int u32;

#define MOUNT_POINT	"/sbin"		/* the ramdisk has no better one */

#define SYS_read	3
#define SYS_write	4
#define SYS_open	5
#define SYS_close	6
#define SYS_chmod	15
#define SYS_chown	16
#define SYS_sync	36
#define SYS_reboot	55
#define SYS_gettimeofday 116
#define SYS_mount	167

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

static const struct {
	const char	*path;
	u32		mode, owner, group;
} folders[] = {
	/* The first tells whether this is the right volume. */
	{ "/Keychains", 0755, 64, 0 },
	{ "/wireless", 0755, 25, 25 },
	{ "/wireless/Library", 0755, 25, 25 },
	{ "/Managed Preferences/mobile", 0755, 501, 501 },
	{ "/MobileDevice/ProvisioningProfiles", 0755, 501, 501 },
	{ "/ea", 0755, 501, 501 },
	{ "/spool/mdt", 0755, 501, 501 },
	{ "/run", 0775, 0, 1 },
	{ "/db/timezone", 0777, 0, 0 },
};

/* On a card for a Pi the boot files come first; for QEMU there are none. */
static const char *const devices[] = { "/dev/disk0s3", "/dev/disk0s2" };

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

/*
 * After the Pi was unplugged the volume is marked as in use, and the kernel
 * does not mount it for writing before fsck_hfs has seen it. We only change
 * records that exist, so we go ahead. Mounting marks it in use again.
 */
static int
mark_unmounted(const char *path)
{
	static u8 block[4096];
	int device = call(SYS_open, (u32)path, 0, 0, 0), n;

	if (device < 0)
		return device;
	n = call(SYS_read, (u32)device, (u32)block, sizeof(block), 0);
	call(SYS_close, (u32)device, 0, 0, 0);
	if (n != (int)sizeof(block))
		return n < 0 ? n : -5;
	/* The volume with iOS itself says HX, and is none of our business. */
	if (block[1024] != 'H' || block[1025] != '+')
		return -22;
	if (block[1030] & 1)
		return 0;
	block[1030] |= 1;
	device = call(SYS_open, (u32)path, 1, 0, 0);
	if (device < 0)
		return device;
	n = call(SYS_write, (u32)device, (u32)block, sizeof(block), 0);
	call(SYS_close, (u32)device, 0, 0, 0);
	return n == (int)sizeof(block) ? 0 : n < 0 ? n : -5;
}

int
main(void)
{
	/* struct hfs_mount_args: the device; the rest is for plain HFS. */
	static u32 args[12];
	char path[128];
	u32 i, k, n, tries;
	int error = 0, failed = 0;

	console = call(SYS_open, (u32)"/dev/console", 2, 0, 0);
	put("ios-repair: start\n");
	for (tries = 0; tries < 30; tries++) {
		args[0] = (u32)devices[tries % 2];
		error = mark_unmounted(devices[tries % 2]);
		if (error == 0)
			error = call(SYS_mount, (u32)"hfs", (u32)MOUNT_POINT, 0,
			    (u32)args);
		if (error == 0)
			break;
		if (tries % 2)
			wait_seconds(1);	/* it may not be there yet */
	}
	if (error != 0) {
		put("ios-repair: FAILED, cannot mount the data volume");
		put_error(-error);
		goto halt;
	}
	for (i = 0; i < sizeof(folders) / sizeof(folders[0]); i++) {
		n = 0;
		for (k = 0; MOUNT_POINT[k]; k++)
			path[n++] = MOUNT_POINT[k];
		for (k = 0; folders[i].path[k]; k++)
			path[n++] = folders[i].path[k];
		path[n] = '\0';
		error = call(SYS_chown, (u32)path, folders[i].owner, folders[i].group, 0);
		if (error == 0)
			error = call(SYS_chmod, (u32)path, folders[i].mode, 0, 0);
		put("ios-repair: ");
		put(folders[i].path);
		if (error == 0)
			put(": ok\n");
		else {
			put_error(-error);
			failed = 1;
			if (i == 0)
				break;
		}
	}
	for (i = 0; i < 3; i++) {
		call(SYS_sync, 0, 0, 0, 0);
		wait_seconds(1);
	}
	put(failed ? "ios-repair: FAILED for some folders\n" : "ios-repair: done\n");
halt:
	call(SYS_reboot, RB_HALT | RB_NOSYNC, 0, 0, 0);
	for (;;)
		;
}
