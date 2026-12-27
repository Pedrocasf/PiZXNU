#!/usr/bin/env python3
"""Add up the samples of a kernel started with the boot argument profile=1.

    profile.py LOG [--from SECONDS] [--to SECONDS] [--process ID] [--top N]
               [--timeline SECONDS] [--symbols KERNEL] [--callers FUNCTION]

LOG is what tools/piload printed. The times count from its first sample, at
100 samples a second. Samples in the kernel go by its function; the others by
the page of the program counter, or with --exact by the counter itself.
"""
import argparse
import bisect
import collections
import re
import subprocess

p = argparse.ArgumentParser(description=__doc__,
                            formatter_class=argparse.RawDescriptionHelpFormatter)
p.add_argument("log")
p.add_argument("--from", dest="start", type=float, default=0)
p.add_argument("--to", type=float, default=1e9)
p.add_argument("--process", type=int)
p.add_argument("--top", type=int, default=30)
p.add_argument("--timeline", type=float)
p.add_argument("--symbols", default="build/xnu/obj/DEVELOPMENT_ARM_BCM2835/mach_kernel.sys")
p.add_argument("--callers")
p.add_argument("--thread", type=lambda x: int(x, 16))
p.add_argument("--threads", action="store_true")
p.add_argument("--exact", action="store_true")
args = p.parse_args()

names = []
for line in subprocess.run(["tools/prefix/bin/arm-apple-darwin10-nm", args.symbols],
                           capture_output=True, text=True).stdout.splitlines():
    part = line.split()
    if len(part) == 3 and part[1] in "tT":
        names.append((int(part[0], 16), part[2]))
names.sort()
starts = [a for a, _ in names]


def place(pc, user):
    if user:
        return "user %08x" % (pc if args.exact else pc & ~0xFFF)
    at = bisect.bisect_right(starts, pc) - 1
    return names[at][1] if at >= 0 else "%08x" % pc


samples = [(int(m[1]), m[2].decode(), *(int(x or b"0", 16) for x in m.groups()[2:]))
           for m in re.finditer(rb"PF (\d+) ([iuk]) (\w+) (\w+) (\w+) (\w+)(?: (\w+))?\r?\n",
                                open(args.log, "rb").read())]
print(len(samples), "samples,", len(samples) / 100, "s")
shown = [(n, int(m[2])) for n, m in enumerate(re.finditer(
    rb"PF \d+ [^\n]*\n|(PP) (\d+)\r?\n", open(args.log, "rb").read())) if m[1]]
shown = [(n - i, k) for i, (n, k) in enumerate(shown)
         if args.start <= (n - i) / 100 <= args.to]
if len(shown) > 1 and shown[-1][0] > shown[0][0]:
    print("%.1f pictures a second" % ((shown[-1][1] - shown[0][1]) * 100 /
                                      (shown[-1][0] - shown[0][0])))
samples = samples[int(args.start * 100):int(min(args.to * 100, len(samples)))]

if args.timeline:
    step = int(args.timeline * 100)
    for i in range(0, len(samples), step):
        part = samples[i:i + step]
        count = collections.Counter((s[0], s[1]) if s[1] != "i" else "idle" for s in part)
        print("%6.0f s " % (args.start + i / 100), "  ".join(
            "%s %d%%" % (k if k == "idle" else "%d%s" % k, 100 * n / len(part))
            for k, n in count.most_common(6)))
    raise SystemExit

if args.process is not None:
    samples = [s for s in samples if s[0] == args.process]
if args.thread is not None:
    samples = [s for s in samples if s[6] == args.thread]
total = len(samples) or 1
if args.threads:
    count = collections.Counter("%5d thread %08x %s" % (s[0], s[6], s[1]) for s in samples)
elif args.callers:
    count = collections.Counter(
        "%s <- user %08x" % (place(s[3], False), s[4]) for s in samples
        if s[1] == "k" and place(s[2], False) == args.callers)
else:
    count = collections.Counter(
        "%5d %s" % (s[0], "idle" if s[1] == "i" else place(s[2], s[1] == "u"))
        for s in samples)
for what, n in count.most_common(args.top):
    print("%5.1f%% %6d  %s" % (100 * n / total, n, what))
