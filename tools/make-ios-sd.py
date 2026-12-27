#!/usr/bin/env python3
"""Make an SD card image with iOS's two HFS partitions for boot/qemu-ios.sh.

    partition 1 (disk0s1)  the system, the user's own decrypted HFSX image
    partition 2 (disk0s2)  user data (/private/var)

With --boot, a FAT32 partition with the Raspberry Pi's boot files comes before
them, for a card that starts a real Pi. The kernel in it must be told
"hfsfirst=1", so that iOS still finds its volumes at disk0s1 and disk0s2.

The result holds Apple's files: it belongs in ios-files/, which Git ignores.
"""

import argparse
import importlib.util
import os
import shutil
import struct
from datetime import datetime, timezone

spec = importlib.util.spec_from_file_location(
    "hfs", os.path.join(os.path.dirname(os.path.abspath(__file__)),
                        "make-hfs-ramdisk.py"))
hfs = importlib.util.module_from_spec(spec)
spec.loader.exec_module(hfs)

SECTOR = 512
START = 2048


MOBILE, SECURITYD, WIRELESS = (501, 501), (64, 0), (25, 25)
# /private/var as iOS 4.2.1 ships it: path, mode, (owner, group). They matter:
# securityd, for one, does not run as root and keeps the keychain here.
DATA_DIRS = [(p, 0o755, (0, 0)) for p in (
    "Managed Preferences", "MobileDevice", "db", "db/launchd.db",
    "db/launchd.db/com.apple.launchd", "folders", "log", "log/asl", "log/ppp",
    "log/sa", "logs", "msgs", "preferences", "root", "root/Library",
    "root/Library/Preferences", "spool", "vm")]
DATA_DIRS += [
    ("Keychains", 0o755, SECURITYD), ("audit", 0o700, (0, 0)),
    ("db/timezone", 0o777, (0, 0)), ("empty", 0o755, (0, 3)),
    ("run", 0o775, (0, 1)), ("tmp", 0o1777, (0, 0)),
    ("wireless", 0o755, WIRELESS), ("wireless/Library", 0o755, WIRELESS)]
DATA_DIRS += [(p, 0o755, MOBILE) for p in (
    "Managed Preferences/mobile", "MobileDevice/ProvisioningProfiles", "ea",
    "spool/mdt", "mobile", "mobile/Applications", "mobile/Library",
    "mobile/Library/Inboxes", "mobile/Library/Preferences")]
DATA_DIRS += [(p, 0o750, MOBILE) for p in (
    "mobile/Media", "mobile/Media/DCIM", "mobile/Media/PhotoData",
    "mobile/Media/Photos")]
DATA_DIRS += [("mobile/Library/" + p, 0o700, MOBILE) for p in (
    "AddressBook", "Caches", "Cookies", "Keyboard", "Safari", "WebClips",
    "WebKit")]

CATALOG_NODES = 256

# The link that names the time zone. Without it every program that asks for the
# zone compares some 600 files first, which takes seconds on a Pi Zero.
ZONES = "/usr/share/zoneinfo/"
ZONE_FOLDER, ZONE_LINK = "db/timezone", "localtime"


def folder(cnid, date, valence, mode, owner):
    rec = bytearray(hfs.catalog_folder_record(cnid, date, valence))
    struct.pack_into(">IIBBH", rec, 32, *owner, 0, 0, 0o40000 | mode)
    return bytes(rec)


def time_zone():
    """This computer's, or else none."""
    path = os.path.realpath("/etc/localtime")
    return path.partition("/zoneinfo/")[2] or "UTC"


