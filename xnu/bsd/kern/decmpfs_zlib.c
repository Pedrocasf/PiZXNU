/*
 * PiZXNU: read files that HFS+ stores compressed with zlib.
 *
 * XNU's decmpfs.c knows about compressed files but leaves the unpacking to a
 * kernel extension Apple never published (AppleFSCompression). iOS stores
 * more than half of its files this way, all of its texts among them.
 *
 * Type 3: the data is in the com.apple.decmpfs attribute, after the header.
 * Type 4: it is in the resource fork, in blocks of 64 KB of the file:
 *	be32 offset of the data (256), and three more words for the end
 *	at that offset: be32 length, then
 *	le32 number of blocks, and for each le32 offset and le32 length,
 *	offsets from the number of blocks on
 * In both, a block that starts with a byte xF (as zlib never does) is stored
 * as it is after that byte.
 *
 * Distributed under the Apple Public Source License 2.0, like the rest of
 * xnu.
 */
#if HFS_COMPRESSION
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/kernel.h>
#include <sys/malloc.h>
#include <sys/uio_internal.h>
#include <sys/vnode_internal.h>
#include <sys/xattr.h>
#include <sys/decmpfs.h>
#include <libkern/OSByteOrder.h>
#include <libkern/zlib.h>

#define TYPE_ATTRIBUTE		3
#define TYPE_RESOURCE		4
#define BLOCK_BYTES		65536u
/* zlib adds a few bytes to what it cannot make smaller. */
#define PACKED_MAX		(BLOCK_BYTES + 1024u)

void	decmpfs_zlib_init(void);

static void *
zlib_alloc(void *context, u_int items, u_int size)
{
	void *p;

	(void)context;
	MALLOC(p, void *, items * size, M_TEMP, M_WAITOK);
	return p;
}

static void
zlib_free(void *context, void *p)
{
	(void)context;
	FREE(p, M_TEMP);
}

/* Unpacks one block, which has to come out as exactly size bytes. */
static int
unpack(u_char *packed, uint32_t packed_size, u_char *out, uint32_t size)
{
	z_stream z;
	int result;

	if (packed_size == 0)
		return EIO;
	if ((packed[0] & 0x0f) == 0x0f) {
		if (packed_size - 1 != size)
			return EIO;
		memcpy(out, packed + 1, size);
		return 0;
	}
	bzero(&z, sizeof(z));
	z.zalloc = zlib_alloc;
	z.zfree = zlib_free;
	z.next_in = packed;
	z.avail_in = packed_size;
	z.next_out = out;
	z.avail_out = size;
	if (inflateInit(&z) != Z_OK)
		return ENOMEM;
	result = inflate(&z, Z_FINISH);
	(void)inflateEnd(&z);
	return (result == Z_STREAM_END && z.avail_out == 0) ? 0 : EIO;
}

static int
read_resource(vnode_t vp, vfs_context_t ctx, off_t offset, void *to,
    uint32_t size)
{
	char space[UIO_SIZEOF(1)];
	uio_t uio = uio_createwithbuffer(1, offset, UIO_SYSSPACE, UIO_READ,
	    space, sizeof(space));
	size_t got;
	int err;

	uio_addiov(uio, CAST_USER_ADDR_T(to), size);
	err = vn_getxattr(vp, XATTR_RESOURCEFORK_NAME, uio, &got,
	    XATTR_NOSECURITY, ctx);
	if (err == 0 && uio_resid(uio) != 0)
		err = EIO;
	return err;
}

/* Copies to where in the vectors' bytes at belongs. */
static void
copy_out(int nvec, decmpfs_vector *vec, uint64_t at, const u_char *from,
    uint64_t size)
{
	int i;

	for (i = 0; i < nvec && size > 0; i++) {
		uint64_t room = (uint64_t)vec[i].size, n;

		if (at >= room) {
			at -= room;
			continue;
		}
		n = MIN(room - at, size);
		memcpy((char *)vec[i].buf + at, from, (size_t)n);
		from += n;
		size -= n;
		at = 0;
	}
}

