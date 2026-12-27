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
 * PiZXNU: self-test for osfmk/arm/compiler_rt.c and osfmk/arm/string.c.
 * Linked only into the early kernel, which runs it at boot; `make test`
 * checks the result on QEMU.
 *
 * The division results are compared against values computed out of tree:
 * the test must not validate the runtime with itself.
 */

#include <stdint.h>
#include <stddef.h>

extern uint32_t __udivsi3(uint32_t, uint32_t);
extern uint32_t __umodsi3(uint32_t, uint32_t);
extern int32_t  __divsi3(int32_t, int32_t);
extern int32_t  __modsi3(int32_t, int32_t);
extern uint64_t __udivdi3(uint64_t, uint64_t);
extern uint64_t __umoddi3(uint64_t, uint64_t);
extern int64_t  __divdi3(int64_t, int64_t);
extern int64_t  __moddi3(int64_t, int64_t);
extern int      __cxa_atexit(void (*)(void *), void *, void *);

/* No libc <string.h> here: the early kernel is built without system headers. */
extern void    *memcpy(void *, const void *, size_t);
extern void    *memmove(void *, const void *, size_t);
extern void    *memset(void *, int, size_t);
extern int      memcmp(const void *, const void *, size_t);
extern int      bcmp(const void *, const void *, size_t);
extern void     bcopy(const void *, void *, size_t);
extern void     ovbcopy(const void *, void *, size_t);
extern void     bzero(void *, size_t);
extern size_t   strlen(const char *);
extern uint16_t _OSSwapInt16(uint16_t);
extern uint32_t _OSSwapInt32(uint32_t);

int arm_crt_selftest(unsigned int *failed);

static unsigned int checks;

static void
check(int cond, unsigned int *failed)
{
	checks++;
	if (!cond && *failed == 0)
		*failed = checks;
}

#define CHECK(c)	check((c) != 0, failed)

static volatile uint32_t v32a, v32b;
static volatile uint64_t v64a, v64b;
static volatile int32_t vs32a, vs32b;
static volatile int64_t vs64a, vs64b;

static void dummy_dtor(void *p) { (void)p; }

