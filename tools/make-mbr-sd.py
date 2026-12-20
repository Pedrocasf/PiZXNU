#!/usr/bin/env python3
"""Wrap an HFS+ image in a test MBR disk with two primary partitions.

The image has:

    partition 1  FAT32 LBA (0x0c), empty, for layout purposes
    partition 2  Apple HFS+ (0xaf), containing the supplied HFS+ volume

The FAT partition is deliberately empty: this image is for the kernel's MBR
partition and HFS+ mount tests, not a bootable Raspberry Pi card.  The file
is padded to a power-of-two size because QEMU's SD card model requires it.
"""

import argparse
import os
import struct
import sys

SECTOR_SIZE = 512
SECTORS_PER_MIB = 1024 * 1024 // SECTOR_SIZE


def next_power_of_two(value):
    size = 1
    while size < value:
        size <<= 1
    return size


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--hfs", required=True, help="input HFS+ image")
    ap.add_argument("--output", "-o", required=True, help="output MBR disk image")
    ap.add_argument("--fat-start-mb", type=int, default=1,
                    help="FAT partition start in MiB (default: 1)")
    ap.add_argument("--fat-size-mb", type=int, default=1,
                    help="FAT partition size in MiB (default: 1)")
    ap.add_argument("--hfs-start-mb", type=int, default=2,
                    help="HFS+ partition start in MiB (default: 2)")
    args = ap.parse_args()

    hfs_size = os.path.getsize(args.hfs)
    if hfs_size < 1024:
        raise SystemExit("HFS image is too small to contain a volume header")
    hfs_sectors = (hfs_size + SECTOR_SIZE - 1) // SECTOR_SIZE

    fat_start = args.fat_start_mb * SECTORS_PER_MIB
    fat_count = args.fat_size_mb * SECTORS_PER_MIB
    hfs_start = args.hfs_start_mb * SECTORS_PER_MIB

    if fat_start < 1 or fat_count == 0 or hfs_start < 1:
        raise SystemExit("partition starts and sizes must be non-zero")
    if fat_start + fat_count > hfs_start:
        raise SystemExit("FAT partition overlaps the HFS+ partition")

    needed = (hfs_start + hfs_sectors) * SECTOR_SIZE
    disk_size = next_power_of_two(max(needed, 8 * 1024 * 1024))

    mbr = bytearray(SECTOR_SIZE)
    # CHS fields are marked LBA-only; the MBR LBA fields carry the real layout.
    lba_only = b"\xfe\xff\xff"
    struct.pack_into("<B3sB3sII", mbr, 446,
                     0x80, lba_only, 0x0C, lba_only, fat_start, fat_count)
    struct.pack_into("<B3sB3sII", mbr, 462,
                     0x00, lba_only, 0xAF, lba_only, hfs_start, hfs_sectors)
    mbr[510:512] = b"\x55\xAA"

    with open(args.output, "wb") as out:
        out.truncate(disk_size)
        out.seek(0)
        out.write(mbr)
        with open(args.hfs, "rb") as src:
            out.seek(hfs_start * SECTOR_SIZE)
            while True:
                chunk = src.read(1024 * 1024)
                if not chunk:
                    break
                out.write(chunk)

    print(f"Wrote {args.output}: {disk_size} bytes, MBR partitions "
          f"1=FAT32@LBA{fat_start}+{fat_count}, "
          f"2=HFS+@LBA{hfs_start}+{hfs_sectors}")


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError) as exc:
        print(f"make-mbr-sd: {exc}", file=sys.stderr)
        sys.exit(1)