static int
fetch(vnode_t vp, vfs_context_t ctx, decmpfs_header *hdr, off_t offset,
    user_ssize_t want, int nvec, decmpfs_vector *vec, uint64_t *bytes_read)
{
	uint64_t file = hdr->uncompressed_size, start, end, room = 0, done;
	uint32_t base = 0, blocks = 1, block, size, entry[2], word;
	u_char *out = NULL, *packed = NULL;
	int err = 0, i;

	*bytes_read = 0;
	if (offset < 0 || want < 0)
		return EINVAL;
	for (i = 0; i < nvec; i++)
		room += (uint64_t)vec[i].size;
	start = (uint64_t)offset;
	if (start >= file)
		return 0;
	end = start + MIN(MIN((uint64_t)want, room), file - start);

	if (hdr->compression_type == TYPE_RESOURCE) {
		err = read_resource(vp, ctx, 0, &word, sizeof(word));
		if (err == 0) {
			base = OSSwapBigToHostInt32(word) + 4;
			err = read_resource(vp, ctx, base, &word, sizeof(word));
		}
		if (err)
			return err;
		blocks = OSSwapLittleToHostInt32(word);
		MALLOC(packed, u_char *, PACKED_MAX, M_TEMP, M_WAITOK);
		if (packed == NULL)
			return ENOMEM;
	}
	if (file > (uint64_t)blocks * BLOCK_BYTES) {
		err = EIO;
		goto out;
	}
	MALLOC(out, u_char *, BLOCK_BYTES, M_TEMP, M_WAITOK);
	if (out == NULL) {
		err = ENOMEM;
		goto out;
	}
	for (done = start; done < end; ) {
		uint64_t first, stop;

		block = (uint32_t)(done / BLOCK_BYTES);
		first = (uint64_t)block * BLOCK_BYTES;
		size = (uint32_t)MIN(file - first, BLOCK_BYTES);
		if (hdr->compression_type == TYPE_ATTRIBUTE) {
			err = unpack(hdr->attr_bytes, hdr->attr_size -
			    (uint32_t)sizeof(decmpfs_disk_header), out, size);
		} else {
			err = read_resource(vp, ctx, (off_t)base + 4 +
			    (off_t)block * sizeof(entry), entry, sizeof(entry));
			if (err)
				break;
			entry[0] = OSSwapLittleToHostInt32(entry[0]);
			entry[1] = OSSwapLittleToHostInt32(entry[1]);
			if (entry[1] > PACKED_MAX) {
				err = EIO;
				break;
			}
			err = read_resource(vp, ctx, (off_t)base + entry[0],
			    packed, entry[1]);
			if (err == 0)
				err = unpack(packed, entry[1], out, size);
		}
		if (err)
			break;
		stop = MIN(first + size, end);
		copy_out(nvec, vec, done - start, out + (done - first),
		    stop - done);
		done = stop;
	}
	if (err == 0)
		*bytes_read = done - start;
out:
	if (err)
		printf("decmpfs: type %u, %llu bytes: error %d\n",
		    hdr->compression_type, file, err);
	if (out != NULL)
		FREE(out, M_TEMP);
	if (packed != NULL)
		FREE(packed, M_TEMP);
	return err;
}

/* Whole blocks, since a part of one costs as much. */
static void
adjust(vnode_t vp, vfs_context_t ctx, decmpfs_header *hdr, off_t *offset,
    user_ssize_t *size)
{
	off_t end = *offset + *size;

	(void)vp;
	(void)ctx;
	(void)hdr;
	*offset &= ~(off_t)(BLOCK_BYTES - 1);
	end = (end + BLOCK_BYTES - 1) & ~(off_t)(BLOCK_BYTES - 1);
	*size = (user_ssize_t)(end - *offset);
}

static decmpfs_registration registration = {
	.decmpfs_registration	= DECMPFS_REGISTRATION_VERSION,
	.adjust_fetch		= adjust,
	.fetch			= fetch,
};

/* Called by decmpfs_init(). */
void
decmpfs_zlib_init(void)
{
	register_decmpfs_decompressor(TYPE_ATTRIBUTE, &registration);
	register_decmpfs_decompressor(TYPE_RESOURCE, &registration);
}
#endif