int
arm_crt_selftest(unsigned int *failed)
{
	unsigned char buf[64], buf2[64];
	const char *msg = "PiZXNU ARMv6";
	size_t len = strlen(msg) + 1;

	checks = 0;

	/* ---- 32-bit unsigned divide and remainder ---- */
	v32a = 100; v32b = 7;
	CHECK(__udivsi3(v32a, v32b) == 14 && __umodsi3(v32a, v32b) == 2);
	v32a = 0xFFFFFFFFu; v32b = 2;
	CHECK(__udivsi3(v32a, v32b) == 0x7FFFFFFFu && __umodsi3(v32a, v32b) == 1);
	v32a = 0xFFFFFFFFu; v32b = 0xFFFFFFFFu;
	CHECK(__udivsi3(v32a, v32b) == 1 && __umodsi3(v32a, v32b) == 0);
	v32a = 0x80000000u; v32b = 3;
	CHECK(__udivsi3(v32a, v32b) == 0x2AAAAAAAu && __umodsi3(v32a, v32b) == 2);
	v32a = 1000000000u; v32b = 1000;
	CHECK(__udivsi3(v32a, v32b) == 1000000 && __umodsi3(v32a, v32b) == 0);
	v32a = 0xFFFFFFFFu; v32b = 0xFFFFFFFEu;
	CHECK(__udivsi3(v32a, v32b) == 1 && __umodsi3(v32a, v32b) == 1);
	v32a = 0xFFFFFFFEu; v32b = 0x80000000u;
	CHECK(__udivsi3(v32a, v32b) == 1 && __umodsi3(v32a, v32b) == 0x7FFFFFFEu);
	v32a = 0; v32b = 5;
	CHECK(__udivsi3(v32a, v32b) == 0 && __umodsi3(v32a, v32b) == 0);
	v32a = 123456789u; v32b = 1000;
	CHECK(__udivsi3(v32a, v32b) == 123456 && __umodsi3(v32a, v32b) == 789);
	/* the operators must reach the same routines */
	v32a = 999999937u; v32b = 1000003u;
	CHECK(v32a / v32b == 999 && v32a % v32b == 996940);

	/* ---- 32-bit signed ----- */
	vs32a = 100; vs32b = -7;
	CHECK(__divsi3(vs32a, vs32b) == -14 && __modsi3(vs32a, vs32b) == 2);
	vs32a = -100; vs32b = 7;
	CHECK(__divsi3(vs32a, vs32b) == -14 && __modsi3(vs32a, vs32b) == -2);
	vs32a = -100; vs32b = -7;
	CHECK(__divsi3(vs32a, vs32b) == 14 && __modsi3(vs32a, vs32b) == -2);
	vs32a = (int32_t)0x80000000; vs32b = 2;
	CHECK(__divsi3(vs32a, vs32b) == -1073741824 && __modsi3(vs32a, vs32b) == 0);
	vs32a = (int32_t)0x80000000; vs32b = 3;
	CHECK(__divsi3(vs32a, vs32b) == -715827882 && __modsi3(vs32a, vs32b) == -2);
	vs32a = 0x7FFFFFFF; vs32b = -1;
	CHECK(__divsi3(vs32a, vs32b) == -2147483647 && __modsi3(vs32a, vs32b) == 0);
	vs32a = 0; vs32b = -5;
	CHECK(__divsi3(vs32a, vs32b) == 0 && __modsi3(vs32a, vs32b) == 0);
	vs32a = -12345; vs32b = 67;
	CHECK(__divsi3(vs32a, vs32b) == -184 && __modsi3(vs32a, vs32b) == -17);
	vs32a = 12345; vs32b = -67;
	CHECK(__divsi3(vs32a, vs32b) == -184 && __modsi3(vs32a, vs32b) == 17);

	/* ---- 64-bit unsigned ---- */
	v64a = 1000000000000ULL; v64b = 1000000;
	CHECK(__udivdi3(v64a, v64b) == 1000000 && __umoddi3(v64a, v64b) == 0);
	v64a = 0xFFFFFFFFFFFFFFFFULL; v64b = 1000000;
	CHECK(__udivdi3(v64a, v64b) == 18446744073709ULL &&
	    __umoddi3(v64a, v64b) == 551615);
	v64a = 0xFFFFFFFFFFFFFFFFULL; v64b = 0x8000000000000001ULL;
	CHECK(__udivdi3(v64a, v64b) == 1 &&
	    __umoddi3(v64a, v64b) == 0x7FFFFFFFFFFFFFFEULL);
	v64a = 0x8000000000000001ULL; v64b = 0xFFFFFFFFFFFFFFFFULL;
	CHECK(__udivdi3(v64a, v64b) == 0 &&
	    __umoddi3(v64a, v64b) == 0x8000000000000001ULL);
	v64a = 0xFFFFFFFFFFFFFFFFULL; v64b = 0xFFFFFFFFULL;
	CHECK(__udivdi3(v64a, v64b) == 0x100000001ULL && __umoddi3(v64a, v64b) == 0);
	v64a = 0x123456789ABCDEF0ULL; v64b = 0x10000;
	CHECK(__udivdi3(v64a, v64b) == 0x123456789ABCULL &&
	    __umoddi3(v64a, v64b) == 0xDEF0);
	v64a = 0; v64b = 1;
	CHECK(__udivdi3(v64a, v64b) == 0 && __umoddi3(v64a, v64b) == 0);
	v64a = 0x8000000000000000ULL; v64b = 0x8000000000000000ULL;
	CHECK(__udivdi3(v64a, v64b) == 1 && __umoddi3(v64a, v64b) == 0);
	v64a = 0xFFFFFFF000000001ULL; v64b = 0x100000000ULL;
	CHECK(v64a / v64b == 0xFFFFFFF0ULL && v64a % v64b == 1);

	/* ---- 64-bit signed ---- */
	vs64a = -1000000000000LL; vs64b = 1000000;
	CHECK(__divdi3(vs64a, vs64b) == -1000000 && __moddi3(vs64a, vs64b) == 0);
	vs64a = 1234567890123LL; vs64b = -1000000;
	CHECK(__divdi3(vs64a, vs64b) == -1234567 && __moddi3(vs64a, vs64b) == 890123);
	vs64a = (int64_t)0x8000000000000000ULL; vs64b = 2;
	CHECK(__divdi3(vs64a, vs64b) == -4611686018427387904LL &&
	    __moddi3(vs64a, vs64b) == 0);
	vs64a = (int64_t)0x8000000000000000ULL; vs64b = 3;
	CHECK(__divdi3(vs64a, vs64b) == -3074457345618258602LL &&
	    __moddi3(vs64a, vs64b) == -2);
	vs64a = 0x7FFFFFFFFFFFFFFFLL; vs64b = -1;
	CHECK(__divdi3(vs64a, vs64b) == -9223372036854775807LL &&
	    __moddi3(vs64a, vs64b) == 0);
	vs64a = 1234567890123456789LL; vs64b = 1000000007LL;
	CHECK(__divdi3(vs64a, vs64b) == 1234567881LL &&
	    __moddi3(vs64a, vs64b) == 481481622);
	vs64a = -1234567890123456789LL; vs64b = -1000000007LL;
	CHECK(__divdi3(vs64a, vs64b) == 1234567881LL &&
	    __moddi3(vs64a, vs64b) == -481481622);

	/* ---- string and memory routines ---- */
	memset(buf, 'x', sizeof(buf));
	CHECK(buf[0] == 'x' && buf[sizeof(buf) - 1] == 'x');
	memset(buf, 0, sizeof(buf));
	CHECK(buf[0] == 0 && buf[sizeof(buf) - 1] == 0);
	memcpy(buf, msg, len);
	CHECK(strlen((const char *)buf) == len - 1 && memcmp(buf, msg, len) == 0);
	CHECK(memcmp(buf, "PiZXNU", 6) == 0 && memcmp(buf, "PiZXNV", 6) != 0);
	CHECK(bcmp(buf, msg, len) == 0 && bcmp(buf, "PiZXNU", 6) == 0);
	{
		unsigned char *d = buf + 1;	/* deliberately unaligned */
		const char *s = msg;
		size_t n = len;

		memcpy(d, s, n);
		CHECK(memcmp(d, s, n) == 0);
	}
	/* memmove with overlap in both directions */
	memcpy(buf, "0123456789", 11);
	memmove(buf + 2, buf, 8);
	CHECK(memcmp(buf, "0101234567", 10) == 0);
	memcpy(buf, "0123456789", 11);
	memmove(buf, buf + 2, 8);
	CHECK(memcmp(buf, "2345678989", 10) == 0);
	memcpy(buf, "0123456789", 11);
	ovbcopy(buf, buf + 2, 8);
	CHECK(memcmp(buf, "0101234567", 10) == 0);
	memcpy(buf, "0123456789", 11);
	bcopy(buf + 2, buf, 8);
	CHECK(memcmp(buf, "2345678989", 10) == 0);
	memcpy(buf, "0123456789", 11);
	memset(buf, 0x5a, 10);
	CHECK(buf[0] == 0x5a && buf[9] == 0x5a && buf[10] == '\0');
	memset(buf, 0, 4);
	CHECK(buf[0] == 0 && buf[3] == 0 && buf[4] == 0x5a);
	{
		/* Every small move: sizes, alignments, overlaps each way. */
		static unsigned char mem[96];
		int bad = 0;
		unsigned int from, to, n, i;

		for (from = 0; from < 24; from++)
			for (to = 0; to < 24; to++)
				for (n = 0; n <= 64; n += (n < 24) ? 1 : 5) {
					for (i = 0; i < sizeof(mem); i++)
						mem[i] = (unsigned char)i;
					if (n & 1)
						bcopy(mem + from, mem + to, n);
					else
						memmove(mem + to, mem + from, n);
					for (i = 0; i < sizeof(mem); i++)
						bad += mem[i] != ((i >= to && i < to + n) ?
						    i - to + from : i);
					memset(mem + to, 0xa5, n);
					for (i = 0; i < sizeof(mem); i++)
						bad += (mem[i] == 0xa5) != (i >= to && i < to + n);
				}
		CHECK(bad == 0);
	}
	{
		/* Larger ones, which go by cache lines. */
		static unsigned char mem[448];
		int bad = 0;
		unsigned int from, to, n, i;

#define MARK(i)	((unsigned char)((i) * 7 + ((i) >> 8)))
		for (from = 0; from < 72; from += (from < 8) ? 1 : 4)
			for (to = 0; to < 72; to += (to < 8) ? 1 : 4)
				for (n = 92; n <= 330; n += (n < 136) ? 1 : 31) {
					for (i = 0; i < sizeof(mem); i++)
						mem[i] = MARK(i);
					memmove(mem + to, mem + from, n);
					for (i = 0; i < sizeof(mem); i++)
						bad += mem[i] != ((i >= to && i < to + n) ?
						    MARK(i - to + from) : MARK(i));
				}
		for (to = 0; to < 40; to++)
			for (n = 92; n <= 330; n++) {
				for (i = 0; i < sizeof(mem); i++)
					mem[i] = 1;
				memset(mem + to, 0xa5, n);
				for (i = 0; i < sizeof(mem); i++)
					bad += (mem[i] == 0xa5) != (i >= to && i < to + n);
			}
#undef MARK
		CHECK(bad == 0);
	}
	bcopy(msg, buf2, len);
	CHECK(memcmp(buf2, msg, len) == 0);
	CHECK(_OSSwapInt16(0x1234) == 0x3412);
	CHECK(_OSSwapInt32(0x12345678u) == 0x78563412u);
	CHECK(__cxa_atexit(dummy_dtor, 0, 0) == 0);

	return (int)checks;
}
