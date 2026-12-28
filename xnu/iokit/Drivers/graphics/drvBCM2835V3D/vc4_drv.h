/*
 * PiZXNU: what the checks taken from Linux need around them.
 *
 * vc4_validate.c, vc4_validate_shaders.c and vc4_render_cl.c decide whether a
 * job from a program may run on the 3D unit, and make the lists that do. They
 * keep Linux's names, so that they can be compared with the originals. The
 * structures vc4_exec_info, vc4_texture_sample_info and
 * vc4_validated_shader_info follow Mesa 20.3.5's
 * (src/gallium/drivers/vc4/kernel/vc4_drv.h), under this licence:
 *
 * Copyright (c) 2014 Broadcom
 *
 * Permission is hereby granted, free of charge, to any person obtaining a
 * copy of this software and associated documentation files (the "Software"),
 * to deal in the Software without restriction, including without limitation
 * the rights to use, copy, modify, merge, publish, distribute, sublicense,
 * and/or sell copies of the Software, and to permit persons to whom the
 * Software is furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice (including the next
 * paragraph) shall be included in all copies or substantial portions of the
 * Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
 * THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
 * FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS
 * IN THE SOFTWARE.
 */
#ifndef _VC4_DRV_H_
#define _VC4_DRV_H_

#include <stdint.h>
#include <sys/types.h>
#include <sys/errno.h>
#include "vc4_drm.h"

#ifdef __cplusplus
extern "C" {
#else
#include <string.h>
#include <stdbool.h>
#endif

typedef uint8_t		u8;
typedef uint16_t	u16;
typedef uint32_t	u32;
/* Commands are packed: their operands lie anywhere. */
typedef uint16_t	unaligned_u16 __attribute__((aligned(1)));
typedef uint32_t	unaligned_u32 __attribute__((aligned(1)));

struct drm_gem_object {
	size_t		size;
};

struct drm_gem_cma_object {
	struct drm_gem_object	base;
	uint32_t		paddr;		/* as the 3D unit sees it */
	void			*vaddr;		/* as the kernel does */
};

struct vc4_bo {
	struct drm_gem_cma_object	base;
	struct vc4_validated_shader_info *validated_shader;
};

struct vc4_shader_state {
	uint32_t	addr;
	uint32_t	max_index;	/* the highest vertex used with it */
};

/* A job on its way to the 3D unit. */
struct vc4_exec_info {
	struct drm_vc4_submit_cl	*args;
	struct drm_gem_cma_object	**bo;	/* the job's memory */
	uint32_t	bo_count;
	uint32_t	bo_index[2];		/* set by GEM_HANDLES */

	struct vc4_shader_state		*shader_state;
	uint32_t	shader_state_size;	/* announced */
	uint32_t	shader_state_count;	/* seen */

	bool		found_tile_binning_mode_config_packet;
	bool		found_start_tile_binning_packet;
	bool		found_increment_semaphore_packet;
	bool		found_flush;
	uint8_t		bin_tiles_x, bin_tiles_y;
	uint32_t	bin_memory, bin_memory_size;
	uint32_t	tile_alloc_offset;

	uint32_t	ct0ca, ct0ea;		/* the binning list */
	uint32_t	ct1ca, ct1ea;		/* the rendering list */

	/* _u: from the program; _v: checked; _p: the same for the 3D unit. */
	void		*bin_u;
	void		*shader_rec_u, *shader_rec_v;
	uint32_t	shader_rec_p, shader_rec_size;
	void		*uniforms_u, *uniforms_v;
	uint32_t	uniforms_p, uniforms_size;
};

/* Where among a shader's uniforms a texture's description is; or ~0. */
struct vc4_texture_sample_info {
	bool		is_direct;
	uint32_t	p_offset[4];
};

struct vc4_validated_shader_info {
	uint32_t	uniforms_size;
	uint32_t	uniforms_src_size;
	uint32_t	num_texture_samples;
	struct vc4_texture_sample_info	*texture_samples;
	uint32_t	num_uniform_addr_offsets;
	uint32_t	*uniform_addr_offsets;
	bool		is_threaded;
};

extern int	vc4_validate_bin_cl(void *validated, void *unvalidated,
		    struct vc4_exec_info *exec);
extern int	vc4_validate_shader_recs(struct vc4_exec_info *exec);
extern struct vc4_validated_shader_info *
		vc4_validate_shader(struct drm_gem_cma_object *shader_obj);
extern void	vc4_free_validated_shader(struct vc4_validated_shader_info *);
extern struct drm_gem_cma_object *
		vc4_use_bo(struct vc4_exec_info *exec, uint32_t hindex);
extern int	vc4_get_rcl(struct vc4_exec_info *exec);
extern bool	vc4_check_tex_size(struct vc4_exec_info *exec,
		    struct drm_gem_cma_object *fbo, uint32_t offset,
		    uint8_t tiling_format, uint32_t width, uint32_t height,
		    uint8_t cpp);

/* The driver's: memory for a job's rendering list, freed with the job. */
extern struct drm_gem_cma_object *
		vc4_job_memory(struct vc4_exec_info *exec, uint32_t size);
/* Zeroed memory that knows its size. */
extern void	*vc4_alloc(void *old, size_t size);
extern void	vc4_free(void *p);
extern int	vc4_debug;		/* boot argument v3ddebug=1 */

#ifdef __cplusplus
}
#else

extern int	printf(const char *format, ...);
extern void	(panic)(const char *format, ...);

#define to_vc4_bo(object)	((struct vc4_bo *)(object))
#define DRM_DEBUG(...)	do { if (vc4_debug) printf("V3D: " __VA_ARGS__); } while (0)
#define DRM_INFO	DRM_DEBUG
#define DRM_ERROR	DRM_DEBUG
#define BUG_ON(x)	do { if (x) (panic)("V3D: %s", #x); } while (0)

#define GFP_KERNEL	0
#define kcalloc(n, size, flags)		vc4_alloc(NULL, (n) * (size))
#define krealloc(p, size, flags)	vc4_alloc(p, size)
#define kfree		vc4_free

#define BIT(n)		(1u << (n))
#define ARRAY_SIZE(a)	(sizeof(a) / sizeof((a)[0]))
#undef max
#define max(a, b)	((a) > (b) ? (a) : (b))
#undef roundup
#define roundup(x, y)	((((x) + ((y) - 1)) / (y)) * (y))
#define round_up	roundup
#define DIV_ROUND_UP(x, y)	(((x) + (y) - 1) / (y))

#define BITS_PER_LONG	(8 * sizeof(unsigned long))
#define BITS_TO_LONGS(n)	DIV_ROUND_UP(n, BITS_PER_LONG)
#undef set_bit
#define set_bit(n, map)	\
	((map)[(n) / BITS_PER_LONG] |= 1ul << ((n) % BITS_PER_LONG))
#define test_bit(n, map) \
	(((map)[(n) / BITS_PER_LONG] >> ((n) % BITS_PER_LONG) & 1) != 0)

#define VC4_MASK(high, low) \
	((uint32_t)(((1ull << ((high) - (low) + 1)) - 1) << (low)))
#define VC4_SET_FIELD(value, field) \
	(((uint32_t)(value) << field ## _SHIFT) & field ## _MASK)
#define VC4_GET_FIELD(word, field) \
	(((word) & field ## _MASK) >> field ## _SHIFT)

#endif /* !__cplusplus */
#endif /* _VC4_DRV_H_ */
