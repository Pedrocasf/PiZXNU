#!/usr/bin/env python3
"""Build a minimal, empty HFS+ volume for PiZXNU's ramdisk root.

The volume has the minimum catalog needed to mount plus a /dev folder: the
root folder, /dev, and their folder-thread records.  There are no files yet;
the point of this image is to exercise the whole ramdisk path (PiBoot
ATAG_INITRD2 -> /chosen/memory-map -> mdev -> bsd root -> HFS+) before a real
iOS root filesystem is available.

Everything is written in HFS+'s on-disk big-endian order.  The layout is:

    block 0          volume header (at byte 1024)
    blocks 1-2       extents overflow B-tree (header node + empty leaf)
    blocks 3-4       catalog B-tree (header node + leaf with 2 records)
    block 5          allocation bitmap
    last block       alternate volume header (at volume_size - 1024)
    blocks 6..1022   free
"""

import argparse
import os
import struct
import sys
import zlib
from datetime import datetime, timezone

BLOCK_SIZE = 4096
HFS_EPOCH_OFFSET = 2082844800  # seconds from 1904-01-01 to 1970-01-01

KBT_LEAF_NODE = -1
KBT_HEADER_NODE = 1

KHFSPLUS_FOLDER_RECORD = 1
KHFSPLUS_FOLDER_THREAD_RECORD = 3
KHFSPLUS_FILE_RECORD = 2
KHFSPLUS_FILE_THREAD_RECORD = 4

KHFSPLUS_SIG_WORD = 0x482B  # 'H+'
KHFSPLUS_VERSION = 4

KHFSPLUS_VOLUME_UNMOUNTED_BIT = 8
KHFSPLUS_VOLUME_UNMOUNTED_MASK = 1 << KHFSPLUS_VOLUME_UNMOUNTED_BIT

KBF_BIG_KEYS_MASK = 0x00000002
KBF_VARIABLE_INDEX_KEYS_MASK = 0x00000004
KHFSCASE_FOLDING = 0xCF

KHFSPLUS_EXTENT_KEY_MAX = 10
KHFSPLUS_CATALOG_KEY_MAX = 516
KHFSPLUS_CATALOG_KEY_MIN = 6

FS_ROOT_PARENT_ID = 1
FS_ROOT_FOLDER_ID = 2
FS_EXTENTS_FILE_ID = 3
FS_CATALOG_FILE_ID = 4
FS_ALLOCATION_FILE_ID = 6
FS_FIRST_USER_CATALOG_ID = 16
FS_DEV_FOLDER_ID = FS_FIRST_USER_CATALOG_ID
FS_SBIN_FOLDER_ID = FS_FIRST_USER_CATALOG_ID + 1
FS_INIT_FILE_ID = FS_FIRST_USER_CATALOG_ID + 2

# Fixed layout of this tiny image.
EXTENTS_START = 1
EXTENTS_BLOCKS = 2
CATALOG_START = 3
CATALOG_BLOCKS = 2
ALLOCATION_START = 5
ALLOCATION_BLOCKS = 1
INIT_START = ALLOCATION_START + ALLOCATION_BLOCKS

# Compressed files for user/systest.c, which knows the sizes and contents.
FS_PACKED_FILE_ID = FS_FIRST_USER_CATALOG_ID + 3
FS_PROGRAM_FILE_ID = FS_PACKED_FILE_ID  # instead of the packed ones
KHFSPLUS_ATTR_KEY_MAX = 266
UF_COMPRESSED = 0x20
PACKED_BLOCK = 65536


def blocks_for(size):
    return (size + BLOCK_SIZE - 1) // BLOCK_SIZE


def hfs_time(dt):
    return int(dt.timestamp()) + HFS_EPOCH_OFFSET


def be16(buf, off, value):
    struct.pack_into(">H", buf, off, value)


def be32(buf, off, value):
    struct.pack_into(">I", buf, off, value)


