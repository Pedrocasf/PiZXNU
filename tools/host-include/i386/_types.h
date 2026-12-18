/* Host shim: just the Darwin typedefs that xnu's <mach/*.h> need, so that
 * MIG can be built against them on a glibc host without clashing with glibc. */
#ifndef PIZXNU_HOST_I386__TYPES_H
#define PIZXNU_HOST_I386__TYPES_H
typedef unsigned int __darwin_natural_t;
typedef long __darwin_intptr_t;
#endif
