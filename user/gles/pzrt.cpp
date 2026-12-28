/*
 * PiZXNU: what our programs and libraries need and iOS 4.2.1's C library does
 * not have, and the little there is of a C++ library (include/c++).
 */
#include <new>
#include <ostream>

namespace std {
ostream cerr;
const nothrow_t nothrow = {};
}

void *
operator new(size_t size)
{
	void *p = malloc(size != 0 ? size : 1);

	if (p == nullptr)
		abort();
	return p;
}

void *operator new[](size_t size) { return operator new(size); }
void operator delete(void *p) noexcept { free(p); }
void operator delete[](void *p) noexcept { free(p); }
void operator delete(void *p, size_t) noexcept { free(p); }
void operator delete[](void *p, size_t) noexcept { free(p); }

extern "C" {

void
__cxa_pure_virtual(void)
{
	abort();
}

size_t
strnlen(const char *s, size_t most)
{
	size_t n = 0;

	while (n < most && s[n] != '\0')
		n++;
	return n;
}

char *
strndup(const char *s, size_t most)
{
	size_t n = strnlen(s, most);
	char *copy = (char *)malloc(n + 1);

	if (copy != nullptr) {
		memcpy(copy, s, n);
		copy[n] = '\0';
	}
	return copy;
}

int
clock_gettime(clockid_t clock, struct timespec *now)
{
	static mach_timebase_info_data_t scale;
	struct timeval tv;
	uint64_t t;

	if (clock == CLOCK_REALTIME) {
		gettimeofday(&tv, nullptr);
		now->tv_sec = tv.tv_sec;
		now->tv_nsec = tv.tv_usec * 1000;
		return 0;
	}
	if (scale.denom == 0)
		mach_timebase_info(&scale);
	t = mach_absolute_time();
	/* In two parts, so that nothing overflows. */
	t = t / scale.denom * scale.numer +
	    t % scale.denom * scale.numer / scale.denom;
	now->tv_sec = (time_t)(t / 1000000000u);
	now->tv_nsec = (long)(t % 1000000000u);
	return 0;
}

}
