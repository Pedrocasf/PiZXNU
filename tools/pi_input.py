#!/usr/bin/env python3
"""Turn touches and button presses into the console commands PiZXNU reads.

    pi_input.py "SECONDS:ACTION[;SECONDS:ACTION...]"

Prints SECONDS=HEX,... : what to send over the console, and when. Actions:
    home, power, volup, voldown     press a button briefly
    tap X Y                         touch a point
    swipe X1 Y1 X2 Y2               slide a finger in 0.4 s
    slide X1 Y1 X2 Y2 DURATION      the same in DURATION seconds
    type TEXT                       type it on a keyboard (no ";" in it)
    key NAME                        enter, escape, backspace, tab, delete,
                                    left, right, up, down; "cmd-a" and the like
    turn HOW                        the screen: auto (as the app is), 0, 90,
                                    180 or 270 degrees clockwise
    unplug                          the keyboard; iOS shows its own again
Points are in iOS's screen pixels: 320 across, 480 down, from the top left.
The commands are described in xnu/pexpert/pexpert/arm/console_input.h.
"""
import sys
import unicodedata

WIDTH, HEIGHT = 320, 480
BUTTONS = {"home": 0x40, "power": 0x30, "volup": 0xE9, "voldown": 0xEA}
TURNS = ("0", "90", "180", "270", "auto")
PRESS = 0.1         # seconds between down and up
STEP = 0.025        # and between two points of a slide


def touch(x, y, down):
    def scale(v, size):
        return max(0, min(0xFFFF, int(v * 65536 / size)))
    return b"\x10%c%04x%04x" % (b"t" if down else b"u", scale(x, WIDTH), scale(y, HEIGHT))


def key(usage, down):
    return b"\x10k%04x%d" % (usage, down)


KEYS = {"enter": 0x28, "escape": 0x29, "backspace": 0x2A, "tab": 0x2B, "delete": 0x4C,
        "right": 0x4F, "left": 0x50, "down": 0x51, "up": 0x52}
SHIFT, OPTION, COMMAND = 0xE1, 0xE2, 0xE3
# What iOS takes for a US keyboard: the plain and shifted characters from usage 4 on.
PLAIN = "abcdefghijklmnopqrstuvwxyz1234567890\n\0\0\t -=[]\\\0;'`,./"
SHIFTED = "ABCDEFGHIJKLMNOPQRSTUVWXYZ!@#$%^&*()\0\0\0\0\0_+{}|\0:\"~<>?"


# Accents: Option and this key, then the letter. The keys are for the combining marks.
ACCENTS = {"\u0301": "e", "\u0300": "`", "\u0302": "i", "\u0303": "n", "\u0308": "u"}
OPTIONS = {"\u00e7": (6, OPTION), "\u00c7": (6, OPTION, SHIFT)}


def hit(usage, *modifiers):
    """Press and release a key of the keyboard."""
    def one(u, down):
        return b"\x10h%04x%d" % (u, down)
    return b"".join([one(m, True) for m in modifiers] + [one(usage, True), one(usage, False)] +
                    [one(m, False) for m in reversed(modifiers)])


def character(c):
    if c != "\0" and c in PLAIN:
        return hit(4 + PLAIN.index(c))
    if c != "\0" and c in SHIFTED:
        return hit(4 + SHIFTED.index(c), SHIFT)
    if c in OPTIONS:
        return hit(*OPTIONS[c])
    letter, *marks = unicodedata.normalize("NFD", c)
    if len(marks) == 1 and marks[0] in ACCENTS:
        return hit(4 + PLAIN.index(ACCENTS[marks[0]]), OPTION) + character(letter)
    raise ValueError


def expand(script):
    """The (seconds, bytes) to send, in order."""
    out = []
    for part in filter(None, (p.strip() for p in script.split(";"))):
        when, _, action = part.partition(":")
        try:
            t = float(when)
            if action.startswith("type "):
                out += [(t + 0.06 * i, character(c)) for i, c in enumerate(action[5:])]
                continue
            name, *args = action.split()
            if name == "unplug" and not args:
                out.append((t, b"\x10h00000"))
                continue
            if name == "turn":
                out.append((t, b"\x10r%d" % TURNS.index(args[0])))
                continue
            if name == "key":
                modifier, _, letter = args[0].rpartition("-")
                if modifier not in ("", "cmd"):
                    raise ValueError
                usage = KEYS[letter] if letter in KEYS else 4 + PLAIN.index(letter)
                out.append((t, hit(usage, *[COMMAND] * bool(modifier))))
                continue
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
        except (ValueError, KeyError, IndexError):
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
