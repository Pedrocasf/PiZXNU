/*
 * PiZXNU: jobs for the 3D unit, for its tests: systest.c runs them on a real
 * Pi, v3dcheck.c gives them to the kernel's checks on the PC.
 *
 * The shaders were written for these tests and encoded with Mesa's functions
 * (vc4_qpu.h).
 */
#ifndef _V3D_JOBS_H_
#define _V3D_JOBS_H_

#include <stdint.h>
#include "vc4_drm.h"

/* Colour = three varyings; opaque. */
static const uint32_t pixel_shader[] = {
	0x203e3037, 0x100049e0, 0x213e3177, 0x10024821,
	0x213e3377, 0x10024862, 0xff000000, 0xe00248e7,
	0x819e7540, 0x116248a3, 0x809e7009, 0x115049e3,
	0x809e7012, 0x114049e3, 0x159e76c0, 0x30020ba7,
	0x009e7000, 0x100009e7, 0x009e7000, 0x500009e7,
};

/* Reads ten words of a vertex; hands on the last six. */
static const uint32_t vertex_shader[] = {
	0x00a01a00, 0xe0024c67, 0x00001a00, 0xe0025c67,
	0x009e7000, 0x100009e7, 0x009e7000, 0x100009e7,
	0x009e7000, 0x100009e7, 0x15c27d80, 0x100203e7,
	0x15c27d80, 0x100203e7, 0x15c27d80, 0x100203e7,
	0x15c27d80, 0x100203e7, 0x15c27d80, 0x10020127,
	0x15c27d80, 0x10020167, 0x15c27d80, 0x100201a7,
	0x15c27d80, 0x100201e7, 0x15c27d80, 0x10020227,
	0x15c27d80, 0x10020267, 0x009e7000, 0x100009e7,
	0x15127d80, 0x10020c27, 0x15167d80, 0x10020c27,
	0x151a7d80, 0x10020c27, 0x151e7d80, 0x10020c27,
	0x15227d80, 0x10020c27, 0x15267d80, 0x10020c27,
	0x009e7000, 0x300009e7, 0x009e7000, 0x100009e7,
	0x009e7000, 0x100009e7,
};

/* Reads ten words of a vertex; hands on the first seven. */
static const uint32_t coordinate_shader[] = {
	0x00a01a00, 0xe0024c67, 0x00001a00, 0xe0025c67,
	0x009e7000, 0x100009e7, 0x009e7000, 0x100009e7,
	0x009e7000, 0x100009e7, 0x15c27d80, 0x10020027,
	0x15c27d80, 0x10020067, 0x15c27d80, 0x100200a7,
	0x15c27d80, 0x100200e7, 0x15c27d80, 0x10020127,
	0x15c27d80, 0x10020167, 0x15c27d80, 0x100201a7,
	0x15c27d80, 0x100203e7, 0x15c27d80, 0x100203e7,
	0x15c27d80, 0x100203e7, 0x009e7000, 0x100009e7,
	0x15027d80, 0x10020c27, 0x15067d80, 0x10020c27,
	0x150a7d80, 0x10020c27, 0x150e7d80, 0x10020c27,
	0x15127d80, 0x10020c27, 0x15167d80, 0x10020c27,
	0x151a7d80, 0x10020c27, 0x009e7000, 0x300009e7,
	0x009e7000, 0x100009e7, 0x009e7000, 0x100009e7,
};

/* A pixel shader that jumps to the same instruction for ever. */
static const uint32_t endless_shader[] = {
	0x009e7000, 0x100009e7, 0x009e7000, 0x100009e7,
	0x009e7000, 0x100009e7, 0xffffffe0, 0xf0f809e7,
	0x009e7000, 0x100009e7, 0x009e7000, 0x100009e7,
	0x009e7000, 0x100009e7, 0xffffffff, 0xe0024ba7,
	0x009e7000, 0x300009e7, 0x009e7000, 0x100009e7,
	0x009e7000, 0x500009e7,
};