def data_volume(size_mb, zone):
    """An HFS+ volume with the directories in DATA_DIRS and the time zone."""
    bs = hfs.BLOCK_SIZE
    total = size_mb * (1 << 20) // bs
    assert total <= bs * 8, "the bitmap is one block"
    date = hfs.hfs_time(datetime(2026, 1, 1, tzinfo=timezone.utc))
    ids = {"": 2}
    for n, (path, _, _) in enumerate(DATA_DIRS):
        ids[path] = 16 + n
    link, link_id = (ZONES + zone).encode(), 16 + len(DATA_DIRS)
    children = {ZONE_FOLDER: 1}
    for path, _, _ in DATA_DIRS:
        parent = path.rpartition("/")[0]
        children[parent] = children.get(parent, 0) + 1

    recs = []
    for path, mode, owner in [("", 0o755, (0, 0))] + DATA_DIRS:
        parent, _, name = path.rpartition("/")
        pid, name = (ids[parent], name) if path else (1, "Data")
        recs.append(((pid, name.lower()), hfs.catalog_key(pid, name),
                     folder(ids[path], date, children.get(path, 0), mode, owner)))
        recs.append(((ids[path], ""), hfs.catalog_key(ids[path], ""),
                     hfs.catalog_thread_record(hfs.KHFSPLUS_FOLDER_THREAD_RECORD,
                                               pid, name)))
    first_free = 4 + CATALOG_NODES
    rec = bytearray(hfs.catalog_file_record(link_id, date, len(link), first_free, 1))
    struct.pack_into(">IIBBH", rec, 32, 0, 0, 0, 0, 0o120755)
    rec[48:56] = b"slnkrhap"
    pid = ids[ZONE_FOLDER]
    recs.append(((pid, ZONE_LINK), hfs.catalog_key(pid, ZONE_LINK), bytes(rec)))
    recs.append(((link_id, ""), hfs.catalog_key(link_id, ""),
                 hfs.catalog_thread_record(hfs.KHFSPLUS_FILE_THREAD_RECORD,
                                           pid, ZONE_LINK)))
    recs.sort(key=lambda r: r[0])

    leaves, used = [[]], 14
    for _, key, data in recs:
        if used + len(key) + len(data) + 2 * len(leaves[-1]) + 4 > bs * 3 // 4:
            leaves.append([])
            used = 14
        leaves[-1].append((key, data))
        used += len(key) + len(data)
    count = len(leaves)                     # leaves are nodes 1 to count
    nodes = []
    for n, leaf in enumerate(leaves, 1):
        node = bytearray(hfs.build_leaf_node(bs, [k + d for k, d in leaf]))
        struct.pack_into(">II", node, 0, n + 1 if n < count else 0, n - 1)
        nodes.append(node)
    index = bytearray(hfs.build_leaf_node(
        bs, [leaf[0][0] + struct.pack(">I", n) for n, leaf in enumerate(leaves, 1)]))
    struct.pack_into(">bB", index, 8, 0, 2)
    nodes.append(index)
    header = hfs.build_header_node(
        bs, 2, count + 1, len(recs), 1, count, hfs.KHFSPLUS_CATALOG_KEY_MAX,
        CATALOG_NODES, CATALOG_NODES - count - 2, 0, hfs.KHFSCASE_FOLDING,
        hfs.KBF_BIG_KEYS_MASK | hfs.KBF_VARIABLE_INDEX_KEYS_MASK)
    catalog = header + b"".join(nodes)

    # Blocks: 0 header, 1-2 extents, 3 bitmap, 4... catalog, the link's, last:
    # header copy.
    first_free += 1
    bitmap = bytearray(bs)
    for block in list(range(first_free)) + [total - 1]:
        bitmap[block // 8] |= 0x80 >> (block % 8)
    vh = bytearray(hfs.build_volume_header(total, total - first_free - 1, date))
    struct.pack_into(">II", vh, 32, 1, len(DATA_DIRS))
    struct.pack_into(">I", vh, 52, first_free)
    struct.pack_into(">I", vh, 64, link_id + 1)
    hfs.write_fork(vh, 112, bs, bs, 1, [(3, 1)])
    hfs.write_fork(vh, 192, 2 * bs, bs, 2, [(1, 2)])
    hfs.write_fork(vh, 272, CATALOG_NODES * bs, 16 * bs, CATALOG_NODES,
                   [(4, CATALOG_NODES)])
    image = bytearray(total * bs)
    image[bs:3 * bs] = hfs.build_extents_btree()
    image[3 * bs:4 * bs] = bitmap
    image[4 * bs:4 * bs + len(catalog)] = catalog
    image[(first_free - 1) * bs:(first_free - 1) * bs + len(link)] = link
    image[1024:1536] = image[-1024:-512] = vh
    return image


FAT_MB = 128


def fat_volume(directory, start):
    """A FAT32 volume at sector start with the files of a directory."""
    total = FAT_MB * (1 << 20) // SECTOR
    per_cluster, reserved = 2, 32
    size = per_cluster * SECTOR
    fat_sectors = (total // per_cluster + 2) * 4 // SECTOR + 1
    first_data = reserved + 2 * fat_sectors
    clusters = (total - first_data) // per_cluster
    assert clusters >= 65525, "too small for FAT32"
    label = b"PIBOOT     "
    fat = [0x0FFFFFF8, 0x0FFFFFFF, 0x0FFFFFFF]      # 2: the root directory
    day, noon = (2026 - 1980) << 9 | 1 << 5 | 1, 12 << 11
    root = struct.pack("<11sB14x", label, 8).ljust(32, b"\0")
    data = bytearray()
    for name in sorted(os.listdir(directory)):
        base, _, ext = name.upper().partition(".")
        base, ext = base[:8], ext[:3]       # LICENCE.broadcom: LICENCE.BRO
        with open(os.path.join(directory, name), "rb") as f:
            content = f.read()
        count = (len(content) + size - 1) // size
        first = len(fat) if count else 0
        fat += [len(fat) + n + 1 for n in range(count)]
        if count:
            fat[-1] = 0x0FFFFFFF
        data += content.ljust(count * size, b"\0")
        root += struct.pack("<8s3sBBBHHHHHHHI", base.ljust(8).encode(),
                            ext.ljust(3).encode(), 0x20, 0, 0, noon, day, day,
                            first >> 16, noon, day, first & 0xFFFF,
                            len(content))
    assert len(root) < size and len(fat) <= clusters + 2, "too many files"

    image = bytearray(FAT_MB << 20)
    boot = struct.pack("<3s8sHBHBHHBHHHII", b"\xeb\x58\x90", b"MSWIN4.1",
                       SECTOR, per_cluster, reserved, 2, 0, 0, 0xF8, 0, 63,
                       255, start, total)
    boot += struct.pack("<IHHIHH12xBBBI11s8s", fat_sectors, 0, 0, 2, 1, 6,
                        0x80, 0, 0x29, 0x1504, label, b"FAT32   ")
    boot = boot.ljust(510, b"\0") + b"\x55\xaa"
    info = struct.pack("<I480xIII12xI", 0x41615252, 0x61417272,
                       clusters + 2 - len(fat), len(fat), 0xAA550000)
    for at in (0, 6):
        image[at * SECTOR:(at + 1) * SECTOR] = boot
        image[(at + 1) * SECTOR:(at + 2) * SECTOR] = info
    table = struct.pack(f"<{len(fat)}I", *fat)
    for at in (reserved, reserved + fat_sectors):
        image[at * SECTOR:at * SECTOR + len(table)] = table
    at = first_data * SECTOR
    image[at:at + len(root)] = root
    image[at + size:at + size + len(data)] = data
    return image


def entry(kind, start, count):
    return struct.pack("<B3sB3sII", 0, b"\xfe\xff\xff", kind, b"\xfe\xff\xff",
                       start, count)


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--system", required=True, help="decrypted HFSX image")
    ap.add_argument("--data-mb", type=int, default=64,
                    help="size of the data partition (default: 64, at most 128)")
    ap.add_argument("--time-zone", default=time_zone(), metavar="ZONE",
                    help="such as Europe/Paris (default: %(default)s)")
    ap.add_argument("--boot", metavar="DIR",
                    help="also a boot partition with this directory's files")
    ap.add_argument("--output", "-o", required=True)
    args = ap.parse_args()

    data = data_volume(args.data_mb, args.time_zone)
    parts, start, boot = [], START, None
    if args.boot:
        boot = fat_volume(args.boot, start)
        parts.append((0x0C, start, len(boot) // SECTOR))
        start += len(boot) // SECTOR
    for bytes_ in (os.path.getsize(args.system), len(data)):
        count = (bytes_ + SECTOR - 1) // SECTOR
        parts.append((0xAF, start, count))
        start += (count + START - 1) // START * START

    size = 1 << 20
    while size < start * SECTOR:        # QEMU wants a power of two
        size *= 2
    mbr = bytearray(SECTOR)
    for i, (kind, first, count) in enumerate(parts):
        mbr[446 + 16 * i:462 + 16 * i] = entry(kind, first, count)
    mbr[510:512] = b"\x55\xaa"
    with open(args.output, "wb") as out:
        out.truncate(size)
        out.write(mbr)
        if boot:
            out.seek(parts[0][1] * SECTOR)
            out.write(boot)
        out.seek(parts[-2][1] * SECTOR)
        with open(args.system, "rb") as src:
            shutil.copyfileobj(src, out, 1 << 20)
        out.seek(parts[-1][1] * SECTOR)
        out.write(data)
    print(f"Wrote {args.output}: {size >> 20} MiB")


if __name__ == "__main__":
    main()
