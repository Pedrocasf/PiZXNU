/*
 * PiZXNU: what our own programs and libraries for iOS 4.2.1 (armv6) need of
 * the C library. All its headers here just include this one. Written for this
 * project; sizes, constants and names are those of Darwin's ABI.
 */
#ifndef _PZLIBC_H_
#define _PZLIBC_H_

#include <stddef.h>
#include <stdint.h>
#include <stdarg.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Types */
typedef int		ssize_t;
typedef int64_t		off_t;
typedef int32_t		pid_t;
typedef int32_t		dev_t;
typedef uint32_t	uid_t, gid_t;
typedef uint16_t	mode_t, nlink_t;
typedef uint64_t	ino_t;
typedef int32_t		blksize_t, suseconds_t;
typedef int64_t		blkcnt_t;
typedef uint32_t	useconds_t;
typedef long		time_t;
typedef unsigned long	clock_t;
typedef char		*caddr_t;
typedef unsigned char	u_char;
typedef unsigned short	u_short;
typedef unsigned int	u_int;
typedef unsigned long	u_long;
typedef int		clockid_t;

/* errno.h */
extern int	*__error(void);
#define errno	(*__error())
#define EPERM		1
#define ENOENT		2
#define ESRCH		3
#define EINTR		4
#define EIO		5
#define EBADF		9
#define ENOMEM		12
#define EACCES		13
#define EFAULT		14
#define EBUSY		16
#define EEXIST		17
#define ENODEV		19
#define EINVAL		22
#define ENOTTY		25
#define ENOSPC		28
#define ERANGE		34
#define EAGAIN		35
#define ENOTSUP		45
#define ETIMEDOUT	60
#define ETIME		101
#define ENOSYS		78
#define EOVERFLOW	84

/* assert.h: see there */
extern void	__assert_rtn(const char *function, const char *file, int line,
		    const char *what) __attribute__((noreturn));

/* stdio.h */
typedef struct __sFILE FILE;
extern FILE	*__stdinp, *__stdoutp, *__stderrp;
#define stdin	__stdinp
#define stdout	__stdoutp
#define stderr	__stderrp
#define EOF	(-1)
#define BUFSIZ	1024
#define _IOFBF	0
#define _IOLBF	1
#define _IONBF	2
#define SEEK_SET	0
#define SEEK_CUR	1
#define SEEK_END	2
#define __PRINTF(a, b)	__attribute__((format(printf, a, b)))
extern int	printf(const char *, ...) __PRINTF(1, 2);
extern int	fprintf(FILE *, const char *, ...) __PRINTF(2, 3);
extern int	sprintf(char *, const char *, ...) __PRINTF(2, 3);
extern int	snprintf(char *, size_t, const char *, ...) __PRINTF(3, 4);
extern int	asprintf(char **, const char *, ...) __PRINTF(2, 3);
extern int	vprintf(const char *, va_list);
extern int	vfprintf(FILE *, const char *, va_list);
extern int	vsprintf(char *, const char *, va_list);
extern int	vsnprintf(char *, size_t, const char *, va_list);
extern int	vasprintf(char **, const char *, va_list);
extern int	sscanf(const char *, const char *, ...);
extern int	fscanf(FILE *, const char *, ...);
extern FILE	*fopen(const char *, const char *), *fdopen(int, const char *);
extern int	fclose(FILE *), fflush(FILE *), feof(FILE *), ferror(FILE *);
extern int	fseek(FILE *, long, int), fileno(FILE *);
extern long	ftell(FILE *);
extern void	rewind(FILE *), clearerr(FILE *);
extern size_t	fread(void *, size_t, size_t, FILE *);
extern size_t	fwrite(const void *, size_t, size_t, FILE *);
extern int	fputs(const char *, FILE *), puts(const char *);
extern int	fputc(int, FILE *), putc(int, FILE *), putchar(int);
extern int	fgetc(FILE *), getc(FILE *), getchar(void), ungetc(int, FILE *);
extern char	*fgets(char *, int, FILE *);
extern void	flockfile(FILE *), funlockfile(FILE *);
extern int	setvbuf(FILE *, char *, int, size_t);
extern void	perror(const char *);
extern int	remove(const char *), rename(const char *, const char *);

