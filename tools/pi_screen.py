"""The Pi's screen, as the kernel sends it over the console.

xnu/pexpert/pexpert/arm/console_screen.h says how. tools/piload --screen FILE
keeps FILE, a PNG, up to date; the window of --touch has its own copy of this
in tools/piload.ps1.
"""
import os
import struct
import zlib

WIDTH, HEIGHT, TILE = 320, 480, 16
COLUMNS, TILES = WIDTH // TILE, WIDTH * HEIGHT // TILE // TILE
TILE_BYTES = TILE * TILE * 2
EVERY = 2                               # seconds; the Pi stops after 6 without


def command(wanted):
    """0: stop, 1: go on, 2: send all of it."""
    return b"\x10s%08x" % wanted


class Screen:
    def __init__(self):
        self.pixels = bytearray(WIDTH * HEIGHT * 2)     # 5, 6 and 5 bits
        self.changed, self.turn = False, 0
        self.parts = self.bytes = self.bad = 0

    def feed(self, part):
        """Take one part; false if it is damaged."""
        try:
            count = struct.unpack_from("<H", part)[0]
            turn = count >> 12 & 3
            more, count = count & 0x8000, count & 0x0FFF
            tiles = struct.unpack_from("<%dH" % count, part, 2)
            unpacker = zlib.decompressobj(-15)
            data = unpacker.decompress(part[2 + 2 * count:], count * TILE_BYTES + 1)
        except (struct.error, zlib.error):
            data, count, tiles, more = b"", 1, (), 0
        if len(data) != count * TILE_BYTES or any(t >= TILES for t in tiles):
            self.bad += 1
            return False
        at = 0
        for tile in tiles:
            to = (tile // COLUMNS * TILE * WIDTH + tile % COLUMNS * TILE) * 2
            for _ in range(TILE):
                self.pixels[to:to + TILE * 2] = data[at:at + TILE * 2]
                to += WIDTH * 2
                at += TILE * 2
        self.turn = turn                # quarters clockwise; the PNG is as iOS draws
        self.parts += 1
        self.bytes += len(part)
        self.changed = not more         # only whole pictures are shown
        return True

    def rgb(self):
        out = bytearray(WIDTH * HEIGHT * 3)
        values = struct.unpack("<%dH" % (WIDTH * HEIGHT), self.pixels)
        five = [v << 3 | v >> 2 for v in range(32)]
        six = [v << 2 | v >> 4 for v in range(64)]
        out[0::3] = bytes(five[p >> 11] for p in values)
        out[1::3] = bytes(six[p >> 5 & 63] for p in values)
        out[2::3] = bytes(five[p & 31] for p in values)
        return bytes(out)

    def save(self, path):
        """Write a PNG, in one step for whoever is looking at it."""
        rgb, row = self.rgb(), WIDTH * 3
        lines = b"".join(b"\0" + rgb[i:i + row] for i in range(0, len(rgb), row))

        def chunk(kind, data):
            return struct.pack(">I", len(data)) + kind + data + \
                struct.pack(">I", zlib.crc32(kind + data))
        with open(path + ".new", "wb") as f:
            f.write(b"\x89PNG\r\n\x1a\n" +
                    chunk(b"IHDR", struct.pack(">IIBBBBB", WIDTH, HEIGHT, 8, 2, 0, 0, 0)) +
                    chunk(b"IDAT", zlib.compress(lines, 1)) + chunk(b"IEND", b""))
        os.replace(path + ".new", path)
        self.changed = False