/* A pixel shader that would read memory by DMA: must be refused. */
static const uint32_t dma_shader[] = {
	0x40000000, 0xe0024ca7, 0x009e7000, 0x100009e7,
	0x009e7000, 0x300009e7, 0x009e7000, 0x100009e7,
	0x009e7000, 0x500009e7,
};

#define JOB_WIDTH	320u
#define JOB_HEIGHT	480u
#define JOB_GREY	0xFF202020u

/* The job's memory, as numbers in its list. */
enum { BO_PICTURE, BO_VERTICES, BO_PIXEL, BO_VERTEX, BO_COORDINATE, BO_COUNT };

struct job_vertex {
	float	clip[4];
	int16_t	x, y;			/* 1/16 pixel */
	float	z, one_over_w;
	float	red, green, blue;
};

static const struct job_vertex job_vertices[3] = {
	{ {  0.00f,  0.6667f, 0.5f, 1.0f }, 160 * 16,  80 * 16, 0.5f, 1.0f,
	    1.0f, 0.0f, 0.0f },
	{ { -0.75f, -0.6667f, 0.5f, 1.0f },  40 * 16, 400 * 16, 0.5f, 1.0f,
	    0.0f, 1.0f, 0.0f },
	{ {  0.75f, -0.6667f, 0.5f, 1.0f }, 280 * 16, 400 * 16, 0.5f, 1.0f,
	    0.0f, 0.0f, 1.0f },
};

static const struct { uint16_t x, y; uint32_t colour; } job_points[] = {
	{   4,   4, JOB_GREY }, { 316, 476, JOB_GREY },
	{  60, 100, JOB_GREY }, { 260, 100, JOB_GREY },
	{ 160,  92, 0xFFF60505 }, {  50, 395, 0xFF04F20A },
	{ 270, 395, 0xFF040AF2 }, { 160, 293, 0xFF555555 },
};

struct job {
	struct drm_vc4_submit_cl args;
	uint8_t		commands[512];
	uint32_t	record[4 + 11];		/* handles, then the record */
	uint32_t	uniforms[4];
	uint32_t	handles[BO_COUNT];
	/* Where in the commands: for those who want to break them. */
	uint32_t	at_tiles, at_shader, at_draw;
};

static void
job_u8(struct job *j, uint32_t v)
{
	j->commands[j->args.bin_cl_size++] = (uint8_t)v;
}

static void
job_u16(struct job *j, uint32_t v)
{
	job_u8(j, v);
	job_u8(j, v >> 8);
}

static void
job_u32(struct job *j, uint32_t v)
{
	job_u16(j, v);
	job_u16(j, v >> 16);
}

/*
 * A triangle on grey. With indices (0 for none), that many vertices are drawn
 * through 16-bit numbers that follow the vertices, at byte 256.
 */