/* stdlib.h */
#define EXIT_SUCCESS	0
#define EXIT_FAILURE	1
#define RAND_MAX	0x7fffffff
typedef struct { int quot, rem; } div_t;
extern void	*malloc(size_t), *calloc(size_t, size_t);
extern void	*realloc(void *, size_t), *valloc(size_t);
extern void	free(void *);
extern int	posix_memalign(void **, size_t, size_t);
extern void	abort(void) __attribute__((noreturn));
extern void	exit(int) __attribute__((noreturn));
extern void	_exit(int) __attribute__((noreturn));
extern int	atexit(void (*)(void));
extern int	abs(int);
extern long	labs(long);
extern long long llabs(long long);
extern int	atoi(const char *);
extern long	atol(const char *);
extern double	atof(const char *), strtod(const char *, char **);
extern float	strtof(const char *, char **);
extern long	strtol(const char *, char **, int);
extern long long strtoll(const char *, char **, int);
extern unsigned long strtoul(const char *, char **, int);
extern unsigned long long strtoull(const char *, char **, int);
extern char	*getenv(const char *);
extern int	setenv(const char *, const char *, int), unsetenv(const char *);
extern void	qsort(void *, size_t, size_t,
		    int (*)(const void *, const void *));
extern void	*bsearch(const void *, const void *, size_t, size_t,
		    int (*)(const void *, const void *));
extern int	rand(void);
extern void	srand(unsigned);
extern long	random(void);
extern void	srandom(unsigned);
extern int	mkstemp(char *);

/* string.h, strings.h */
extern void	*memcpy(void *, const void *, size_t);
extern void	*memmove(void *, const void *, size_t);
extern void	*memset(void *, int, size_t);
extern void	*memchr(const void *, int, size_t);
extern int	memcmp(const void *, const void *, size_t);
extern void	bzero(void *, size_t), bcopy(const void *, void *, size_t);
extern size_t	strlen(const char *), strspn(const char *, const char *);
extern size_t	strcspn(const char *, const char *);
extern char	*strcpy(char *, const char *);
extern char	*stpcpy(char *, const char *);
extern char	*strncpy(char *, const char *, size_t);
extern size_t	strlcpy(char *, const char *, size_t);
extern size_t	strlcat(char *, const char *, size_t);
extern char	*strcat(char *, const char *);
extern char	*strncat(char *, const char *, size_t);
extern int	strcmp(const char *, const char *);
extern int	strncmp(const char *, const char *, size_t);
extern int	strcasecmp(const char *, const char *);
extern int	strncasecmp(const char *, const char *, size_t);
extern int	strcoll(const char *, const char *);
extern char	*strchr(const char *, int), *strrchr(const char *, int);
extern char	*strstr(const char *, const char *);
extern char	*strpbrk(const char *, const char *);
extern char	*strtok(char *, const char *);
extern char	*strtok_r(char *, const char *, char **);
extern char	*strdup(const char *), *strerror(int);
extern int	ffs(int);
/* iOS 4 does not have these: ours are in pzrt.cpp. */
extern size_t	strnlen(const char *, size_t);
extern char	*strndup(const char *, size_t);

/* ctype.h */
extern int	isalnum(int), isalpha(int), isdigit(int), isxdigit(int);
extern int	isspace(int), isupper(int), islower(int), isprint(int);
extern int	ispunct(int), iscntrl(int), isgraph(int);
extern int	tolower(int), toupper(int);