def be64(buf, off, value):
    struct.pack_into(">Q", buf, off, value)


def pack_node_descriptor(buf, kind, height, num_records):
    struct.pack_into(">IIbBHH", buf, 0, 0, 0, kind, height, num_records, 0)


def write_offset_table(buf, record_offsets, free_offset):
    """Write the reversing record-offset table at the end of a B-tree node."""
    node_size = len(buf)
    n = len(record_offsets)
    table_start = node_size - (n + 1) * 2
    be16(buf, table_start, free_offset)
    for i, off in enumerate(reversed(record_offsets)):
        be16(buf, table_start + 2 * (i + 1), off)


def build_leaf_node(node_size, records):
    buf = bytearray(node_size)
    pack_node_descriptor(buf, KBT_LEAF_NODE, 1, len(records))
    off = 14
    offsets = []
    for record in records:
        if off & 1:
            off += 1
        if off + len(record) > node_size - (len(records) + 1) * 2:
            raise ValueError("B-tree leaf records do not fit")
        offsets.append(off)
        buf[off:off + len(record)] = record
        off += len(record)
    if off & 1:
        off += 1
    if off >= node_size:
        raise ValueError("B-tree leaf free offset out of range")
    write_offset_table(buf, offsets, off)
    return bytes(buf)


def build_header_node(node_size, tree_depth, root_node, leaf_records,
                      first_leaf, last_leaf, max_key_length, total_nodes,
                      free_nodes, btree_type, key_compare_type, attributes):
    buf = bytearray(node_size)
    pack_node_descriptor(buf, KBT_HEADER_NODE, 0, 3)
    # BTHeaderRec, at offset sizeof(BTNodeDescriptor) == 14.
    struct.pack_into(
        ">HIIIIHHIIHIBBI16I", buf, 14,
        tree_depth,
        root_node,
        leaf_records,
        first_leaf,
        last_leaf,
        node_size,
        max_key_length,
        total_nodes,
        free_nodes,
        0,                  # reserved1
        0,                  # clumpSize (reserved for system files)
        btree_type,
        key_compare_type,
        attributes,
        *([0] * 16),        # reserved3
    )
    # Record 1 is the 128-byte user-data record at 120 (zero).
    # Record 2 is the map record, in the rest of the node: a bit per node,
    # set for those in use.
    map_offset = 248
    free_offset = node_size - 8
    for node in range(total_nodes - free_nodes):
        buf[map_offset + node // 8] |= 0x80 >> (node % 8)
    offsets = [14, 120, map_offset]
    write_offset_table(buf, offsets, free_offset)
    return bytes(buf)


def utf16_name(name):
    data = name.encode("utf-16-be")
    if len(data) // 2 > 255:
        raise ValueError("name is too long")
    return data, len(data) // 2


def catalog_key(parent_id, name):
    name_data, name_units = utf16_name(name)
    key_length = 4 + 2 + len(name_data)
    if key_length < KHFSPLUS_CATALOG_KEY_MIN or key_length > KHFSPLUS_CATALOG_KEY_MAX:
        raise ValueError("catalog key length out of range")
    return struct.pack(">HIH", key_length, parent_id, name_units) + name_data


def catalog_folder_record(folder_id, date, valence=0, folder_count=0):
    rec = bytearray(88)
    struct.pack_into(
        ">hHIIIIIII", rec, 0,
        KHFSPLUS_FOLDER_RECORD,
        0,                  # flags
        valence,
        folder_id,
        date, date, date, date, date,
    )
    # HFSPlusBSDInfo at 32: owner, group, admin flags, owner flags, mode,
    # special (union, zero for a directory).
    struct.pack_into(">IIBBHI", rec, 32, 0, 0, 0, 0, 0o40755, 0)
    struct.pack_into(">I", rec, 80, 0)          # textEncoding
    struct.pack_into(">I", rec, 84, folder_count)
    return bytes(rec)


def catalog_file_record(file_id, date, size, start, blocks):
    rec = bytearray(248)
    struct.pack_into(
        ">hHIIIIIII", rec, 0,
        KHFSPLUS_FILE_RECORD,
        2,                  # flags: has a thread record
        0,
        file_id,
        date, date, date, date, date,
    )
    struct.pack_into(">IIBBHI", rec, 32, 0, 0, 0, 0, 0o100755, 1)
    write_fork(rec, 88, size, BLOCK_SIZE, blocks, [(start, blocks)])
    return bytes(rec)


def packed_contents(size):
    return bytes(((i >> 3) * 5 ^ (i >> 11)) & 0xff for i in range(size))


def packed_files():
    """(name, com.apple.decmpfs attribute, resource fork) for each."""
    def header(kind, size):
        return b"fpmc" + struct.pack("<IQ", kind, size)

    small = packed_contents(5000)
    raw = packed_contents(1000)
    large = packed_contents(150000)
    blocks = [zlib.compress(large[i:i + PACKED_BLOCK])
              for i in range(0, len(large), PACKED_BLOCK)]
    blocks[1] = b"\xff" + large[PACKED_BLOCK:2 * PACKED_BLOCK]
    table = struct.pack("<I", len(blocks))
    at = 4 + 8 * len(blocks)
    for block in blocks:
        table += struct.pack("<II", at, len(block))
        at += len(block)
    data = table + b"".join(blocks)
    fork = struct.pack(">IIII", 256, 256 + 4 + len(data), 4 + len(data), 50)
    fork = fork.ljust(256, b"\0") + struct.pack(">I", len(data)) + data
    fork += bytes(50)                   # the resource map, which nobody reads
    return [("packed-a", header(3, len(small)) + zlib.compress(small), b""),
            ("packed-b", header(3, len(raw)) + b"\xff" + raw, b""),
            ("packed-c", header(4, len(large)), fork)]


def packed_file_record(file_id, date, fork, start):
    rec = bytearray(248)
    struct.pack_into(">hHIIIIIII", rec, 0, KHFSPLUS_FILE_RECORD,
                     2 | 4,             # has a thread record, and attributes
                     0, file_id, date, date, date, date, date)
    struct.pack_into(">IIBBHI", rec, 32, 0, 0, 0, UF_COMPRESSED, 0o100644, 1)
    if fork:
        blocks = blocks_for(len(fork))
        write_fork(rec, 168, len(fork), BLOCK_SIZE, blocks, [(start, blocks)])
    return bytes(rec)


def build_attributes_btree(files):
    name = "com.apple.decmpfs".encode("utf-16-be")
    records = []
    for i, (_, attribute, _) in enumerate(files):
        key = struct.pack(">HIIH", 0, FS_PACKED_FILE_ID + i, 0,
                          len(name) // 2) + name
        records.append(struct.pack(">H", len(key)) + key +
                       struct.pack(">IIII", 0x10, 0, 0, len(attribute)) +
                       attribute + bytes(len(attribute) & 1))
    header = build_header_node(
        BLOCK_SIZE,
        tree_depth=1,
        root_node=1,
        leaf_records=len(records),
        first_leaf=1,
        last_leaf=1,
        max_key_length=KHFSPLUS_ATTR_KEY_MAX,
        total_nodes=2,
        free_nodes=0,
        btree_type=0,
        key_compare_type=0,
        attributes=KBF_BIG_KEYS_MASK | KBF_VARIABLE_INDEX_KEYS_MASK,
    )
    return header + build_leaf_node(BLOCK_SIZE, records)


def catalog_thread_record(record_type, parent_id, name):
    name_data, name_units = utf16_name(name)
    return struct.pack(">hHIH", record_type, 0, parent_id, name_units) + name_data


def build_extents_btree():
    # An empty tree is only its header node: fsck_hfs rejects an empty leaf.
    header = build_header_node(
        BLOCK_SIZE,
        tree_depth=0,
        root_node=0,
        leaf_records=0,
        first_leaf=0,
        last_leaf=0,
        max_key_length=KHFSPLUS_EXTENT_KEY_MAX,
        total_nodes=2,
        free_nodes=1,
        btree_type=0,
        key_compare_type=0,
        attributes=KBF_BIG_KEYS_MASK,
    )
    return header + bytes(BLOCK_SIZE)


def build_catalog_btree(volume_name, date, init_size=0, files=(), fork_start=0,
                        program=None, program_start=0):
    # Catalog records are sorted by (parentID, name).  The root's thread
    # record (parent 2, empty name) therefore sorts before the /dev folder
    # record (parent 2, "dev").
    root_folder = (catalog_key(FS_ROOT_PARENT_ID, volume_name) +
                   catalog_folder_record(FS_ROOT_FOLDER_ID, date,
                                         valence=(2 if init_size else 1) +
                                         len(files) + bool(program)))
    root_thread = (catalog_key(FS_ROOT_FOLDER_ID, "") +
                   catalog_thread_record(KHFSPLUS_FOLDER_THREAD_RECORD,
                                         FS_ROOT_PARENT_ID, volume_name))
    dev_folder = (catalog_key(FS_ROOT_FOLDER_ID, "dev") +
                  catalog_folder_record(FS_DEV_FOLDER_ID, date, valence=0))
    dev_thread = (catalog_key(FS_DEV_FOLDER_ID, "") +
                  catalog_thread_record(KHFSPLUS_FOLDER_THREAD_RECORD,
                                        FS_ROOT_FOLDER_ID, "dev"))
    records = [root_folder, root_thread, dev_folder]
    for i, (name, _, fork) in enumerate(files):
        records += [catalog_key(FS_ROOT_FOLDER_ID, name) +
                    packed_file_record(FS_PACKED_FILE_ID + i, date, fork,
                                       fork_start)]
        fork_start += blocks_for(len(fork))
    if program:
        records += [
            catalog_key(FS_ROOT_FOLDER_ID, "program") +
            catalog_file_record(FS_PROGRAM_FILE_ID, date, len(program),
                                program_start, blocks_for(len(program)))]
    if init_size:
        records += [
            catalog_key(FS_ROOT_FOLDER_ID, "sbin") +
            catalog_folder_record(FS_SBIN_FOLDER_ID, date, valence=1)]
    records += [dev_thread]
    if init_size:
        records += [
            catalog_key(FS_SBIN_FOLDER_ID, "") +
            catalog_thread_record(KHFSPLUS_FOLDER_THREAD_RECORD,
                                  FS_ROOT_FOLDER_ID, "sbin"),
            catalog_key(FS_SBIN_FOLDER_ID, "launchd") +
            catalog_file_record(FS_INIT_FILE_ID, date, init_size,
                                INIT_START, blocks_for(init_size)),
            catalog_key(FS_INIT_FILE_ID, "") +
            catalog_thread_record(KHFSPLUS_FILE_THREAD_RECORD,
                                  FS_SBIN_FOLDER_ID, "launchd")]
    for i, (name, _, _) in enumerate(files):
        records += [catalog_key(FS_PACKED_FILE_ID + i, "") +
                    catalog_thread_record(KHFSPLUS_FILE_THREAD_RECORD,
                                          FS_ROOT_FOLDER_ID, name)]

    if program:
        records += [catalog_key(FS_PROGRAM_FILE_ID, "") +
                    catalog_thread_record(KHFSPLUS_FILE_THREAD_RECORD,
                                          FS_ROOT_FOLDER_ID, "program")]

    header = build_header_node(
        BLOCK_SIZE,
        tree_depth=1,
        root_node=1,
        leaf_records=len(records),
        first_leaf=1,
        last_leaf=1,
        max_key_length=KHFSPLUS_CATALOG_KEY_MAX,
        total_nodes=2,
        free_nodes=0,
        btree_type=0,
        key_compare_type=KHFSCASE_FOLDING,
        attributes=KBF_BIG_KEYS_MASK | KBF_VARIABLE_INDEX_KEYS_MASK,
    )
    leaf = build_leaf_node(BLOCK_SIZE, records)
    return header + leaf


def write_fork(buf, offset, logical_size, clump_size, total_blocks, extents):
    be64(buf, offset, logical_size)
    be32(buf, offset + 8, clump_size)
    be32(buf, offset + 12, total_blocks)
    for i in range(8):
        start, count = extents[i] if i < len(extents) else (0, 0)
        be32(buf, offset + 16 + i * 8, start)
        be32(buf, offset + 20 + i * 8, count)


def build_volume_header(total_blocks, free_blocks, date, init_size=0,
                        file_count=0, attributes_start=0, next_block=0):
    vh = bytearray(512)
    be16(vh, 0, KHFSPLUS_SIG_WORD)
    be16(vh, 2, KHFSPLUS_VERSION)
    be32(vh, 4, KHFSPLUS_VOLUME_UNMOUNTED_MASK)  # attributes
    be32(vh, 8, 0)                               # lastMountedVersion
    be32(vh, 12, 0)                              # journalInfoBlock
    be32(vh, 16, date)                           # createDate
    be32(vh, 20, date)                           # modifyDate
    be32(vh, 24, date)                           # backupDate
    be32(vh, 28, date)                           # checkedDate
    be32(vh, 32, (1 if init_size else 0) + file_count)  # fileCount
    be32(vh, 36, 3 if init_size else 2)                              # folderCount (root and /dev)
    be32(vh, 40, BLOCK_SIZE)
    be32(vh, 44, total_blocks)
    be32(vh, 48, free_blocks)
    be32(vh, 52, next_block)                     # nextAllocation
    be32(vh, 56, BLOCK_SIZE)                     # rsrcClumpSize
    be32(vh, 60, BLOCK_SIZE)                     # dataClumpSize
    be32(vh, 64, FS_PACKED_FILE_ID + file_count)  # nextCatalogID
    be32(vh, 68, 1)                              # writeCount
    be64(vh, 72, 0)                              # encodingsBitmap
    # finderInfo[32] stays zero.
    write_fork(vh, 112, BLOCK_SIZE, BLOCK_SIZE, ALLOCATION_BLOCKS,
               [(ALLOCATION_START, ALLOCATION_BLOCKS)])
    write_fork(vh, 192, EXTENTS_BLOCKS * BLOCK_SIZE, BLOCK_SIZE,
               EXTENTS_BLOCKS, [(EXTENTS_START, EXTENTS_BLOCKS)])
    write_fork(vh, 272, CATALOG_BLOCKS * BLOCK_SIZE, BLOCK_SIZE,
               CATALOG_BLOCKS, [(CATALOG_START, CATALOG_BLOCKS)])
    if attributes_start:
        write_fork(vh, 352, 2 * BLOCK_SIZE, BLOCK_SIZE, 2,
                   [(attributes_start, 2)])
    # Otherwise attributesFile stays all zero, as startupFile always does:
    # the mount skips them.
    return bytes(vh)


def build_image(volume_name, size_mb, init=b"", files=(), program=b""):
    if not volume_name or len(volume_name) > 27:
        raise ValueError("volume name must be 1-27 characters")
    if files and program:
        raise ValueError("packed files and a program don't go together")
    size = size_mb * 1024 * 1024
    if size < 8 * BLOCK_SIZE or size % BLOCK_SIZE:
        raise ValueError("volume size must be at least 8 blocks and a multiple of 4 KiB")
    total_blocks = size // BLOCK_SIZE

    used = {0, EXTENTS_START, EXTENTS_START + 1,
            CATALOG_START, CATALOG_START + 1, ALLOCATION_START,
            total_blocks - 1}
    attributes_start = INIT_START + blocks_for(len(init))
    fork_start = attributes_start + (2 if files else 0)
    program_start = fork_start + sum(blocks_for(len(fork))
                                     for _, _, fork in files)
    end = program_start + blocks_for(len(program))
    used |= set(range(INIT_START, end))
    if end > total_blocks - 2:
        raise ValueError("the files do not fit")
    image_init = INIT_START * BLOCK_SIZE
    free_blocks = total_blocks - len(used)

    date = hfs_time(datetime(2026, 1, 1, tzinfo=timezone.utc))
    image = bytearray(size)

    extents = build_extents_btree()
    catalog = build_catalog_btree(volume_name, date, len(init), files,
                                  fork_start, program, program_start)
    at = program_start * BLOCK_SIZE
    image[at:at + len(program)] = program
    if files:
        tree = build_attributes_btree(files)
        at = attributes_start * BLOCK_SIZE
        image[at:at + len(tree)] = tree
        at = fork_start * BLOCK_SIZE
        for _, _, fork in files:
            image[at:at + len(fork)] = fork
            at += blocks_for(len(fork)) * BLOCK_SIZE
    image[image_init:image_init + len(init)] = init
    image[EXTENTS_START * BLOCK_SIZE:EXTENTS_START * BLOCK_SIZE + len(extents)] = extents
    image[CATALOG_START * BLOCK_SIZE:CATALOG_START * BLOCK_SIZE + len(catalog)] = catalog

    bitmap = bytearray(BLOCK_SIZE)
    for block in used:
        bitmap[block // 8] |= 1 << (7 - (block % 8))
    image[ALLOCATION_START * BLOCK_SIZE:
          ALLOCATION_START * BLOCK_SIZE + BLOCK_SIZE] = bitmap

    vh = build_volume_header(total_blocks, free_blocks, date, len(init),
                             len(files) + bool(program),
                             attributes_start if files else 0, end)
    image[1024:1024 + 512] = vh
    image[size - 1024:size - 512] = vh
    return bytes(image)


def folder_image(volume_name, directory):
    """A volume with what is in a directory, just large enough."""
    date = hfs_time(datetime(2026, 1, 1, tzinfo=timezone.utc))
    first = INIT_START
    contents, records, counts = [], [], [0, 0]
    ids = {directory: FS_ROOT_FOLDER_ID}

    def add(parent, name, record, own_id, kind):
        records.append(((parent, name.lower()),
                        catalog_key(parent, name) + record))
        records.append(((own_id, ""), catalog_key(own_id, "") +
                        catalog_thread_record(kind, parent, name)))

    next_id = FS_FIRST_USER_CATALOG_ID
    for path, folders, files in os.walk(directory):
        parent = ids[path]
        up, name = ((FS_ROOT_PARENT_ID, volume_name) if path == directory else
                    (ids[os.path.dirname(path)], os.path.basename(path)))
        add(up, name, catalog_folder_record(parent, date,
                                            len(folders) + len(files)),
            parent, KHFSPLUS_FOLDER_THREAD_RECORD)
        for name in folders:
            ids[os.path.join(path, name)] = next_id
            next_id += 1
            counts[1] += 1
        for name in files:
            with open(os.path.join(path, name), "rb") as f:
                data = f.read()
            add(parent, name, catalog_file_record(
                next_id, date, len(data), first, blocks_for(len(data))),
                next_id, KHFSPLUS_FILE_THREAD_RECORD)
            contents.append((first, data))
            first += blocks_for(len(data))
            next_id += 1
            counts[0] += 1
    records.sort(key=lambda r: r[0])
    leaves, used = [[]], BLOCK_SIZE
    for key, record in records:
        used += len(record) + 3
        if used > BLOCK_SIZE - 64:
            leaves.append([])
            used = len(record) + 3
        leaves[-1].append(record)
    leaves = leaves[1:]
    count = len(leaves)                     # leaves are nodes 1 to count
    nodes = []
    for n, leaf in enumerate(leaves, 1):
        node = bytearray(build_leaf_node(BLOCK_SIZE, leaf))
        struct.pack_into(">II", node, 0, n + 1 if n < count else 0, n - 1)
        nodes.append(bytes(node))
    if count > 1:
        keys = [leaf[0][:2 + struct.unpack(">H", leaf[0][:2])[0]]
                for leaf in leaves]
        index = bytearray(build_leaf_node(
            BLOCK_SIZE, [k + struct.pack(">I", n)
                         for n, k in enumerate(keys, 1)]))
        struct.pack_into(">bB", index, 8, 0, 2)
        nodes.append(bytes(index))
    catalog = build_header_node(
        BLOCK_SIZE, 1 if count == 1 else 2, len(nodes), len(records), 1, count,
        KHFSPLUS_CATALOG_KEY_MAX, len(nodes) + 1, 0, 0, KHFSCASE_FOLDING,
        KBF_BIG_KEYS_MASK | KBF_VARIABLE_INDEX_KEYS_MASK) + b"".join(nodes)
    if len(nodes) + 1 > 200 * 8:
        raise ValueError("too many files")
    catalog_start, catalog_blocks = first, len(nodes) + 1
    first += catalog_blocks

    total = max(first + 1, 128)
    if total > BLOCK_SIZE * 8:
        raise ValueError("the files do not fit")
    bitmap = bytearray(BLOCK_SIZE)
    for block in list(range(first)) + [total - 1]:
        bitmap[block // 8] |= 0x80 >> (block % 8)
    vh = bytearray(build_volume_header(total, total - first - 1, date))
    struct.pack_into(">II", vh, 32, *counts)
    be32(vh, 52, first)
    be32(vh, 64, next_id)
    write_fork(vh, 272, len(catalog), BLOCK_SIZE, catalog_blocks,
               [(catalog_start, catalog_blocks)])
    image = bytearray(total * BLOCK_SIZE)
    for at, data in [(EXTENTS_START, build_extents_btree()),
                     (catalog_start, catalog),
                     (ALLOCATION_START, bitmap)] + contents:
        image[at * BLOCK_SIZE:at * BLOCK_SIZE + len(data)] = data
    image[1024:1536] = image[-1024:-512] = vh
    return bytes(image)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--output", "-o", required=True,
                    help="output image path")
    ap.add_argument("--size-mb", type=int, default=4,
                    help="volume size in MiB (default: 4)")
    ap.add_argument("--volume-name", default="PiZXNU",
                    help="HFS+ volume name (default: PiZXNU)")
    ap.add_argument("--init", help="program to install as /sbin/launchd")
    ap.add_argument("--program", help="file to install as /program")
    ap.add_argument("--folder", help="copy all of this directory, and nothing "
                    "else; the size is as needed")
    ap.add_argument("--packed", action="store_true",
                    help="add compressed files (/packed-a, -b and -c)")
    args = ap.parse_args()

    if args.folder:
        image = folder_image(args.volume_name, args.folder.rstrip("/"))
        with open(args.output, "wb") as f:
            f.write(image)
        print(f"Wrote {args.output}: {len(image)} bytes, HFS+ volume "
              f"{args.volume_name!r}")
        return
    init = b""
    if args.init:
        with open(args.init, "rb") as f:
            init = f.read()
    program = b""
    if args.program:
        with open(args.program, "rb") as f:
            program = f.read()
    image = build_image(args.volume_name, args.size_mb, init,
                        packed_files() if args.packed else (), program)
    with open(args.output, "wb") as f:
        f.write(image)

    print(f"Wrote {args.output}: {len(image)} bytes, HFS+ volume "
          f"{args.volume_name!r} with /dev"
          + (f" and /sbin/launchd ({len(init)} bytes)" if init else ""))


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError) as exc:
        print(f"make-hfs-ramdisk: {exc}", file=sys.stderr)
        sys.exit(1)
