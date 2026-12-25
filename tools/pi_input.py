#!/usr/bin/env python3
"""Turn touches and button presses into the console commands PiZXNU reads.

    pi_input.py "SECONDS:ACTION[;SECONDS:ACTION...]"

Prints SECONDS=HEX,... : what to send over the console, and when. Actions:
    home, power, volup, voldown     press a button briefly
    tap X Y                         touch a point
    swipe X1 Y1 X2 Y2               slide a finger in 0.4 s
    slide X1 Y1 X2 Y2 DURATION      the same in DURATION seconds
Points are in iOS's screen pixels: 320 across, 480 down, from the top left.
The commands are described in xnu/pexpert/pexpert/arm/console_input.h.
"""
import sys

WIDTH, HEIGHT = 320, 480
BUTTONS = {"home": 0x40, "power": 0x30, "volup": 0xE9, "voldown": 0xEA}
PRESS = 0.1         # seconds between down and up
STEP = 0.025        # and between two points of a slide


def touch(x, y, down):
    def scale(v, size):
        return max(0, min(0xFFFF, int(v * 65536 / size)))
    return b"\x10%c%04x%04x" % (b"t" if down else b"u", scale(x, WIDTH), scale(y, HEIGHT))


def key(usage, down):
    return b"\x10k%04x%d" % (usage, down)


def expand(script):
    """The (seconds, bytes) to send, in order."""
    out = []
    for part in filter(None, (p.strip() for p in script.split(";"))):
        when, _, action = part.partition(":")
        try:
            t = float(when)
            name, *args = action.split()
            args = [float(a) for a in args]
            if name in BUTTONS and not args:
                out += [(t, key(BUTTONS[name], True)), (t + PRESS, key(BUTTONS[name], False))]
                continue
            if name == "tap":
                (x1, y1), took = args, PRESS
                x2, y2 = x1, y1
            elif name == "swipe":
                (x1, y1, x2, y2), took = args, 0.4
            elif name == "slide":
                x1, y1, x2, y2, took = args
            else:
                raise ValueError
        except ValueError:
            raise SystemExit("bad input %r; see tools/pi_input.py" % part)
        steps = max(1, round(took / STEP)) if (x1, y1) != (x2, y2) else 1
        for i in range(steps):
            f = i / steps
            out.append((t + took * f, touch(x1 + (x2 - x1) * f, y1 + (y2 - y1) * f, True)))
        out.append((t + took, touch(x2, y2, False)))
    return sorted(out, key=lambda e: e[0])


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    print(",".join("%.3f=%s" % (t, data.hex()) for t, data in expand(sys.argv[1])))