/* math.h */
#define HUGE_VAL	__builtin_huge_val()
#define HUGE_VALF	__builtin_huge_valf()
#define INFINITY	__builtin_inff()
#define NAN		__builtin_nanf("")
#define M_E		2.71828182845904523536
#define M_LOG2E		1.44269504088896340736
#define M_LOG10E	0.434294481903251827651
#define M_LN2		0.693147180559945309417
#define M_LN10		2.30258509299404568402
#define M_PI		3.14159265358979323846
#define M_PI_2		1.57079632679489661923
#define M_PI_4		0.785398163397448309616
#define M_1_PI		0.318309886183790671538
#define M_2_PI		0.636619772367581343076
#define M_SQRT2		1.41421356237309504880
#define M_SQRT1_2	0.707106781186547524401
#define FP_NAN		1
#define FP_INFINITE	2
#define FP_ZERO		3
#define FP_NORMAL	4
#define FP_SUBNORMAL	5
#ifndef __cplusplus
#define isnan(x)	__builtin_isnan(x)
#define isinf(x)	__builtin_isinf(x)
#define isfinite(x)	__builtin_isfinite(x)
#define isnormal(x)	__builtin_isnormal(x)
#define signbit(x)	__builtin_signbit(x)
#define fpclassify(x)	__builtin_fpclassify(FP_NAN, FP_INFINITE, \
			    FP_NORMAL, FP_SUBNORMAL, FP_ZERO, x)
#endif
#define __M1(n)	extern double n(double); extern float n##f(float);
#define __M2(n)	extern double n(double, double); \
		extern float n##f(float, float);
__M1(acos) __M1(asin) __M1(atan) __M1(cos) __M1(sin) __M1(tan) __M1(acosh)
__M1(asinh) __M1(atanh) __M1(cosh) __M1(sinh) __M1(tanh) __M1(exp) __M1(exp2)
__M1(expm1) __M1(log) __M1(log10) __M1(log2) __M1(log1p) __M1(logb)
__M1(fabs) __M1(cbrt) __M1(sqrt) __M1(erf) __M1(erfc) __M1(lgamma)
__M1(tgamma) __M1(ceil) __M1(floor) __M1(nearbyint) __M1(rint) __M1(round)
__M1(trunc)
__M2(atan2) __M2(hypot) __M2(pow) __M2(fmod) __M2(remainder) __M2(copysign)
__M2(nextafter) __M2(fdim) __M2(fmax) __M2(fmin)
extern double	frexp(double, int *), ldexp(double, int), modf(double, double *);
extern float	frexpf(float, int *), ldexpf(float, int), modff(float, float *);
extern double	scalbn(double, int), fma(double, double, double);
extern float	scalbnf(float, int), fmaf(float, float, float);
extern int	ilogb(double), ilogbf(float);
extern long	lrint(double), lrintf(float), lround(double), lroundf(float);
extern long long llrint(double), llrintf(float), llround(double), llroundf(float);

/* locale.h, xlocale.h */
typedef struct _xlocale	*locale_t;
#define LC_ALL		0
#define LC_NUMERIC	4
#define LC_ALL_MASK	0x3f
#define LC_NUMERIC_MASK	0x10
extern char	*setlocale(int, const char *);
extern locale_t	newlocale(int, const char *, locale_t), uselocale(locale_t);
extern void	freelocale(locale_t);
extern double	strtod_l(const char *, char **, locale_t);
extern float	strtof_l(const char *, char **, locale_t);

/* time.h, sys/time.h */
struct timespec	{ time_t tv_sec; long tv_nsec; };
struct timeval	{ time_t tv_sec; suseconds_t tv_usec; };
struct timezone	{ int tz_minuteswest, tz_dsttime; };
struct tm {
	int	tm_sec, tm_min, tm_hour, tm_mday, tm_mon, tm_year, tm_wday;
	int	tm_yday, tm_isdst;
	long	tm_gmtoff;
	char	*tm_zone;
};
#define CLOCKS_PER_SEC	1000000
extern time_t	time(time_t *);
extern clock_t	clock(void);
extern struct tm *localtime(const time_t *), *gmtime(const time_t *);
extern size_t	strftime(char *, size_t, const char *, const struct tm *);
extern int	nanosleep(const struct timespec *, struct timespec *);
extern int	gettimeofday(struct timeval *, void *);
/* iOS 4 does not have this: ours is in pzrt.cpp. */
#define CLOCK_REALTIME	0
#define CLOCK_MONOTONIC	1
extern int	clock_gettime(clockid_t, struct timespec *);

