/* PiZXNU: may be included again with another NDEBUG. */
#include "pzlibc.h"
#undef assert
#ifdef NDEBUG
#define assert(e)	((void)0)
#else
#define assert(e)	((e) ? (void)0 : \
			    __assert_rtn(__func__, __FILE__, __LINE__, #e))
#endif
#if !defined(__cplusplus) && !defined(static_assert)
#define static_assert	_Static_assert
#endif
