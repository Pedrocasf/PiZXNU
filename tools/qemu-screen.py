#!/usr/bin/env python3
"""Save what a QEMU guest's screen shows, at given times after its start.

usage: qemu-screen.py MONITOR-SOCKET DIRECTORY SECONDS...
Writes DIRECTORY/screen-<seconds>.ppm for each time.
"""
import os
import socket
import sys
import time

path, directory, times = sys.argv[1], sys.argv[2], sorted(map(int, sys.argv[3:]))
start = time.monotonic()
for t in times:
    out = os.path.join(directory, f"screen-{t}.ppm")
    if os.path.exists(out):
        os.unlink(out)
monitor = socket.socket(socket.AF_UNIX)
while True:
    try:
        monitor.connect(path)
        break
    except OSError:
        if time.monotonic() - start > 10:
            sys.exit("qemu-screen: no monitor at " + path)
        time.sleep(0.1)
for t in times:
    time.sleep(max(0, start + t - time.monotonic()))
    out = os.path.join(directory, f"screen-{t}.ppm")
    try:
        monitor.sendall(f"screendump {out}\n".encode())
        monitor.settimeout(1)
        while monitor.recv(4096):
            pass
    except socket.timeout:
        continue
    except OSError:
        break       # QEMU is gone
