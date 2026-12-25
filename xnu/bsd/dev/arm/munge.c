/*
 * Copyright (c) 2000 Apple Computer, Inc. All rights reserved.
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
 * PiZXNU: system call argument mungers for ARM.
 *
 * A program passes its arguments as consecutive 32-bit words; Darwin's armv6
 * ABI does not align 64-bit ones to an even register. The kernel's argument
 * structures have one 64-bit slot per argument, because user_addr_t and
 * user_size_t are 64 bits wide in this kernel. As on Intel, the words are
 * already at the start of the argument buffer, and are expanded in place from
 * the last argument to the first. The first parameter is not used.
 *
 *	w	32-bit word, zero-extended
 *	s	32-bit word, sign-extended (user_long_t)
 *	l	64-bit value in two words, low word first
 */

#include <stdint.h>
#include <sys/cdefs.h>

static inline __attribute__((always_inline)) void
munge(uint32_t *args, const char *types, unsigned int nargs)
{
	unsigned int word = 0, i;

	for (i = 0; i < nargs; i++)
		word += (types[i] == 'l') ? 2 : 1;
	while (nargs-- > 0) {
		uint32_t lo, hi;

		if (types[nargs] == 'l') {
			word -= 2;
			lo = args[word];
			hi = args[word + 1];
		} else {
			word--;
			lo = args[word];
			hi = (types[nargs] == 's') ?
			    (uint32_t)((int32_t)lo >> 31) : 0;
		}
		args[2 * nargs + 1] = hi;
		args[2 * nargs] = lo;
	}
}

#define MUNGE(types)							\
	void munge_##types(const void *, void *);			\
	void munge_##types(__unused const void *in, void *args)		\
	{								\
		munge(args, #types, sizeof(#types) - 1);		\
	}

MUNGE(w)
MUNGE(ww)
MUNGE(www)
MUNGE(wwww)
MUNGE(wwwww)
MUNGE(wwwwww)
MUNGE(wwwwwww)
MUNGE(wwwwwwww)
MUNGE(l)
MUNGE(lw)
MUNGE(lwww)
MUNGE(wl)
MUNGE(wlw)
MUNGE(wwwl)
MUNGE(wwwwl)
MUNGE(wwwwwl)
MUNGE(wwwlw)
MUNGE(wwwlww)
MUNGE(wwlwww)
MUNGE(wwwwlw)
MUNGE(wwwwwwll)
MUNGE(wwwwwwlw)
MUNGE(wsw)
MUNGE(wws)
MUNGE(wwwsw)
MUNGE(llllll)
