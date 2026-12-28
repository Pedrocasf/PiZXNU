#!/usr/bin/env python3
"""Puts a ramdisk after a PiBoot image, for tools/piload.

    append-ramdisk.py piboot.elf piboot.img ramdisk.img output.img

PiBoot looks for it where its own image ends in memory, which can be a little
after the file's end: see PIBOOT_APPENDED_RAMDISK in boot/piboot/main.c."""
import struct
import subprocess
import sys

elf, image, ramdisk, output = sys.argv[1:]
symbols = subprocess.run(["llvm-nm", elf], check=True, capture_output=True,
                         text=True).stdout
end = next(int(line.split()[0], 16) for line in symbols.splitlines()
           if line.split()[-1] == "__image_end") - 0x8000
with open(image, "rb") as f:
    head = f.read()
with open(ramdisk, "rb") as f:
    disk = f.read()
if len(head) > end:
    sys.exit("append-ramdisk: the image is longer than its program says")
size = len(disk)
whole = (head.ljust(end, b"\0") +
         struct.pack("<4sIII", b"PZRD", size, size ^ 0xFFFFFFFF, 0) + disk)
if len(whole) > 64 << 20:
    sys.exit("append-ramdisk: more than the 64 MB that PiBoot receives")
with open(output, "wb") as f:
    f.write(whole)
print(f"Wrote {output}: {len(whole)} bytes")
