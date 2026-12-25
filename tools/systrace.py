#!/usr/bin/env python3
"""Add names to the kernel's system call trace (boot argument systrace=1 or 2).

usage: systrace.py [serial.log]
"""
import os
import re
import sys

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "xnu")


def syscall_names():
    names = {}
    with open(os.path.join(ROOT, "bsd/kern/syscalls.master")) as f:
        for line in f:
            m = re.match(r"(\d+)\s+\S+\s+\S+\s+\{\s*[\w\s]*?[\s*](\w+)\(", line)
            if m and int(m[1]) not in names:
                names[int(m[1])] = m[2]
    return names


def trap_names():
    names = {}
    with open(os.path.join(ROOT, "osfmk/kern/syscall_sw.c")) as f:
        for line in f:
            m = re.match(r"/\*\s*(\d+)\s*\*/\s*MACH_TRAP\((\w+)", line)
            if m:
                names[int(m[1])] = m[2]
    return names


def main():
    calls, traps = syscall_names(), trap_names()
    sys.stdin.reconfigure(errors="replace")      # crash reports can hold any bytes
    src = open(sys.argv[1], errors="replace") if len(sys.argv) > 1 else sys.stdin
    for line in src:
        line = line.replace("\r", "").rstrip("\n")
        m = re.search(r"(SC|MT)([<>]) (\S+) (\d+)", line)
        if m:
            name = (calls if m[1] == "SC" else traps).get(int(m[4]), "?")
            line = line[:m.end()] + ":" + name + line[m.end():]
        print(line)


if __name__ == "__main__":
    main()
