/*
 * PiZXNU: tests the checks that stand between programs and the 3D unit
 * (vc4_validate.c, vc4_validate_shaders.c, vc4_render_cl.c), on the PC, under
 * the compiler's memory checker: a good job, bad ones, and many good ones with
 * random damage. boot/test-v3d-checks.sh builds and runs it.
 *
 * Whatever is let through, every address in it must lie in the job's memory.
 */
#include <stdio.h>
#include <stdlib.h>
#include "v3d_jobs.h"
#include <stdbool.h>
#include "vc4_drv.h"

int		vc4_debug = 0;
static int	failures;

void *
vc4_alloc(void *old, size_t size)
{
	void *p = calloc(1, size + 16);
	size_t kept = 0;

	*(size_t *)p = size;
	if (old != NULL) {
		kept = ((size_t *)old)[-2];
		memcpy((char *)p + 16, old, kept < size ? kept : size);
		free((char *)old - 16);
	}
	return (char *)p + 16;
}

void
vc4_free(void *p)
{
	if (p != NULL)
		free((char *)p - 16);
}

void
(panic)(const char *format, ...)
{
	printf("panic: %s\n", format);
	abort();
}

#define PICTURE_BYTES	(JOB_WIDTH * JOB_HEIGHT * 4)
#define BIN_MEMORY	0x50000000u
#define BIN_SIZE	(512u << 10)
#define LISTS		0x51000000u
#define RENDERING	0x52000000u

static struct vc4_bo	bos[BO_COUNT];
static struct drm_gem_cma_object *list[BO_COUNT];
static struct vc4_bo	rendering;

struct drm_gem_cma_object *
vc4_job_memory(struct vc4_exec_info *exec, uint32_t size)
{
	(void)exec;
	rendering.base.base.size = size;
	rendering.base.paddr = RENDERING;
	rendering.base.vaddr = calloc(1, size);
	return &rendering.base;
}

static bool
shader(int n, const uint32_t *code, uint32_t size)
{
	struct vc4_bo *bo = &bos[n];

	vc4_free_validated_shader(bo->validated_shader);
	free(bo->base.vaddr);
	bo->base.base.size = (size + 4095) & ~4095u;
	bo->base.vaddr = calloc(1, bo->base.base.size);
	memcpy(bo->base.vaddr, code, size);
	bo->validated_shader = vc4_validate_shader(&bo->base);
	return bo->validated_shader != NULL;
}

static uint32_t
get32(const uint8_t *p)
{
	return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
}

static bool
inside(uint32_t address, uint32_t size, const struct vc4_bo *bo)
{
	return address >= bo->base.paddr && size <= bo->base.base.size &&
	    address - bo->base.paddr <= bo->base.base.size - size;
}

/* Look at what would run: 0 if all is well. */
static int
outside(struct vc4_exec_info *exec, uint8_t *lists, uint32_t size)
{
	const uint8_t *r = rendering.base.vaddr;
	const uint8_t *end = r + (exec->ct1ea - exec->ct1ca);
	const uint8_t *v = lists, *vend = lists + (exec->ct0ea - exec->ct0ca);
	uint32_t w = 0, h = 0, cpp = 0, at = 0, n, i;
	static const uint8_t length[256] = { [0] = 1, [1] = 1, [4] = 1, [6] = 1,
		[7] = 1, [32] = 14, [33] = 10, [56] = 2, [64] = 5, [96] = 4,
		[97] = 5, [98] = 5, [99] = 5, [100] = 3, [101] = 5, [102] = 9,
		[103] = 5, [105] = 9, [106] = 9, [112] = 16 };

	for (; v < vend && *v != 0; v += length[*v]) {
		if (length[*v] == 0)
			return 1;
		if (*v == 32 && !inside(get32(v + 6),
		    get32(v + 2) * (v[1] >> 4 ? 2 : 1), &bos[BO_VERTICES]) &&
		    !inside(get32(v + 6), get32(v + 2) * (v[1] >> 4 ? 2 : 1),
		    &bos[BO_PICTURE]))
			return 2;
		if (*v == 112 && (get32(v + 1) < BIN_MEMORY ||
		    get32(v + 1) + get32(v + 5) != BIN_MEMORY + BIN_SIZE ||
		    get32(v + 9) != BIN_MEMORY ||
		    get32(v + 9) + 48u * v[13] * v[14] > get32(v + 1) ||
		    32u * v[13] * v[14] > get32(v + 5)))
			return 3;
		if (*v == 64) {
			const uint8_t *rec;

			at = (get32(v + 1) & ~15u) - LISTS;
			n = get32(v + 1) & 7 ? get32(v + 1) & 7 : 8;
			if (at + 36 + n * 8 > size)
				return 4;
			rec = lists + at;
			for (i = 4; i <= 28; i += 12) {
				if (get32(rec + i) != bos[BO_PIXEL].base.paddr &&
				    get32(rec + i) != bos[BO_VERTEX].base.paddr &&
				    get32(rec + i) !=
				    bos[BO_COORDINATE].base.paddr)
					return 5;
				if (get32(rec + i + 4) - LISTS > size)
					return 6;
			}
		}
	}
	for (; r < end; ) {
		switch (*r) {
		case 8:
			r += 1;
			break;
		case 17:
			if (get32(r + 1) < BIN_MEMORY || get32(r + 1) >
			    BIN_MEMORY + BIN_SIZE - 32)
				return 7;
			r += 5;
			break;
		case 24:
		case 25:
			r += 1;
			break;
		case 26:
		case 27:
			r += 5;
			break;
		case 28:
		case 29:
			r += 7;
			break;
		case 113:
			w = r[5] | r[6] << 8;
			h = r[7] | r[8] << 8;
			cpp = (r[9] >> 2 & 3) == 1 ? 4 : 2;
			if (get32(r + 1) != 0 &&
			    !inside(get32(r + 1), w * h * cpp, &bos[BO_PICTURE]) &&
			    !inside(get32(r + 1), w * h * cpp, &bos[BO_VERTICES]))
				return 8;
			r += 11;
			break;
		case 114:
			r += 14;
			break;
		case 115:
			if (w != 0 && (r[1] * 32u >= w || r[2] * 32u >= h))
				return 9;
			r += 3;
			break;
		default:
			return 10;
		}
	}
	return 0;
}