/* unistd.h, fcntl.h, sys/mman.h, sys/ioctl.h, sched.h */
#define STDIN_FILENO	0
#define STDOUT_FILENO	1
#define STDERR_FILENO	2
#define R_OK		4
#define W_OK		2
#define X_OK		1
#define F_OK		0
#define _SC_PAGESIZE	29
#define _SC_PAGE_SIZE	29
#define _SC_NPROCESSORS_CONF	57
#define _SC_NPROCESSORS_ONLN	58
extern void	sync(void);
extern int	close(int), dup(int), access(const char *, int), unlink(const char *);
extern ssize_t	read(int, void *, size_t), write(int, const void *, size_t);
extern off_t	lseek(int, off_t, int);
extern int	ftruncate(int, off_t), usleep(useconds_t), rmdir(const char *);
extern unsigned	sleep(unsigned);
extern pid_t	getpid(void), getppid(void), fork(void);
extern uid_t	getuid(void), geteuid(void);
extern gid_t	getgid(void), getegid(void);
extern long	sysconf(int);
extern int	getpagesize(void), isatty(int), issetugid(void);
extern int	chdir(const char *), fchdir(int), chroot(const char *);
extern int	execve(const char *, char *const *, char *const *);
extern char	*getcwd(char *, size_t);
extern int	sched_yield(void);
#define O_RDONLY	0x0000
#define O_WRONLY	0x0001
#define O_RDWR		0x0002
#define O_NONBLOCK	0x0004
#define O_APPEND	0x0008
#define O_CREAT		0x0200
#define O_TRUNC		0x0400
#define O_EXCL		0x0800
#define O_CLOEXEC	0
#define F_DUPFD		0
#define F_GETFD		1
#define F_SETFD		2
#define F_GETFL		3
#define F_SETFL		4
#define FD_CLOEXEC	1
extern int	open(const char *, int, ...), fcntl(int, int, ...);
extern int	ioctl(int, unsigned long, ...);
#define PROT_NONE	0
#define PROT_READ	1
#define PROT_WRITE	2
#define PROT_EXEC	4
#define MAP_SHARED	0x0001
#define MAP_PRIVATE	0x0002
#define MAP_FIXED	0x0010
#define MAP_ANON	0x1000
#define MAP_ANONYMOUS	MAP_ANON
#define MAP_FAILED	((void *)-1)
extern void	*mmap(void *, size_t, int, int, int, off_t);
extern int	munmap(void *, size_t), mprotect(void *, size_t, int);

/* sys/stat.h: with 64-bit inode numbers, as iOS always has them */
struct stat {
	dev_t		st_dev;
	mode_t		st_mode;
	nlink_t		st_nlink;
	ino_t		st_ino;
	uid_t		st_uid;
	gid_t		st_gid;
	dev_t		st_rdev;
	struct timespec	st_atimespec, st_mtimespec, st_ctimespec;
	struct timespec	st_birthtimespec;
	off_t		st_size;
	blkcnt_t	st_blocks;
	blksize_t	st_blksize;
	uint32_t	st_flags, st_gen;
	int32_t		st_lspare;
	int64_t		st_qspare[2];
};
#define st_mtime	st_mtimespec.tv_sec
#define S_IFMT		0170000
#define S_IFDIR		0040000
#define S_IFREG		0100000
#define S_IFCHR		0020000
#define S_ISDIR(m)	(((m) & S_IFMT) == S_IFDIR)
#define S_ISREG(m)	(((m) & S_IFMT) == S_IFREG)
#define S_ISCHR(m)	(((m) & S_IFMT) == S_IFCHR)
extern int	stat(const char *, struct stat *), fstat(int, struct stat *);
extern int	lstat(const char *, struct stat *), mkdir(const char *, mode_t);

