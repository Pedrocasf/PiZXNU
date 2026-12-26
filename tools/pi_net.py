#!/usr/bin/env python3
"""A small router for the Pi, used by piload.py --net.

The kernel sends and gets Ethernet frames over the console; their form is in
xnu/pexpert/pexpert/arm/console_net.h. Frames() picks them out of what the Pi
says. Router() answers them: it gives the Pi an address (DHCP), and opens an
ordinary socket on this computer for every connection the Pi makes. So it
needs no administrator and no network driver, and nothing outside can open a
connection to the Pi. The Pi cannot reach this computer's own loopback
addresses. Run by itself, this copies a log to its output without the frames.
IPv4 only: TCP, UDP, and DNS through this computer's name server.
Needs only the Python standard library.
"""
import ipaddress
import selectors
import socket
import struct
import sys
import threading
import time
import zlib

ESCAPE = b"\x10"
FRAME_MIN, FRAME_MAX = 14, 1514
SCREEN_MAX = 17000                      # pexpert/arm/console_screen.h
LINK_EVERY = 2              # seconds between two "the network is up"

ROUTER_MAC = bytes.fromhex("02506950430a")
NETWORK = ipaddress.ip_network("10.79.0.0/24")
ROUTER, CLIENT = NETWORK[1].packed, NETWORK[2].packed
MSS = 1460
WINDOW = 65535
UDP_IDLE = 60
FIN, SYN, RST, PSH, ACK = 1, 2, 4, 8, 16


def link_command(up):
    return ESCAPE + b"l%08x" % up


def pack_frame(frame):
    return ESCAPE + b"n" + struct.pack("<H", len(frame)) + frame + \
        struct.pack("<H", zlib.crc32(frame) & 0xFFFF)


class Frames:
    """Splits what the Pi says into frames and the console's text."""

    def __init__(self):
        self.buf = b""
        self.screen = []                # parts of the picture (pi_screen.py)
        self.since = 0
        self.bad = 0

    def feed(self, data):
        frames, text = [], b""
        if self.buf and time.monotonic() - self.since > 1:
            text, self.buf = self.buf, b""      # not a frame after all
        self.buf += data
        self.since = time.monotonic()
        while self.buf:
            at = self.buf.find(ESCAPE)
            if at < 0:
                at = len(self.buf)
            text += self.buf[:at]
            self.buf = self.buf[at:]
            if len(self.buf) == 1:
                break
            size, most, kind = 0, FRAME_MAX, self.buf[1:2]
            if kind == b"s":
                most = SCREEN_MAX
            if kind in (b"n", b"s"):
                if len(self.buf) < 4:
                    break
                size = struct.unpack("<H", self.buf[2:4])[0]
            if not FRAME_MIN <= size <= most:
                text += self.buf[:1]
                self.buf = self.buf[1:]
                continue
            if len(self.buf) < size + 6:
                break
            frame = self.buf[4:4 + size]
            if self.buf[4 + size:6 + size] == struct.pack("<H", zlib.crc32(frame) & 0xFFFF):
                (frames if kind == b"n" else self.screen).append(frame)
                self.buf = self.buf[6 + size:]
            else:
                self.bad += 1
                self.buf = self.buf[1:]
        return frames, text


def checksum(data):
    """The internet checksum: the 16-bit ones' complement sum is mod 65535."""
    if len(data) & 1:
        data += b"\0"
    rest = int.from_bytes(data, "big") % 0xFFFF
    return 0xFFFF - rest if rest else 0


TLS_ALERTS = {0: "close", 10: "unexpected message", 20: "bad record", 40: "handshake failure",
              42: "bad certificate", 43: "unsupported certificate", 45: "certificate expired",
              46: "certificate unknown", 48: "unknown authority", 70: "protocol version",
              71: "insufficient security", 80: "internal error", 112: "unrecognized name"}