/* The kernel's prepare(), without what is only there in the kernel. */
static bool
accepted(struct job *j)
{
	struct vc4_exec_info exec;
	uint32_t records, uniforms, size, count = j->args.shader_rec_count;
	uint8_t *copy, *lists;
	bool ok = true;
	int bad;

	memset(&exec, 0, sizeof(exec));
	exec.args = &j->args;
	exec.bo = list;
	exec.bo_count = BO_COUNT;
	if (j->args.bin_cl_size > sizeof(j->commands) ||
	    j->args.shader_rec_size > sizeof(j->record) ||
	    j->args.uniforms_size > sizeof(j->uniforms) || count > 65536)
		return false;
	records = (j->args.bin_cl_size + 15) & ~15u;
	uniforms = records + ((j->args.shader_rec_size + 15) & ~15u);
	size = uniforms + ((j->args.uniforms_size + 15) & ~15u);
	copy = calloc(1, size + count * sizeof(struct vc4_shader_state));
	lists = calloc(1, size);
	rendering.base.vaddr = NULL;
	if (j->args.bin_cl_size != 0) {
		memcpy(copy, j->commands, j->args.bin_cl_size);
		memcpy(copy + records, j->record, j->args.shader_rec_size);
		memcpy(copy + uniforms, j->uniforms, j->args.uniforms_size);
		exec.bin_u = copy;
		exec.shader_rec_u = copy + records;
		exec.shader_rec_v = lists + records;
		exec.shader_rec_p = LISTS + records;
		exec.shader_rec_size = j->args.shader_rec_size;
		exec.uniforms_u = copy + uniforms;
		exec.uniforms_v = lists + uniforms;
		exec.uniforms_p = LISTS + uniforms;
		exec.uniforms_size = j->args.uniforms_size;
		exec.shader_state = (struct vc4_shader_state *)(copy + size);
		exec.shader_state_size = count;
		exec.bin_memory = BIN_MEMORY;
		exec.bin_memory_size = BIN_SIZE;
		exec.ct0ca = LISTS;
		ok = vc4_validate_bin_cl(lists, copy, &exec) == 0 &&
		    vc4_validate_shader_recs(&exec) == 0;
	}
	ok = ok && vc4_get_rcl(&exec) == 0;
	if (ok && (bad = outside(&exec, lists, size)) != 0) {
		printf("FAIL  a job with an address outside was let through "
		    "(%d)\n", bad);
		failures++;
	}
	free(rendering.base.vaddr);
	free(copy);
	free(lists);
	return ok;
}

static void
check(bool ok, const char *what)
{
	printf("%s  [v3d-checks] %s\n", ok ? "ok  " : "FAIL", what);
	failures += !ok;
}