/* sys/sysctl.h */
#define CTL_HW		6
#define HW_NCPU		3
#define HW_PHYSMEM	5
#define HW_PAGESIZE	7
#define HW_MEMSIZE	24
extern int	sysctl(int *, u_int, void *, size_t *, void *, size_t);
extern int	sysctlbyname(const char *, void *, size_t *, void *, size_t);
extern char	***_NSGetArgv(void);
extern const char *getprogname(void);
extern int	_NSGetExecutablePath(char *, uint32_t *);

/* err.h */
extern void	err(int, const char *, ...), errx(int, const char *, ...);
extern void	warn(const char *, ...), warnx(const char *, ...);

/* sys/resource.h */
#define RUSAGE_SELF	0
struct rusage {
	struct timeval	ru_utime, ru_stime;
	long		ru_maxrss, ru_rest[13];
};
extern int	getrusage(int, struct rusage *);

/* signal.h */
typedef uint32_t sigset_t;
#define SIGTRAP		5
#define SIGABRT		6
#define SIGBUS		10
#define SIGSEGV		11
#define SIGSYS		12
#define SIG_BLOCK	1
#define SIG_UNBLOCK	2
#define SIG_SETMASK	3
#define SIG_DFL		((void (*)(int))0)
#define NSIG		32
#define SA_SIGINFO	0x0040
typedef struct __siginfo siginfo_t;
struct sigaction {
	union {
		void	(*sa_handler)(int);
		void	(*sa_sigaction)(int, siginfo_t *, void *);
	};
	sigset_t	sa_mask;
	int		sa_flags;
};
extern int	sigaction(int, const struct sigaction *, struct sigaction *);
extern int	raise(int), kill(pid_t, int);
extern void	(*signal(int, void (*)(int)))(int);
extern int	sigfillset(sigset_t *), sigemptyset(sigset_t *);
extern int	sigaddset(sigset_t *, int), sigdelset(sigset_t *, int);

/* setjmp.h: r4 to r14, d8 to d15, and the signals */
typedef int	jmp_buf[28];
extern int	setjmp(jmp_buf) __attribute__((returns_twice));
extern int	_setjmp(jmp_buf) __attribute__((returns_twice));
extern void	longjmp(jmp_buf, int) __attribute__((noreturn));
extern void	_longjmp(jmp_buf, int) __attribute__((noreturn));

/* pthread.h */
typedef struct _opaque_pthread_t *pthread_t;
typedef struct { long sig; char opaque[36]; } pthread_attr_t;
typedef struct { long sig; char opaque[40]; } pthread_mutex_t;
typedef struct { long sig; char opaque[8]; } pthread_mutexattr_t;
typedef struct { long sig; char opaque[24]; } pthread_cond_t;
typedef struct { long sig; char opaque[4]; } pthread_condattr_t;
typedef struct { long sig; char opaque[4]; } pthread_once_t;
typedef struct { long sig; char opaque[124]; } pthread_rwlock_t;
typedef struct { long sig; char opaque[12]; } pthread_rwlockattr_t;
typedef unsigned long pthread_key_t;
#define PTHREAD_MUTEX_INITIALIZER	{ 0x32AAABA7, { 0 } }
#define PTHREAD_COND_INITIALIZER	{ 0x3CB0B1BB, { 0 } }
#define PTHREAD_RWLOCK_INITIALIZER	{ 0x2DA8B3B4, { 0 } }
#define PTHREAD_ONCE_INIT		{ 0x30B1BCBA, { 0 } }
#define PTHREAD_MUTEX_NORMAL		0
#define PTHREAD_MUTEX_RECURSIVE		2
#define PTHREAD_KEYS_MAX		512
extern int	pthread_create(pthread_t *, const pthread_attr_t *,
		    void *(*)(void *), void *);
