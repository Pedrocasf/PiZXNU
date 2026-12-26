#!/usr/bin/env python3
"""Send a kernel (or a new PiBoot) to PiBoot's load window, then show the console.

    piload.py [--port PORT] [--piboot] [--no-monitor] [--input SCRIPT] [--net] FILE
    piload.py [--port PORT] [--input SCRIPT] [--net] --attach

FILE is a Mach-O kernel (build/mach_kernel.early) or, with --piboot, a PiBoot
image (build/kernel.img). PORT is a serial device such as /dev/ttyACM0 (the
Pi's USB console) or /dev/ttyUSB0 (a GPIO UART adapter), or unix:PATH for a
QEMU "-serial unix:PATH,server" socket. It defaults to the first
/dev/ttyACM* device.

If the Pi is already running a PiZXNU kernel, piload asks it to reset (it
sends "PZXR"), waits for PiBoot's load window and sends the file. Protocol:
see boot/piboot/loader.c. Needs only the Python standard library.
--attach sends no kernel, it shows the console of the one that runs.
--input presses buttons and touches the screen; see tools/pi_input.py.
--net shares this computer's network with the Pi; see tools/pi_net.py.
The Pi has no clock, so piload tells it the time (UTC) every 10 seconds.
On Windows (and from WSL) use tools/piload.ps1 / tools/piload instead.
"""
import argparse
import glob
import os
import select
import socket
import struct
import sys
import termios
import time
import tty
import zlib

sys.dont_write_bytecode = True
import pi_input  # noqa: E402
import pi_net  # noqa: E402
import pi_screen  # noqa: E402

READY = b"PZXL-READY\n"