def server_name(hello):
    """What a TLS ClientHello asks for: (name or None, version, ciphers); or None."""
    try:
        if hello[0] != 22 or hello[5] != 1:
            return None
        version = struct.unpack(">H", hello[9:11])[0]
        at = 43 + 1 + hello[43]
        size = struct.unpack(">H", hello[at:at + 2])[0]
        ciphers = struct.unpack(">%dH" % (size // 2), hello[at + 2:at + 2 + size])
        at += 2 + size
        at += 1 + hello[at]
        name = None
        end = at + 2 + struct.unpack(">H", hello[at:at + 2])[0] if at + 2 <= len(hello) else at
        at += 2
        while at + 4 <= end:
            kind, size = struct.unpack(">HH", hello[at:at + 4])
            if kind == 0:
                length = struct.unpack(">H", hello[at + 7:at + 9])[0]
                name = hello[at + 9:at + 9 + length].decode("ascii")
            at += 4 + size
        return name, version, ciphers
    except (struct.error, IndexError, UnicodeDecodeError):
        return None


def name_server():
    try:
        with open("/etc/resolv.conf") as f:
            for line in f:
                words = line.split()
                if len(words) > 1 and words[0] == "nameserver" and ":" not in words[1]:
                    return words[1]
    except OSError:
        pass
    return None


def echo():
    """For user/systest.c: a socket that sends all back."""
    def work():
        with theirs:
            try:
                while data := theirs.recv(65536):
                    theirs.sendall(data)
            except OSError:
                pass

    ours, theirs = socket.socketpair()
    threading.Thread(target=work, daemon=True).start()
    return ours


def web(hosts, log):
    """For the router's port 80: one request, one answer, from hosts[name]:
    page(method, path, body) returns (status, type, contents)."""
    def read(pi):
        head = b""
        while b"\r\n\r\n" not in head:
            data = pi.recv(65536)
            if not data or len(head) > 65536:
                return None
            head += data
        head, _, body = head.partition(b"\r\n\r\n")
        first, *lines = head.decode("latin-1").split("\r\n")
        fields = {k.strip().lower(): v.strip() for k, _, v in (x.partition(":") for x in lines)}
        size = int(fields.get("content-length", 0))
        if not 0 <= size <= 65536:
            return None
        while len(body) < size:
            data = pi.recv(65536)
            if not data:
                return None
            body += data
        words = first.split(" ")
        host = fields.get("host", "").split(":")[0].lower()
        return host, words[0], words[1] if len(words) > 1 else "", body[:size]

    def work():
        with theirs:
            try:
                theirs.settimeout(30)
                asked = read(theirs)
                if asked is None:
                    return
                page = hosts.get(asked[0])
                status, kind, body = page(*asked[1:]) if page else \
                    ("404 Not Found", "text/plain", b"Not here\n")
                theirs.sendall(("HTTP/1.1 %s\r\nContent-Type: %s\r\nContent-Length: %d\r\n"
                                "Cache-Control: no-store\r\nConnection: close\r\n\r\n" %
                                (status, kind, len(body))).encode("ascii") + body)
            except (OSError, ValueError) as e:
                log("web: %s" % e)

    ours, theirs = socket.socketpair()
    threading.Thread(target=work, daemon=True).start()
    return ours


def allowed(address):
    a = ipaddress.ip_address(address)
    return not (a.is_loopback or a.is_multicast or a.is_link_local or
                a.is_unspecified or a.is_reserved or a in NETWORK)


class Tcp:
    """One connection of the Pi's: TCP towards the Pi, a socket to the world."""

    def __init__(self, router, key, seq, window):
        self.router, self.key = router, key
        self.rcv_nxt = (seq + 1) & 0xFFFFFFFF
        self.snd_una = self.snd_nxt = int(time.monotonic() * 64000) & 0xFFFFFFFF
        self.window = window
        self.to_pi = bytearray()        # from snd_una on
        self.to_host = bytearray()
        self.state = "connecting"       # then "syn", "open"
        self.host_eof = self.fin_sent = self.fin_acked = False
        self.pi_eof = self.host_shut = False
        self.timer, self.wait, self.tries, self.dups = None, 0.3, 0, 0
        self.recover = None             # what was sent when one got lost
        self.idle = time.monotonic()
        self.events = 0
        if key[1] == ROUTER:
            self.sock = router.services[key[2]]()
        elif key[2] == 443 and router.https:
            self.sock = router.https.connect(socket.inet_ntoa(key[1]), 443)
        else:
            self.sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self.sock.setblocking(False)
        try:
            if self.sock.family == socket.AF_INET:
                self.sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
                self.sock.connect((socket.inet_ntoa(key[1]), key[2]))
        except BlockingIOError:
            pass
        except OSError:
            self.abort()
            return
        self.watch()

    def watch(self):
        """Ask for the socket events that can be used now."""
        events = 0
        if self.state == "connecting" or self.to_host:
            events |= selectors.EVENT_WRITE
        if self.state == "open" and not self.host_eof and len(self.to_pi) < 4 * WINDOW:
            events |= selectors.EVENT_READ
        if events != self.events:
            s = self.router.selector
            if not self.events:
                s.register(self.sock, events, self)
            elif not events:
                s.unregister(self.sock)
            else:
                s.modify(self.sock, events, self)
            self.events = events

    def send(self, flags, seq, data=b"", options=b""):
        pi_port, address, port = self.key
        window = max(0, WINDOW - len(self.to_host))
        head = struct.pack(">HHIIBBHHH", port, pi_port, seq, self.rcv_nxt,
                           (20 + len(options)) << 2, flags, window, 0, 0) + options
        pseudo = address + CLIENT + struct.pack(">HH", 6, len(head) + len(data))
        total = checksum(pseudo + head + data)
        self.router.send_ip(6, address, head[:16] + struct.pack(">H", total) + head[18:] + data)

    def close(self):
        if self.events:
            self.router.selector.unregister(self.sock)
            self.events = 0
        self.sock.close()
        self.router.tcp.pop(self.key, None)

    def abort(self):
        self.send(RST | ACK, self.snd_nxt)
        self.close()

    def push(self):
        """Send what the Pi's window has room for."""
        if self.state != "open":
            return
        sent = (self.snd_nxt - self.snd_una) & 0xFFFFFFFF
        while sent < len(self.to_pi) and sent < self.window:
            data = bytes(self.to_pi[sent:sent + min(MSS, self.window - sent)])
            sent += len(data)
            self.send(ACK | (PSH if sent == len(self.to_pi) else 0), self.snd_nxt, data)
            self.snd_nxt = (self.snd_nxt + len(data)) & 0xFFFFFFFF
        if self.host_eof and not self.fin_sent and sent == len(self.to_pi):
            self.send(FIN | ACK, self.snd_nxt)
            self.snd_nxt = (self.snd_nxt + 1) & 0xFFFFFFFF
            self.fin_sent = True
        if self.timer is None and (self.snd_nxt != self.snd_una or self.to_pi):
            self.timer = time.monotonic() + self.wait

    def on_socket(self, events):
        try:
            if self.state == "connecting":
                error = self.sock.getsockopt(socket.SOL_SOCKET, socket.SO_ERROR)
                if error:
                    self.abort()
                    return
                self.state = "syn"
                self.syn()
            if events & selectors.EVENT_READ:
                data = self.sock.recv(65536)
                if data:
                    self.watch_tls("they", data)
                    self.to_pi += data
                else:
                    self.host_eof = True
                self.push()
            if events & selectors.EVENT_WRITE:
                self.flush()
            self.watch()
        except BlockingIOError:
            pass
        except OSError:
            self.abort()

    def syn(self):
        self.send(SYN | ACK, self.snd_una, options=struct.pack(">BBH", 2, 4, MSS))
        self.snd_nxt = (self.snd_una + 1) & 0xFFFFFFFF
        self.timer = time.monotonic() + self.wait

    def watch_tls(self, who, data):
        """For the log: what is asked for, and refusals."""
        if self.key[2] != 443:
            return
        hello = server_name(data)
        if hello:
            self.router.log("tls %s, version %x, ciphers %s" % (
                hello[0], hello[1], " ".join("%04x" % c for c in hello[2])))
        elif len(data) == 7 and data[0] == 21 and data[6]:
            self.router.log("tls %s: %s said no, %s" % (
                socket.inet_ntoa(self.key[1]), who, TLS_ALERTS.get(data[6], data[6])))

    def flush(self):
        """Pass on what the Pi sent; raises OSError."""
        full = len(self.to_host) > WINDOW // 2
        if self.to_host:
            n = self.sock.send(self.to_host)
            del self.to_host[:n]
        if full and len(self.to_host) <= WINDOW // 2:
            self.send(ACK, self.snd_nxt)        # the window is open again
        if self.pi_eof and not self.to_host and not self.host_shut:
            self.host_shut = True
            self.sock.shutdown(socket.SHUT_WR)

    def on_segment(self, seq, ack, flags, window, data):
        self.idle = time.monotonic()
        if flags & RST:
            self.close()
            return
        if self.state == "connecting" or flags & SYN:
            if self.state == "syn":
                self.syn()
            return
        acked = (ack - self.snd_una) & 0xFFFFFFFF
        in_flight = (self.snd_nxt - self.snd_una) & 0xFFFFFFFF
        if flags & ACK and 0 < acked <= max(in_flight, len(self.to_pi) + self.fin_sent):
            if self.state == "syn":
                self.state = "open"
            else:
                if self.fin_sent and acked == len(self.to_pi) + 1:
                    self.fin_acked = True
                del self.to_pi[:acked]
            self.snd_una = ack
            if acked > in_flight:       # sent before a retransmission
                self.snd_nxt = ack
            self.timer, self.wait, self.tries, self.dups = None, 0.3, 0, 0
            if self.recover is not None:
                if 0 < (self.recover - ack) & 0xFFFFFFFF < 0x80000000:
                    self.resend()       # the next one is missing too
                else:
                    self.recover = None
        elif flags & ACK and acked == 0 and in_flight and not data and window == self.window:
            self.dups += 1
            if self.dups == 3 and self.recover is None:
                self.recover = self.snd_nxt
                self.resend()
        self.window = window
        try:
            if data or flags & FIN:
                skip = (self.rcv_nxt - seq) & 0xFFFFFFFF
                if skip <= len(data):
                    data = data[skip:]
                    room = max(0, WINDOW - len(self.to_host))
                    if len(data) > room:
                        data, flags = data[:room], flags & ~FIN
                    self.watch_tls("iOS", data)
                    self.to_host += data
                    self.rcv_nxt = (self.rcv_nxt + len(data)) & 0xFFFFFFFF
                    if flags & FIN and not self.pi_eof:
                        self.pi_eof = True
                        self.rcv_nxt = (self.rcv_nxt + 1) & 0xFFFFFFFF
                    try:
                        self.flush()
                    except BlockingIOError:
                        pass
                self.send(ACK, self.snd_nxt)
            self.push()
        except OSError:
            self.abort()
            return
        if self.fin_acked and self.pi_eof and not self.to_host:
            self.close()
            return
        self.watch()

    def resend(self):
        """
        One segment only, and once for all that is on its way: the Pi also
        repeats itself when nothing is lost, and more copies would make it
        do so again.
        """
        sent = min((self.snd_nxt - self.snd_una) & 0xFFFFFFFF, len(self.to_pi), MSS)
        if sent:
            self.send(ACK, self.snd_una, bytes(self.to_pi[:sent]))
        elif self.fin_sent and not self.fin_acked:
            self.send(FIN | ACK, self.snd_una)

    def again(self):
        """Go back to what the Pi has confirmed."""
        self.snd_nxt, self.recover = self.snd_una, None
        if self.fin_sent and not self.fin_acked:
            self.fin_sent = False
        self.timer = None
        self.push()

    def tick(self, now):
        if self.timer is None or now < self.timer:
            # Half closed connections and dead peers do not stay for ever.
            if now - self.idle > (120 if self.pi_eof or self.fin_sent else 7200):
                self.abort()
            return
        self.tries += 1
        self.wait = min(self.wait * 2, 10)
        if self.tries > 12:
            self.abort()
        elif self.state == "syn":
            self.syn()
        elif self.window == 0 and self.to_pi:
            self.tries = 0              # the Pi is there, but busy: ask
            self.send(ACK, (self.snd_una - 1) & 0xFFFFFFFF)
            self.timer = now + self.wait
        else:
            self.again()


class Udp:
    def __init__(self, router, key):
        self.router, self.key = router, key
        self.idle = time.monotonic()
        target = (socket.inet_ntoa(key[1]), key[2])
        if key[1] == ROUTER:
            target = (router.dns, 53)
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.setblocking(False)
        self.sock.connect(target)
        router.selector.register(self.sock, selectors.EVENT_READ, self)

    def on_socket(self, events):
        try:
            while True:
                data = self.sock.recv(65536)
                self.idle = time.monotonic()
                self.router.send_udp(self.key[1], self.key[2], self.key[0], data)
        except OSError:
            pass

    def send(self, data):
        self.idle = time.monotonic()
        try:
            self.sock.send(data)
        except OSError:
            pass

    def close(self):
        self.router.selector.unregister(self.sock)
        self.sock.close()
        self.router.udp.pop(self.key, None)


class Router:
    """send(frame) sends an Ethernet frame to the Pi; log(text) may be None."""

    def __init__(self, send, log=None, services=None, https=None, hosts=None):
        """services: for a port of the router's own, what makes a socket;
        https: pi_https.Https(); hosts: names that are this router's own, and
        what makes their web pages."""
        self.services = dict(services or {})
        self.https, self.hosts = https, dict(hosts or {})
        self.send_frame, self.log = send, log or (lambda text: None)
        if self.hosts:
            self.services[80] = lambda: web(self.hosts, self.log)
        self.selector = selectors.DefaultSelector()
        self.tcp, self.udp = {}, {}
        self.dns = name_server()
        self.pi_mac = b"\xff" * 6
        self.identity = 0
        self.tick_next = 0
        self.offered = False

    def fileno(self):
        return self.selector.fileno()

    def close(self):
        for flow in list(self.tcp.values()) + list(self.udp.values()):
            flow.close()
        self.selector.close()

    def send_ip(self, protocol, source, payload, destination=CLIENT):
        self.identity = (self.identity + 1) & 0xFFFF
        broadcast = destination == b"\xff" * 4
        mac = b"\xff" * 6 if broadcast else self.pi_mac
        for at in range(0, len(payload), 1480):
            part = payload[at:at + 1480]
            more = 0x2000 if at + 1480 < len(payload) else 0
            head = struct.pack(">BBHHHBBH4s4s", 0x45, 0, 20 + len(part), self.identity,
                               more | at >> 3, 64, protocol, 0, source, destination)
            head = head[:10] + struct.pack(">H", checksum(head)) + head[12:]
            self.send_frame(mac + ROUTER_MAC + b"\x08\x00" + head + part)

    def send_udp(self, source, port, to_port, data, destination=CLIENT):
        if len(data) > 65507:
            return
        head = struct.pack(">HHHH", port, to_port, 8 + len(data), 0)
        pseudo = source + destination + struct.pack(">HH", 17, len(head) + len(data))
        total = checksum(pseudo + head + data) or 0xFFFF
        self.send_ip(17, source, head[:6] + struct.pack(">H", total) + data, destination)

    def poll(self):
        """Handle what the sockets have, and what is due."""
        for key, events in self.selector.select(0):
            key.data.on_socket(events)
        now = time.monotonic()
        if now < self.tick_next:
            return
        self.tick_next = now + 0.1
        for flow in list(self.tcp.values()):
            flow.tick(now)
        for flow in list(self.udp.values()):
            if now - flow.idle > UDP_IDLE:
                flow.close()

    def receive(self, frame):
        """An Ethernet frame from the Pi."""
        try:
            kind = frame[12:14]
            if kind == b"\x08\x06":
                self.arp(frame[14:42])
            elif kind == b"\x08\x00":
                self.pi_mac = frame[6:12]
                self.ip(frame[14:])
        except (struct.error, IndexError):
            pass                        # cut short: not a packet

    def arp(self, packet):
        head, mac, sender, _, target = struct.unpack(">8s6s4s6s4s", packet)
        if head != bytes.fromhex("0001080006040001") or target != ROUTER:
            return
        self.pi_mac = mac
        self.send_frame(mac + ROUTER_MAC + b"\x08\x06" + bytes.fromhex("0001080006040002") +
                        ROUTER_MAC + ROUTER + mac + sender + bytes(18))

    def ip(self, packet):
        size = (packet[0] & 15) * 4
        length, _, fragment = struct.unpack(">HHH", packet[2:8])
        if packet[0] >> 4 != 4 or fragment & 0x3FFF or not 20 <= size <= length <= len(packet):
            return
        protocol, source, target = packet[9], packet[12:16], packet[16:20]
        body = packet[size:length]
        if protocol == 17:
            port, to_port, udp_length = struct.unpack(">HHH", body[:6])
            data = body[8:udp_length]
            if to_port == 67:
                self.dhcp(data)
            elif source == CLIENT:
                self.udp_out((port, target, to_port), data)
        elif source != CLIENT:
            return
        elif protocol == 6:
            port, to_port, seq, ack, offset, flags, window = struct.unpack(">HHIIBBH", body[:16])
            self.tcp_out((port, target, to_port), seq, ack, flags, window, body[(offset >> 4) * 4:])
        elif protocol == 1 and target == ROUTER and body[0] == 8:
            reply = b"\0\0\0\0" + body[4:]
            self.send_ip(1, ROUTER, reply[:2] + struct.pack(">H", checksum(reply)) + reply[4:])

    def own_name(self, key, query):
        """Answer a question about a name of the router's own, if this is one."""
        labels = self.labels(query[12:])
        if b".".join(labels).lower().decode("latin-1") not in self.hosts:
            return False
        end = 12 + sum(len(x) + 1 for x in labels) + 5
        address = query[end - 4:end] == b"\0\1\0\1"
        reply = query[:2] + struct.pack(">HHHHH", 0x8580, 1, address, 0, 0) + query[12:end]
        if address:
            reply += b"\xc0\x0c\0\1\0\1" + struct.pack(">IH", 60, 4) + ROUTER
        self.send_udp(ROUTER, 53, key[0], reply)
        return True

    def udp_out(self, key, data):
        if key[1:] == (ROUTER, 53) and self.own_name(key, data):
            return
        flow = self.udp.get(key)
        if flow is None:
            _, target, port = key
            if target == ROUTER:
                if port != 53 or self.dns is None:
                    return
            elif not allowed(target):
                return
            if len(self.udp) >= 256:
                min(self.udp.values(), key=lambda f: f.idle).close()
            try:
                flow = self.udp[key] = Udp(self, key)
            except OSError:
                return
            self.log("udp %s:%d" % (socket.inet_ntoa(target), port))
        if key[2] == 53 and len(data) > 12:
            self.log("dns %s" % b".".join(self.labels(data[12:])).decode("latin-1"))
        flow.send(data)

    @staticmethod
    def labels(question):
        names = []
        while question and question[0] and question[0] < 64:
            names.append(question[1:1 + question[0]])
            question = question[1 + question[0]:]
        return names

    def tcp_out(self, key, seq, ack, flags, window, data):
        flow = self.tcp.get(key)
        if flow is None:
            _, target, port = key
            known = port in self.services if target == ROUTER else allowed(target)
            if flags & (SYN | ACK | RST) == SYN and known and len(self.tcp) < 256:
                self.log("tcp %s:%d" % (socket.inet_ntoa(target), port))
                flow = Tcp(self, key, seq, window)
                if flow.sock.fileno() >= 0:
                    self.tcp[key] = flow
            elif not flags & RST:
                self.refuse(key, seq, ack, flags, len(data))
            return
        flow.on_segment(seq, ack, flags, window, data)

    def refuse(self, key, seq, ack, flags, length):
        port, target, to_port = key
        after = (seq + length + bool(flags & SYN) + bool(flags & FIN)) & 0xFFFFFFFF
        head = struct.pack(">HHIIBBHHH", to_port, port, ack if flags & ACK else 0, after,
                           20 << 2, RST | ACK, 0, 0, 0)
        total = checksum(target + CLIENT + struct.pack(">HH", 6, 20) + head)
        self.send_ip(6, target, head[:16] + struct.pack(">H", total) + head[18:])

    def dhcp(self, data):
        if data[0] != 1 or data[236:240] != b"\x63\x82\x53\x63":
            return
        options, rest = {}, data[240:]
        while rest and rest[0] != 255:
            if rest[0] == 0:
                rest = rest[1:]
                continue
            options[rest[0]] = rest[2:2 + rest[1]]
            rest = rest[2 + rest[1]:]
        kind = options.get(53, b"\0")[0]
        if options.get(54, ROUTER) != ROUTER:
            return
        wanted = options.get(50, data[12:16])
        if kind == 1:
            answer = 2                  # discover: offer
        elif kind == 3:                 # request: accept, or refuse another address
            answer = 5 if wanted == CLIENT else 6
        else:
            return
        given = CLIENT if answer != 6 else bytes(4)
        reply = b"\x02" + data[1:3] + b"\0" + data[4:8] + bytes(8) + given + ROUTER + \
            bytes(4) + data[28:44] + bytes(192) + b"\x63\x82\x53\x63" + \
            bytes([53, 1, answer, 54, 4]) + ROUTER
        if answer != 6:
            reply += b"\x33\x04" + struct.pack(">I", 86400) + b"\x01\x04" + \
                NETWORK.netmask.packed + b"\x03\x04" + ROUTER + b"\x06\x04" + ROUTER
        reply += b"\xff"
        self.log("dhcp %s" % {2: "offer", 5: "accepted", 6: "refused"}[answer])
        self.send_udp(ROUTER, 67, 68, reply + bytes(max(0, 300 - len(reply))), b"\xff" * 4)


if __name__ == "__main__":
    sys.stdout.buffer.write(Frames().feed(sys.stdin.buffer.read())[1])