int
main(int argc, char **argv)
{
	uint32_t rounds = argc > 1 ? (uint32_t)atoi(argv[1]) : 400000;
	uint32_t code[64], i, n, k, let_through = 0, shaders = 0;
	struct job good, j;

	setvbuf(stdout, NULL, _IOLBF, 0);
	for (i = 0; i < BO_COUNT; i++) {
		bos[i].base.paddr = 0x40000000u + i * 0x1000000u;
		list[i] = &bos[i].base;
	}
	bos[BO_PICTURE].base.base.size = PICTURE_BYTES;
	bos[BO_VERTICES].base.base.size = 4096;
#define SHADER(n, code)	shader(n, code, sizeof(code))
	check(SHADER(BO_PIXEL, pixel_shader) &&
	    SHADER(BO_VERTEX, vertex_shader) &&
	    SHADER(BO_COORDINATE, coordinate_shader), "good shaders pass");
	job_triangle(&good, 0);
	check(accepted(&good), "a good job passes");
	job_triangle(&j, 3);
	check(accepted(&j), "a good job with indices passes");
	job_repeat(&j, 25);
	check(accepted(&j), "25 drawings in a job pass");

#define REFUSED(what, change) do {	\
		j = good;		\
		change;			\
		check(!accepted(&j), "refused: " what);	\
	} while (0)
	REFUSED("the shader record without checks (NV)",
	    j.commands[j.at_shader] = 65);
	REFUSED("more vertices than there are", j.commands[j.at_draw + 2] = 200);
	REFUSED("a picture larger than its memory", j.args.height = 512);
	REFUSED("a picture that begins too late",
	    j.args.color_write.offset = 16);
	REFUSED("tiles outside of the picture", j.args.max_x_tile = 5);
	REFUSED("tiles the binner has not made", j.commands[j.at_tiles] = 4);
	REFUSED("more tiles than fit", (j.commands[j.at_tiles] = 255,
	    j.commands[j.at_tiles + 1] = 255));
	REFUSED("memory number 5 of 5", j.record[0] = BO_COUNT);
	REFUSED("data as a shader", j.record[0] = BO_VERTICES);
	REFUSED("a shader as a picture",
	    j.args.color_write.hindex = BO_PIXEL);
	REFUSED("a shader as vertices", j.record[3] = BO_PIXEL);
	REFUSED("a shader from its middle", j.record[4 + 1] = 8);
	REFUSED("no end of the list", j.args.bin_cl_size -= 1);
	REFUSED("two shader records where one was announced",
	    (memmove(j.commands + j.at_shader + 5, j.commands + j.at_shader,
	    j.args.bin_cl_size - j.at_shader), j.args.bin_cl_size += 5));
	check(!shader(BO_PIXEL, dma_shader, sizeof(dma_shader)),
	    "refused: a shader that starts a DMA");
	check(!shader(BO_PIXEL, pixel_shader, sizeof(pixel_shader) - 24),
	    "refused: a shader without an end");
	check(SHADER(BO_PIXEL, endless_shader), "an endless shader passes");
	j = good;
	check(!accepted(&j), "refused: a shader without its uniforms");
	j.args.uniforms_size = 4;
	check(accepted(&j), "an endless job passes, for the kernel to stop");
	/* Each shader takes its own share of the uniforms. */
	(void)SHADER(BO_VERTEX, endless_shader);
	check(!accepted(&j), "refused: uniforms for one shader of two");

	/* Damage. */
	srandom(1);
	(void)SHADER(BO_VERTEX, vertex_shader);
	(void)SHADER(BO_PIXEL, pixel_shader);
	for (i = 0; i < rounds; i++) {
		if (random() & 1)
			job_triangle(&j, 3);
		else
			j = good;
		for (n = random() % 3 + 1; n > 0; n--) {
			k = random() % 100;
			if (k < 50)
				j.commands[random() % good.args.bin_cl_size] =
				    random();
			else if (k < 75)
				((uint8_t *)j.record)[random() %
				    sizeof(j.record)] = random() %
				    (random() & 1 ? 8 : 256);
			else
				((uint8_t *)&j.args)[32 + random() %
				    (sizeof(j.args) - 32)] = random() %
				    (random() & 1 ? 8 : 256);
		}
		let_through += accepted(&j);
	}
	for (i = 0; i < rounds; i++) {
		static const struct { const uint32_t *code; uint32_t size; }
		    from[] = {
			{ pixel_shader, sizeof(pixel_shader) },
			{ vertex_shader, sizeof(vertex_shader) },
			{ endless_shader, sizeof(endless_shader) },
		};
		k = random() % 3;
		memcpy(code, from[k].code, from[k].size);
		for (n = random() % 4 + 1; n > 0; n--)
			code[random() % (from[k].size / 4)] ^= 1u <<
			    (random() % 32);
		shaders += shader(BO_PIXEL, code, from[k].size);
	}
	printf("%s  [v3d-checks] %u damaged jobs (%u harmless) and %u shaders "
	    "(%u harmless)\n", failures ? "FAIL" : "ok  ", rounds, let_through,
	    rounds, shaders);
	return failures != 0;
}
