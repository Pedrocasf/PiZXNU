/* PiZXNU: for v3d_decoder.c, which only VC4_DEBUG=cl uses. Always fails. */
#ifndef _ZLIB_H_
#define _ZLIB_H_
struct z_stream_s {
	const unsigned char *next_in;
	unsigned char *next_out;
	unsigned int avail_in, avail_out;
	unsigned long total_in, total_out;
	void *zalloc, *zfree, *opaque;
	const char *msg;
};
typedef struct z_stream_s z_stream;
typedef unsigned char Bytef;
#define Z_NULL		0
#define Z_OK		0
#define Z_STREAM_END	1
#define Z_SYNC_FLUSH	2
#define Z_FINISH	4
static inline int inflateInit(z_stream *z) { (void)z; return -1; }
static inline int inflate(z_stream *z, int how) { (void)z; (void)how; return -1; }
static inline int inflateEnd(z_stream *z) { (void)z; return -1; }
#endif
