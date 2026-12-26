#!/usr/bin/env python3
"""Modern https for iOS 4.2.1, used by piload.py --net-https.

iOS 4.2.1 speaks TLS 1.0 at most, which most servers refuse today. Here the
connection to the server is made on this computer, with its own encryption and
its own list of trusted authorities, and iOS gets the contents over a TLS 1.0
connection that ends here. So this program sees what is sent, passwords too;
it keeps and logs none of it, only the names of the servers.

iOS has to trust an authority made for that, on this computer. Its key never
leaves the directory below, readable by its owner only: whoever has it can
pretend to be any server to an iOS that trusts it. In Safari, http://pi.home
has the certificate; iOS asks before it installs one. Settings, General,
Profiles removes it.

A server whose certificate this computer does not accept is not touched: iOS
then talks to it directly. Needs the openssl program.
"""
import os
import plistlib
import re
import select
import socket
import ssl
import subprocess
import tempfile
import threading
import uuid
import warnings

HOME = "pi.home"
DIRECTORY = os.path.join(os.environ.get("XDG_DATA_HOME") or
                         os.path.expanduser("~/.local/share"), "pizxnu")
# RSA key exchange first: elliptic curves take the Pi longer.
CIPHERS = "AES128-SHA:AES256-SHA:ECDHE-RSA-AES128-SHA:DES-CBC3-SHA:@SECLEVEL=0"
NAME = re.compile(r"(?=.{1,253}$)[a-z0-9_-]{1,63}(\.[a-z0-9_-]{1,63})+")
CHUNK, FULL = 16384, 262144

PAGE = b"""<!DOCTYPE html><html><head><title>PiZXNU</title>
<meta name="viewport" content="width=device-width">
<style>body{font:17px Helvetica;margin:20px}a{display:block;margin:24px 0;
padding:14px;background:#36c;color:#fff;text-align:center;text-decoration:none;
border-radius:8px}</style></head><body><h2>Secure websites</h2>
<p>To open them, iOS has to trust a certificate made on your PC. While piload
runs with --net-https, it can then read what you send to such sites.</p>
<a href="/PiZXNU.mobileconfig">Install the certificate</a>
<p>To remove it: Settings, General, Profiles.</p></body></html>"""


def openssl(*args):
    done = subprocess.run(("openssl",) + args, stdin=subprocess.DEVNULL,
                          capture_output=True, text=True)
    if done.returncode:
        raise OSError("openssl: %s" % done.stderr.strip()[-300:])


class Authority:
    """Makes a certificate for any server's name."""

    def __init__(self, directory=DIRECTORY):
        os.makedirs(directory, mode=0o700, exist_ok=True)
        os.chmod(directory, 0o700)
        self.key = os.path.join(directory, "authority.key")
        self.certificate = os.path.join(directory, "authority.crt")
        if not (os.path.exists(self.key) and os.path.exists(self.certificate)):
            with tempfile.TemporaryDirectory(dir=directory) as new:
                key, crt = os.path.join(new, "key"), os.path.join(new, "crt")
                self.make(crt, key, "PiZXNU https", 3650,
                          "basicConstraints=critical,CA:TRUE,pathlen:0",
                          "keyUsage=critical,keyCertSign,cRLSign")
                os.replace(key, self.key)
                os.replace(crt, self.certificate)
        self.lock = threading.Lock()
        self.contexts = {}
        # The servers' certificates last as long as this program.
        self.temporary = tempfile.TemporaryDirectory()
        self.server_key = os.path.join(self.temporary.name, "key")

    @staticmethod
    def make(certificate, key, name, days, *extensions, signer=()):
        new = () if os.path.exists(key) else ("-newkey", "rsa:2048", "-nodes", "-keyout", key)
        old = ("-key", key) if not new else ()
        added = [a for e in extensions for a in ("-addext", e)]
        openssl("req", "-x509", "-sha256", "-config", "/dev/null", *new, *old, "-out", certificate,
                "-subj", "/O=PiZXNU/CN=" + name, "-days", str(days), *added, *signer)

    def profile(self):
        """The certificate as iOS installs it; Safari refuses the bare one."""
        with open(self.certificate) as f:
            certificate = ssl.PEM_cert_to_DER_cert(f.read())

        def payload(kind, title, **more):
            return dict(more, PayloadType=kind, PayloadVersion=1, PayloadDisplayName=title,
                        PayloadIdentifier="pizxnu.https",
                        PayloadUUID=str(uuid.uuid5(uuid.NAMESPACE_OID, kind + certificate.hex())))

        root = payload("com.apple.security.root", "PiZXNU https",
                       PayloadCertificateFileName="PiZXNU.crt", PayloadContent=certificate)
        root["PayloadIdentifier"] += ".root"
        return plistlib.dumps(payload(
            "Configuration", "Secure websites", PayloadContent=[root],
            PayloadOrganization="PiZXNU",
            PayloadDescription="Lets iOS trust the PC that runs piload --net-https. "
                               "That PC can read what you send to secure websites."))

    def context(self, name):
        with self.lock:
            context = self.contexts.get(name)
            if context is None:
                file = os.path.join(self.temporary.name, "%d.crt" % len(self.contexts))
                self.make(file, self.server_key, name[:55], 365,
                          "subjectAltName=DNS:" + name, "basicConstraints=critical,CA:FALSE",
                          "extendedKeyUsage=serverAuth",
                          signer=("-CA", self.certificate, "-CAkey", self.key))
                context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
                context.set_ciphers(CIPHERS)
                context.options |= ssl.OP_CIPHER_SERVER_PREFERENCE
                with warnings.catch_warnings():
                    warnings.simplefilter("ignore", DeprecationWarning)
                    context.minimum_version = ssl.TLSVersion.TLSv1
                context.load_cert_chain(file, self.server_key)
                self.contexts[name] = context
            return context