static void
job_triangle(struct job *j, uint32_t indices)
{
	uint8_t *p = (uint8_t *)j;
	uint32_t i;

	for (i = 0; i < sizeof(*j); i++)
		*(volatile uint8_t *)&p[i] = 0;
	job_u8(j, 112);			/* tile binning mode */
	job_u32(j, 0);
	job_u32(j, 0);
	job_u32(j, 0);
	j->at_tiles = j->args.bin_cl_size;
	job_u8(j, (JOB_WIDTH + 63) / 64);
	job_u8(j, (JOB_HEIGHT + 63) / 64);
	job_u8(j, 0);
	job_u8(j, 6);			/* start tile binning */
	job_u8(j, 56);			/* list format: triangles, 16 bits */
	job_u8(j, 0x12);
	job_u8(j, 102);			/* clip window */
	job_u16(j, 0);
	job_u16(j, 0);
	job_u16(j, JOB_WIDTH);
	job_u16(j, JOB_HEIGHT);
	job_u8(j, 96);			/* both faces, no depth test */
	job_u8(j, 3);
	job_u8(j, 7u << 4);
	job_u8(j, 0);
	job_u8(j, 103);			/* viewport offset */
	job_u16(j, 0);
	job_u16(j, 0);
	job_u8(j, 105);			/* clipping: half the size, as floats */
	job_u32(j, 0x45200000);		/* 160 * 16 */
	job_u32(j, 0xC5700000);		/* -240 * 16 */
	job_u8(j, 106);			/* depth: scale and offset */
	job_u32(j, 0x3F000000);
	job_u32(j, 0x3F000000);
	j->at_shader = j->args.bin_cl_size;
	job_u8(j, 64);			/* shader state: one attribute */
	job_u32(j, 1);
	if (indices != 0) {
		job_u8(j, 254);		/* which memory */
		job_u32(j, BO_VERTICES);
		job_u32(j, 0);
		j->at_draw = j->args.bin_cl_size;
		job_u8(j, 32);
		job_u8(j, 4 | 1u << 4);	/* triangles, 16 bits */
		job_u32(j, indices);
		job_u32(j, 256);
		job_u32(j, 2);		/* the highest */
	} else {
		j->at_draw = j->args.bin_cl_size;
		job_u8(j, 33);
		job_u8(j, 4);
		job_u32(j, 3);
		job_u32(j, 0);
	}
	job_u8(j, 7);			/* increment semaphore */
	job_u8(j, 4);			/* flush */

	j->record[0] = BO_PIXEL;
	j->record[1] = BO_VERTEX;
	j->record[2] = BO_COORDINATE;
	j->record[3] = BO_VERTICES;
	/*
	 * One thread, clipping, three varyings. Without clipping the unit
	 * takes the clip coordinates for the place on the screen.
	 */
	j->record[4] = 1u << 0 | 1u << 2 | 3u << 24;
	/* Attribute 0, 40 bytes, for both. */
	j->record[4 + 3] = 1u << 16 | 40u << 24;
	j->record[4 + 6] = 1u << 16 | 40u << 24;
	j->record[4 + 9] = 0;
	j->record[4 + 10] = 39 | 40u << 8;

	j->args.shader_rec_size = 4 * 4 + 44;
	j->args.shader_rec_count = 1;
	j->args.bo_handle_count = BO_COUNT;
	j->args.width = JOB_WIDTH;
	j->args.height = JOB_HEIGHT;
	j->args.max_x_tile = (JOB_WIDTH - 1) / 64;
	j->args.max_y_tile = (JOB_HEIGHT - 1) / 64;
	j->args.color_read.hindex = ~0u;
	j->args.zs_read.hindex = ~0u;
	j->args.zs_write.hindex = ~0u;
	j->args.msaa_color_write.hindex = ~0u;
	j->args.msaa_zs_write.hindex = ~0u;
	j->args.color_write.hindex = BO_PICTURE;
	j->args.color_write.bits = 1u << 2;	/* 32 bits, in rows */
	j->args.clear_color[0] = JOB_GREY;
	j->args.clear_color[1] = JOB_GREY;
	j->args.clear_z = 0xFFFFFF;
	j->args.flags = VC4_SUBMIT_CL_USE_CLEAR_COLOR;
	j->args.bin_cl = (uint32_t)(uintptr_t)j->commands;
	j->args.shader_rec = (uint32_t)(uintptr_t)j->record;
	j->args.uniforms = (uint32_t)(uintptr_t)j->uniforms;
	j->args.bo_handles = (uint32_t)(uintptr_t)j->handles;
}

/* Repeats a drawing with indices. */
static void
job_repeat(struct job *j, uint32_t times)
{
	uint32_t i;

	j->args.bin_cl_size -= 2;
	while (--times > 0)
		for (i = 0; i < 14; i++)
			job_u8(j, j->commands[j->at_draw + i]);
	job_u8(j, 7);
	job_u8(j, 4);
}

#endif /* _V3D_JOBS_H_ */