extern int	pthread_join(pthread_t, void **), pthread_detach(pthread_t);
extern void	pthread_exit(void *) __attribute__((noreturn));
extern pthread_t pthread_self(void);
extern int	pthread_equal(pthread_t, pthread_t);
extern int	pthread_once(pthread_once_t *, void (*)(void));
extern int	pthread_attr_init(pthread_attr_t *);
extern int	pthread_attr_destroy(pthread_attr_t *);
extern int	pthread_attr_setstacksize(pthread_attr_t *, size_t);
extern int	pthread_setname_np(const char *);
extern int	pthread_sigmask(int, const sigset_t *, sigset_t *);
extern int	pthread_mutex_init(pthread_mutex_t *, const pthread_mutexattr_t *);
extern int	pthread_mutex_destroy(pthread_mutex_t *);
extern int	pthread_mutex_lock(pthread_mutex_t *);
extern int	pthread_mutex_trylock(pthread_mutex_t *);
extern int	pthread_mutex_unlock(pthread_mutex_t *);
extern int	pthread_mutexattr_init(pthread_mutexattr_t *);
extern int	pthread_mutexattr_destroy(pthread_mutexattr_t *);
extern int	pthread_mutexattr_settype(pthread_mutexattr_t *, int);
extern int	pthread_cond_init(pthread_cond_t *, const pthread_condattr_t *);
extern int	pthread_cond_destroy(pthread_cond_t *);
extern int	pthread_cond_signal(pthread_cond_t *);
extern int	pthread_cond_broadcast(pthread_cond_t *);
extern int	pthread_cond_wait(pthread_cond_t *, pthread_mutex_t *);
extern int	pthread_cond_timedwait(pthread_cond_t *, pthread_mutex_t *,
		    const struct timespec *);
extern int	pthread_rwlock_init(pthread_rwlock_t *, const pthread_rwlockattr_t *);
extern int	pthread_rwlock_destroy(pthread_rwlock_t *);
extern int	pthread_rwlock_rdlock(pthread_rwlock_t *);
extern int	pthread_rwlock_wrlock(pthread_rwlock_t *);
extern int	pthread_rwlock_unlock(pthread_rwlock_t *);
extern int	pthread_key_create(pthread_key_t *, void (*)(void *));
extern int	pthread_key_delete(pthread_key_t);
extern void	*pthread_getspecific(pthread_key_t);
extern int	pthread_setspecific(pthread_key_t, const void *);

/* dlfcn.h */
typedef struct {
	const char	*dli_fname;
	void		*dli_fbase;
	const char	*dli_sname;
	void		*dli_saddr;
} Dl_info;
#define RTLD_LAZY	1
#define RTLD_NOW	2
#define RTLD_LOCAL	4
#define RTLD_GLOBAL	8
#define RTLD_DEFAULT	((void *)-2)
extern void	*dlopen(const char *, int), *dlsym(void *, const char *);
extern int	dlclose(void *), dladdr(const void *, Dl_info *);
extern char	*dlerror(void);

/* mach/mach_time.h */
typedef struct { uint32_t numer, denom; } mach_timebase_info_data_t;
extern uint64_t	mach_absolute_time(void);
extern int	mach_timebase_info(mach_timebase_info_data_t *);

#ifdef __cplusplus
}

template <class T> static inline bool isnan(T x) { return __builtin_isnan(x); }
template <class T> static inline bool isinf(T x) { return __builtin_isinf(x); }
template <class T> static inline bool isfinite(T x) { return __builtin_isfinite(x); }
template <class T> static inline bool isnormal(T x) { return __builtin_isnormal(x); }
template <class T> static inline bool signbit(T x) { return __builtin_signbit(x); }
static inline float abs(float x) { return __builtin_fabsf(x); }
static inline double abs(double x) { return __builtin_fabs(x); }
#endif

#endif /* _PZLIBC_H_ */