def pump(a, b):
    """Pass on what each says to the other, until both have ended."""
    ways = [[a, b, bytearray(), False], [b, a, bytearray(), False]]
    a.setblocking(False)
    b.setblocking(False)
    while True:
        reads, writes, ready = set(), set(), False
        for way in ways:
            source, sink, waiting, ended = way
            if not ended and len(waiting) < FULL:
                try:
                    data = source.recv(CHUNK)
                    waiting += data
                    way[3] = ended = not data
                    ready = True
                except (ssl.SSLWantReadError, BlockingIOError):
                    reads.add(source)
                except ssl.SSLWantWriteError:
                    writes.add(source)
                except ssl.SSLEOFError:
                    way[3] = ended = ready = True
            if waiting:
                try:
                    del waiting[:sink.send(waiting[:CHUNK])]
                    ready = True
                except (ssl.SSLWantWriteError, BlockingIOError):
                    writes.add(sink)
                except ssl.SSLWantReadError:
                    reads.add(sink)
            if ended and not waiting:
                # TLS has no way to end only one direction that all keep to.
                if isinstance(sink, ssl.SSLSocket):
                    try:
                        sink.unwrap()       # says that this is the end
                    except (OSError, ValueError):
                        pass                # it does not wait for the answer
                    return
                if ways[0][3] and ways[1][3]:
                    return
                if way[1] is not None and not ready:
                    sink.shutdown(socket.SHUT_WR)
                    way[1] = None
        if not ready:
            r, w, _ = select.select(reads, writes, [], 600)
            if not r and not w:
                return


class Https:
    def __init__(self, server_name, log=None, authority=None):
        self.server_name, self.log = server_name, log or (lambda text: None)
        self.authority = authority or Authority()
        self.outside = ssl.create_default_context()
        self.names = {}         # by address, for a second try without a name

    def start(self, work, *args):
        """Returns a socket whose other end work() gets, in a thread."""
        ours, theirs = socket.socketpair()

        def run():
            with theirs:
                try:
                    work(theirs, *args)
                except (OSError, ValueError) as e:
                    self.log("https: %s" % e)

        threading.Thread(target=run, daemon=True).start()
        return ours

    def connect(self, address, port):
        return self.start(self.serve, (address, port))

    def serve(self, pi, target):
        hello = b""
        pi.settimeout(30)
        while len(hello) < 5 or hello[0] == 22 and \
                len(hello) < min(5 + int.from_bytes(hello[3:5], "big"), 16384):
            had, hello = len(hello), pi.recv(16384, socket.MSG_PEEK)
            if not hello:
                return
            if len(hello) == had:
                select.select([], [], [], 0.02)
            if hello[0] != 22:
                break
        asked = self.server_name(hello)
        name = (asked[0] or self.names.get(target[0])) if asked else None
        server = None
        if name and NAME.fullmatch(name.lower()):
            name = name.lower()
            self.names[target[0]] = name
            server = self.secure(name, target)
        if server is None:
            with socket.create_connection(target, 15) as server:
                pump(pi, server)
            return
        with server:
            try:
                pi = self.authority.context(name).wrap_socket(pi, server_side=True)
            except OSError as e:
                self.log("https %s: iOS did not accept the certificate from this computer (%s)" %
                         (name, getattr(e, "reason", None) or e))
                return
            with pi:
                self.log("https %s, %s" % (name, server.version()))
                pump(pi, server)

    def secure(self, name, target):
        """The connection to the server, or None to leave it alone."""
        plain = socket.create_connection(target, 15)
        try:
            return self.outside.wrap_socket(plain, server_hostname=name)
        except (OSError, ValueError) as e:
            plain.close()
            self.log("https %s: left to iOS (%s)" % (name, getattr(e, "verify_message", None) or e))
            return None

    def home(self):
        return self.start(self.home_page)

    def home_page(self, pi):
        """http://pi.home: one request, one answer."""
        pi.settimeout(30)
        request = b""
        while b"\r\n\r\n" not in request and len(request) < 65536:
            data = pi.recv(4096)
            if not data:
                return
            request += data
        path = request.split(b" ", 2)[1] if request.count(b" ") > 1 else b""
        status, kind, body = "200 OK", "text/html; charset=utf-8", PAGE
        if path == b"/PiZXNU.mobileconfig":
            kind, body = "application/x-apple-aspen-config", self.authority.profile()
        elif path != b"/":
            status, kind, body = "404 Not Found", "text/plain", b"Not here\n"
        pi.sendall(("HTTP/1.1 %s\r\nContent-Type: %s\r\nContent-Length: %d\r\n"
                    "Cache-Control: no-store\r\nConnection: close\r\n\r\n" %
                    (status, kind, len(body))).encode("ascii") + body)
