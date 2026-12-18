/* Force-included when building xnu host tools (config, kextsymboltool,
 * setsegname) on Linux/glibc. */
#ifndef PIZXNU_LINUX_COMPAT_H
#define PIZXNU_LINUX_COMPAT_H
#include <sys/types.h>
#include <sys/sysmacros.h>   /* major/minor/makedev */
#include <stdbool.h>
#include <sys/param.h>
#undef HZ                    /* clashes with config's HZ token */
#ifndef __unused
#define __unused __attribute__((unused))
#endif
#endif