class Link:
    """A serial device or a unix socket that can vanish and come back."""

    def __init__(self, spec, baud):
        self.spec, self.baud, self.fd, self.sock = spec, baud, None, None
        self.early = b""

    def path(self):
        if self.spec:
            return self.spec
        ports = sorted(glob.glob("/dev/ttyACM*"))
        return ports[0] if ports else None

    def open(self, timeout):
        end = time.time() + timeout
        while True:
            try:
                self._open()
                return True
            except OSError:
                if time.time() > end:
                    return False
                time.sleep(0.2)

    def _open(self):
        p = self.path()
        if p is None:
            raise OSError("no port")
        if p.startswith("unix:"):
            s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
            s.connect(p[5:])
            s.setblocking(False)
            self.sock, self.fd = s, s.fileno()
            return
        fd = os.open(p, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
        try:
            attrs = termios.tcgetattr(fd)
            tty.setraw(fd)
            attrs = termios.tcgetattr(fd)
            speed = getattr(termios, "B%d" % self.baud)
            attrs[4] = attrs[5] = speed
            attrs[2] |= termios.CLOCAL | termios.CREAD | termios.HUPCL
            termios.tcsetattr(fd, termios.TCSANOW, attrs)
        except termios.error:
            os.close(fd)
            raise OSError("not a tty")
        self.fd = fd

    def close(self):
        if self.sock:
            self.sock.close()
        elif self.fd is not None:
            os.close(self.fd)
        self.fd = self.sock = None
        self.early = b""

    def read(self, timeout):
        """Bytes available within timeout; b"" if none; raises OSError if gone."""
        if self.fd is None:
            raise OSError("closed")
        if self.early:
            data, self.early = self.early, b""
            return data
        r, _, _ = select.select([self.fd], [], [], timeout)
        if not r:
            return b""
        return self._read()

    def _read(self):
        data = os.read(self.fd, 65536)
        if not data:
            raise OSError("port closed")
        return data

    def write(self, data):
        """Reads meanwhile: the other end may be waiting for that."""
        view = memoryview(data)
        while view:
            r, w, _ = select.select([self.fd], [self.fd], [], 5)
            if r:
                self.early += self._read()
            if not w:
                if r:
                    continue
                raise OSError("write timed out")
            n = os.write(self.fd, view[:4096])
            view = view[n:]


class Relay(Link):
    """What tools/piload.ps1 connects to, for a serial port of Windows's.

    It sends what the port says as it is. In the other direction every write
    goes with its length before it, so that piload.ps1 can put its own
    commands between two of them.
    """

    def __init__(self):
        super().__init__("relay", 0)
        self.server = socket.create_server(("127.0.0.1", 0), backlog=1)
        self.secret = os.urandom(16).hex()
        print("%d %s" % (self.server.getsockname()[1], self.secret), flush=True)

    def accept(self):
        self.server.settimeout(300)
        while True:
            s, _ = self.server.accept()
            s.settimeout(5)
            try:
                if s.recv(32, socket.MSG_WAITALL).decode("latin-1") == self.secret:
                    break
            except OSError:
                pass
            s.close()
        self.server.close()
        s.setblocking(False)
        s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        self.sock, self.fd = s, s.fileno()

    def write(self, data):
        super().write(struct.pack("<I", len(data)) + data)

    def close(self):
        super().close()
        sys.exit(0)                     # piload.ps1 has ended


class Console:
    """Prints what the Pi says, minus protocol chatter, and collects lines."""

    def __init__(self):
        self.buf = b""

    def feed(self, data):
        self.buf += data
        lines = []
        while b"\n" in self.buf:
            line, self.buf = self.buf.split(b"\n", 1)
            line += b"\n"
            lines.append(line)
            if not line.rstrip(b"\r\n").startswith(b"PZXL-READY"):
                sys.stdout.buffer.write(line)
        sys.stdout.flush()
        return lines


def wait_line(link, con, prefixes, timeout):
    end = time.time() + timeout
    while time.time() < end:
        for line in con.feed(link.read(0.1)):
            s = line.strip()
            for p in prefixes:
                if s.startswith(p):
                    return s.decode("latin-1")
    return None


def note(msg):
    sys.stderr.write("[piload] %s\n" % msg)
    sys.stderr.flush()


def deliver(link, con, kind, payload):
    hdr = b"PZXL" + struct.pack("<III", kind, len(payload), zlib.crc32(payload) & 0xFFFFFFFF)
    reset_sent = False
    deadline = time.time() + 60
    while time.time() < deadline:
        try:
            if link.fd is None and not link.open(1):
                continue
            got = wait_line(link, con, [b"PZXL-READY"], 1.5)
            if got is None:
                if not reset_sent:
                    note("no load window; asking the running kernel to reset")
                    link.write(b"PZXR")
                    reset_sent = True
                continue
            link.write(hdr)
            got = wait_line(link, con, [b"PZXL-GO", b"PZXL-NO"], 5)
            if got is None or got.startswith("PZXL-NO"):
                note("PiBoot refused the header: %s" % got)
                continue
            t0 = time.time()
            link.write(payload)
            got = wait_line(link, con, [b"PZXL-OK", b"PZXL-BAD"], 30 + len(payload) / 5000)
            if got == "PZXL-OK":
                dt = max(time.time() - t0, 1e-3)
                note("sent %d bytes in %.1f s (%.0f KB/s)" % (len(payload), dt, len(payload) / dt / 1024))
                return True
            note("transfer failed: %s; retrying" % got)
        except OSError:
            link.close()  # USB replug (reset): reopen on the next pass
    note("gave up after 60 s: is PiBoot with the loader on the SD card?")
    return False


def monitor(link, con, inputs, net=False, net_log=False, net_echo=False, net_https=False,
            net_apps=False, screen_file=None):
    screen = pi_screen.Screen() if screen_file else None
    screen_next, screen_saved, screen_ask = 0, 0, 2
    https, hosts = None, {}
    if net_https:
        import pi_https
        https = pi_https.Https(pi_net.server_name, note)
        hosts[pi_https.HOME] = https.page
        note("https: to have iOS trust this computer, open http://pi.home in its Safari")
    if net_apps:
        import pi_apps
        hosts[pi_apps.HOST] = pi_apps.Apps(note).page
        note("apps: Weather and Stocks get their data from Open-Meteo and Yahoo Finance")
    note("console; Ctrl-] quits")
    stdin_tty = os.isatty(0)
    old = termios.tcgetattr(0) if stdin_tty else None
    start = clock_next = time.monotonic()
    out = []                            # frames for the Pi, sent together
    router = pi_net.Router(lambda frame: out.append(pi_net.pack_frame(frame)),
                           note if net_log else None,
                           {7: pi_net.echo} if net_echo else None, https, hosts) if net else None
    frames, link_next = pi_net.Frames(), start
    if stdin_tty:
        tty.setraw(0)
    try:
        while True:
            if link.fd is None:
                if not link.open(0.5):
                    continue
                note("port is back")
                screen_ask, screen_next = 2, 0
            fds = [link.fd] + ([0] if stdin_tty else [])
            wait = 0.25 if screen else 0.5
            if router:
                fds.append(router)
                wait = 0.1
            if inputs:
                wait = max(0, min(wait, start + inputs[0][0] - time.monotonic()))
            r, _, _ = select.select(fds, [], [], 0 if link.early else wait)
            try:
                if time.monotonic() >= clock_next:
                    link.write(b"\x10c%08x" % int(time.time() + 0.5))
                    clock_next = time.monotonic() + (2 if net else 10)
                if router and time.monotonic() >= link_next:
                    link.write(pi_net.link_command(1))
                    link_next = time.monotonic() + pi_net.LINK_EVERY
                if screen and time.monotonic() >= screen_next:
                    link.write(pi_screen.command(screen_ask))
                    screen_ask, screen_next = 1, time.monotonic() + pi_screen.EVERY
                if screen and screen.changed and time.monotonic() - screen_saved >= 0.25:
                    screen.save(screen_file)
                    screen_saved = time.monotonic()
                if inputs and time.monotonic() >= start + inputs[0][0]:
                    link.write(inputs.pop(0)[1])
                if link.fd in r or link.early:
                    data = link.read(0)
                    if router or screen:
                        got, data = frames.feed(data)
                        for frame in got if router else ():
                            router.receive(frame)
                        if screen:
                            for part in frames.screen:
                                if not screen.feed(part):
                                    screen_ask, screen_next = 2, 0
                        frames.screen.clear()
                    sys.stdout.buffer.write(data.replace(b"\n", b"\r\n") if stdin_tty else data)
                    sys.stdout.flush()
                if router:
                    router.poll()
                    if out:
                        link.write(b"".join(out))
                        out.clear()
                if 0 in r:
                    k = os.read(0, 64)
                    if b"\x1d" in k:
                        return
                    link.write(k)
            except OSError:
                link.close()
                note("port went away (USB re-enumeration?); waiting")
    finally:
        if screen:
            note("screen: %d parts, %d KB, %d damaged" % (screen.parts, screen.bytes // 1024,
                                                          screen.bad + frames.bad))
            try:
                if link.fd is not None:
                    link.write(pi_screen.command(0))
            except OSError:
                pass
        if router:
            router.close()
            try:
                if link.fd is not None:
                    link.write(pi_net.link_command(0))
            except OSError:
                pass
        if old:
            termios.tcsetattr(0, termios.TCSADRAIN, old)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("file", nargs="?")
    ap.add_argument("--attach", action="store_true", help="send no kernel, only show the console")
    ap.add_argument("--input", default="", help='"SECONDS:ACTION;...", as "5:home;7:tap 160 240"')
    ap.add_argument("--net", action="store_true", help="share this computer's network with the Pi")
    ap.add_argument("--net-log", action="store_true", help="and say what it connects to")
    ap.add_argument("--net-https", action="store_true",
                    help="and do modern https for iOS: this computer then sees the contents (tools/pi_https.py)")
    ap.add_argument("--net-apps", action="store_true",
                    help="and give Weather and Stocks data, from Open-Meteo and Yahoo Finance (tools/pi_apps.py)")
    ap.add_argument("--net-echo", action="store_true", help="and answer the test in user/systest.c")
    ap.add_argument("--screen", metavar="FILE", help="keep the screen's picture in this PNG")
    ap.add_argument("--relay", action="store_true", help="for tools/piload.ps1")
    ap.add_argument("--port", help="serial device or unix:PATH (default: first /dev/ttyACM*)")
    ap.add_argument("--baud", type=int, default=115200, help="for a GPIO UART adapter")
    ap.add_argument("--piboot", action="store_true", help="FILE is a PiBoot kernel.img, not a Mach-O kernel")
    ap.add_argument("--no-monitor", action="store_true", help="exit once the file is sent")
    a = ap.parse_args()
    a.net = a.net or a.net_log or a.net_echo or a.net_https or a.net_apps

    if a.relay:
        link = Relay()
        inputs = pi_input.expand(a.input)
        link.accept()
        monitor(link, Console(), inputs, a.net, a.net_log, a.net_echo, a.net_https, a.net_apps, a.screen)
        return
    if bool(a.file) == a.attach:
        ap.error("give a file, or --attach")
    inputs = pi_input.expand(a.input)
    payload = open(a.file, "rb").read() if a.file else b""
    if a.file and not a.piboot and payload[:4] != b"\xce\xfa\xed\xfe":
        sys.exit("%s is not a 32-bit Mach-O; use --piboot for a PiBoot image" % a.file)
    link, con = Link(a.port, a.baud), Console()
    note("waiting for %s" % (link.path() or "a /dev/ttyACM* port"))
    if not link.open(30):
        sys.exit("no serial port appeared")
    if a.file and not deliver(link, con, 1 if a.piboot else 0, payload):
        sys.exit(1)
    if not a.no_monitor:
        monitor(link, con, inputs, a.net, a.net_log, a.net_echo, a.net_https, a.net_apps, a.screen)


if __name__ == "__main__":
    main()
