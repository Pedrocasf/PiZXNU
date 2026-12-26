/*
 * PiZXNU: atomic operations on more than 32 bits, which clang leaves to these
 * functions. The ARM1176 has instructions for 64 bits (ldrexd), but they want
 * an address that 8 divides, and iOS's ARMv6 rules promise only 4. So there is
 * a lock. All such accesses to a variable come through here.
 */
#include <pzlibc.h>
#include <stdbool.h>

#define NAME(name)	__asm__("_" name)

static volatile int locked;

static void
take(void)
{
	while (__sync_lock_test_and_set(&locked, 1))
		sched_yield();
	__sync_synchronize();
}

static void
give(void)
{
	__sync_synchronize();
	__sync_lock_release(&locked);
}

void pz_load(size_t, const void *, void *, int) NAME("__atomic_load");
void
pz_load(size_t size, const void *p, void *result, int order)
{
	(void)order;
	take();
	memcpy(result, p, size);
	give();
}

void pz_store(size_t, void *, const void *, int) NAME("__atomic_store");
void
pz_store(size_t size, void *p, const void *value, int order)
{
	(void)order;
	take();
	memcpy(p, value, size);
	give();
}

void pz_exchange(size_t, void *, const void *, void *, int)
    NAME("__atomic_exchange");
void
pz_exchange(size_t size, void *p, const void *value, void *result, int order)
{
	(void)order;
	take();
	memcpy(result, p, size);
	memcpy(p, value, size);
	give();
}

bool pz_compare(size_t, void *, void *, const void *, int, int)
    NAME("__atomic_compare_exchange");
bool
pz_compare(size_t size, void *p, void *expected, const void *value, int order,
    int failure)
{
	bool same;

	(void)order;
	(void)failure;
	take();
	same = memcmp(p, expected, size) == 0;
	if (same)
		memcpy(p, value, size);
	else
		memcpy(expected, p, size);
	give();
	return same;
}

#define CHANGE(function, name, result, expression)			\
uint64_t function(volatile void *, uint64_t, int) NAME(name);		\
uint64_t								\
function(volatile void *p, uint64_t v, int order)			\
{									\
	uint64_t old, new;						\
									\
	(void)order;							\
	take();								\
	memcpy(&old, (const void *)p, 8);				\
	new = expression;						\
	memcpy((void *)p, &new, 8);					\
	give();								\
	return result;							\
}

CHANGE(pz_add, "__atomic_fetch_add_8", old, old + v)
CHANGE(pz_sub, "__atomic_fetch_sub_8", old, old - v)
CHANGE(pz_and, "__atomic_fetch_and_8", old, old & v)
CHANGE(pz_or, "__atomic_fetch_or_8", old, old | v)
CHANGE(pz_sync_add, "__sync_add_and_fetch_8", new, old + v)
CHANGE(pz_sync_sub, "__sync_sub_and_fetch_8", new, old - v)
