#!/usr/bin/env python3
"""黑盒测试：网关。像浏览器那样说 HTTP 和 WebSocket，也像捣乱的人那样说。

用法：先 make，再 python3 tests/webtest.py [bin 目录，默认 bin] [用例名……]
"""
import base64
import hashlib
import os
import random
import signal
import socket
import struct
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import blackbox as bb
from blackbox import (ACTION, ALLIN, BIN, BOARD, CALL, CHAT, CHECK, CLOSED, CREATE, DANMAKU, ERROR, E_NOTABLE, E_PASSWORD,
                      E_STARTED, E_TAKEN, FOLD, GETHIST, HDR, HELLO, HEND, HIST, HOLE, HSTART, JOIN, JOINROOM, LEAVE, LIST,
                      LOGIN, LOGIN_ERR, LOGIN_OK, PACTION, PASSWORD, PING, POT, PRESENCE, QUIT, Reader, SHOW, SHOWME, SHOWN,
                      SLOW, SNAPSHOT, START, Server, TICKER, TLIST, TSTATE, TURN, VER, closed, frame, hand_end, s8, snapshot,
                      table_list, turn, wait_until)

RESUME, LOGOUT, EXIT, WATCH, SAY, ADD_BOT, DEL_BOT, GPING = range(0x40, 0x48)
SESSION, RESUMED, REPLAYED, GONE, PULSE, GPONG, GERR = range(0x50, 0x57)
G_UNKNOWN, G_BUSY, G_TAKEN, G_UPSTREAM, G_RESTART, G_LOGOUT = range(1, 7)


class Gateway:
    next_port = 29000

    def __init__(self, srv, *args):
        Gateway.next_port += 10
        self.srv, self.port = srv, Gateway.next_port
        self.web = os.path.join(srv.dir, "web")
        os.makedirs(os.path.join(self.web, "js"), exist_ok=True)
        os.makedirs(os.path.join(self.web, ".hidden"), exist_ok=True)
        for name, data in (("index.html", b"<!doctype html><title>t</title>"), ("js/a.js", b"let a=1\n"),
                           ("big.bin", bytes(range(256)) * 4096), (".hidden/x", b"secret"), (".env", b"secret")):
            with open(os.path.join(self.web, name), "wb") as f:
                f.write(data)
        with open(os.path.join(srv.dir, "outside.txt"), "w") as f:
            f.write("outside")
        self.log_path = os.path.join(srv.dir, "gwlog")
        self.args = [os.path.join(BIN, "gateway"), "-l", str(self.port), "-p", str(srv.port), "-w", self.web,
                     "-i", "127.0.0.1", "-b", "127.0.0.1", *map(str, args)]
        self.start()

    def start(self):
        self.p = bb.spawn(self.args, self.log_path, "网页在 http://")

    def log(self):
        return open(self.log_path, encoding="utf-8", errors="replace").read()

    children = Server.children
    fds = Server.fds

    def stop(self, sig=signal.SIGTERM):
        if self.p.poll() is None:
            self.p.send_signal(sig)
            self.p.wait(10 * SLOW)
        return self.p.returncode

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        kids = [k for k, _ in self.children()] if self.p.poll() is None else []
        if self.p.poll() is None:
            self.p.kill()
            self.p.wait()
        for k in kids:
            try:
                os.kill(k, signal.SIGKILL)
            except OSError:
                pass
        log = self.log()
        if "Sanitizer" in log or "runtime error" in log:
            print(log)
            raise AssertionError("sanitizer 报错")


class Both:
    """一台服务器 + 一个网关"""
    def __init__(self, *srv_args, gw=()):
        self.srv_args, self.gw_args = srv_args, gw

    def __enter__(self):
        self.s = Server(*self.srv_args).__enter__()
        self.g = Gateway(self.s, *self.gw_args).__enter__()
        return self.s, self.g

    def __exit__(self, *exc):
        try:
            self.g.__exit__(*exc)
        finally:
            self.s.__exit__(*exc)


# ---------------------------------------------------------------- HTTP

def conn(g, timeout=5):
    k = socket.create_connection(("127.0.0.1", g.port), timeout)
    k.settimeout(timeout * SLOW)
    return k


def read_response(k, buf=b"", head_only=False):
    """返回 (状态码, 头, 正文, 多读的字节)"""
    while b"\r\n\r\n" not in buf:
        d = k.recv(65536)
        if not d:
            raise EOFError(buf)
        buf += d
    head, buf = buf.split(b"\r\n\r\n", 1)
    lines = head.decode().split("\r\n")
    hs = {l.split(":", 1)[0].lower(): l.split(":", 1)[1].strip() for l in lines[1:]}
    n = 0 if head_only else int(hs.get("content-length", 0))
    while len(buf) < n:
        d = k.recv(65536)
        if not d:
            raise EOFError
        buf += d
    return int(lines[0].split()[1]), hs, buf[:n], buf[n:]


def get(g, path, method="GET", headers="", k=None):
    k = k or conn(g)
    k.sendall(f"{method} {path} HTTP/1.1\r\nHost: localhost:{g.port}\r\n{headers}\r\n".encode())
    return read_response(k, head_only=method == "HEAD")


# ---------------------------------------------------------------- WebSocket

class Web:
    def __init__(self, g, name=None, password="pass1234", origin=None, hello=True):
        self.g, self.name = g, name
        self.k = conn(g)
        self.k.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)   # 不然 Linux 上第二个小包要等 40 毫秒
        key = base64.b64encode(os.urandom(16)).decode()
        o = f"Origin: {origin}\r\n" if origin else ""
        self.k.sendall((f"GET /ws HTTP/1.1\r\nHost: localhost:{g.port}\r\nUpgrade: websocket\r\n{o}"
                        f"Connection: keep-alive, Upgrade\r\nSec-WebSocket-Key: {key}\r\n"
                        f"Sec-WebSocket-Version: 13\r\n\r\n").encode())
        st, hs, _, self.buf = read_response(self.k)
        assert st == 101, st
        want = base64.b64encode(hashlib.sha1((key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").encode()).digest())
        assert hs["sec-websocket-accept"].encode() == want
        self.close_code, self.pings, self.gone = None, 0, None
        self.table = self.state = self.seat = self.owner = self.id = None
        self.places, self.flags = {}, {}
        self.snap = None
        if hello:
            t, _, body = self.recv()
            assert t == HELLO and Reader(body).s() == "Hello, MUST!"
        if name:
            self.login(name, password)
            assert self.error is None, self.error

    # -- 收发
    def ws(self, op, data=b"", fin=1, mask=True, rsv=0):
        m = os.urandom(4)
        n = len(data)
        h = bytes([fin << 7 | rsv << 4 | op])
        h += bytes([(128 if mask else 0) | (n if n < 126 else 126 if n < 65536 else 127)])
        if n >= 65536:
            h += struct.pack("!Q", n)
        elif n >= 126:
            h += struct.pack("!H", n)
        body = bytes(b ^ m[i & 3] for i, b in enumerate(data)) if mask else data
        return h + (m if mask else b"") + body

    def raw(self, b):
        self.k.sendall(b)

    def send(self, t, body=b"", seq=1):
        self.raw(self.ws(2, frame(t, body, seq)))

    def ws_recv(self, timeout=4.0):
        end = time.time() + timeout * SLOW
        while True:
            b = self.buf
            if len(b) >= 2:
                n, p = b[1] & 127, 2
                if n == 126 and len(b) >= 4:
                    n, p = struct.unpack("!H", b[2:4])[0], 4
                elif n == 127 and len(b) >= 10:
                    n, p = struct.unpack("!Q", b[2:10])[0], 10
                elif n >= 126:
                    n = 1 << 62
                assert not b[1] & 128, "服务器发来的不能带掩码"
                if len(b) >= p + n:
                    self.buf = b[p + n:]
                    return b[0] & 15, b[p:p + n]
            left = end - time.time()
            if left <= 0:
                raise TimeoutError(self.name)
            self.k.settimeout(left)
            try:
                d = self.k.recv(65536)
            except socket.timeout:
                continue
            except ConnectionError:
                d = b""
            if not d:
                raise EOFError
            self.buf += d

    def recv(self, timeout=4.0):
        end = time.time() + timeout * SLOW
        while True:
            op, d = self.ws_recv(max(0.01, (end - time.time()) / SLOW))
            if op == 9:
                self.pings += 1
                self.raw(self.ws(10, d))
                continue
            if op == 8:
                self.close_code = struct.unpack("!H", d[:2])[0] if len(d) >= 2 else 0
                raise EOFError
            assert op == 2, op
            magic, ver, t, n, seq = HDR.unpack(d[:12])
            assert magic == b"MUST" and ver == VER and len(d) == 12 + n
            body = d[12:]
            if t == TSTATE:
                self.on_state(body)
            elif t == LOGIN_OK:
                r = Reader(body)
                self.id, self.udp_token, self.chips, _ = r.u(4), r.u(4), r.u(4), r.u(2)
                self.key = body[r.i:]
                self.state = 0
            elif t == SESSION:
                self.token = Reader(body).s()
            elif t == GONE:
                r = Reader(body)
                self.gone = (r.u(1), r.s())
            elif t in (ERROR, LOGIN_ERR):
                r = Reader(body)
                self.last_error = (r.u(1), r.u(4), r.s())
            return t, seq, body

    on_state = bb.Client.on_state

    def expect(self, t, timeout=4.0):
        end = time.time() + timeout * SLOW
        while True:
            got, _, body = self.recv(max(0.01, (end - time.time()) / SLOW))
            if got == t:
                return body

    def expect_gone(self, why, timeout=4.0):
        self.expect(GONE, timeout)
        assert self.gone[0] == why, self.gone

    def drain(self, seconds):
        """收 seconds 秒，返回收到的 (类型, 正文)"""
        out, end = [], time.time() + seconds
        while time.time() < end:
            try:
                t, _, b = self.recv(max(0.01, (end - time.time()) / SLOW))
                out.append((t, b))
            except TimeoutError:
                break
        return out

    def eof(self, timeout=4.0):
        """总共等这么久：PULSE 每 2 秒来一条，逐条计时的话永远等不完"""
        end = time.time() + timeout * SLOW
        try:
            while time.time() < end:
                self.recv(max(0.01, (end - time.time()) / SLOW))
        except EOFError:
            return True
        except TimeoutError:
            pass
        return False

    # -- 业务
    def login(self, name, password, kind=0):
        self.name = name
        self.send(LOGIN, s8(name) + bytes([kind, PASSWORD]) + s8(password))
        while True:
            t, _, b = self.recv()
            if t == LOGIN_ERR:
                r = Reader(b)
                self.error = (r.u(1), r.u(4), r.s())
                return False
            if t in (LOGIN_OK, REPLAYED):
                self.error = None
                return True

    def resume(self, token, steal=1):
        """返回重放的消息（不含 SESSION、RESUMED、REPLAYED）"""
        self.send(RESUME, s8(token) + bytes([steal]))
        out = []
        while True:
            t, _, b = self.recv()
            if t == GONE:
                return None
            if t == REPLAYED:
                return out
            if t == RESUMED:
                self.pending, self.turn_age = b[0], struct.unpack("!I", b[1:5])[0]
            elif t not in (SESSION, PULSE, TICKER):
                out.append((t, b))

    def close(self):
        self.k.close()


def open_table(g, *names, seats=6):
    """第一个人开桌，其余加入"""
    ws = [Web(g, n) for n in names]
    ws[0].send(CREATE, s8("") + bytes([seats]))
    ws[0].expect(TSTATE)
    for w in ws[1:]:
        w.send(JOIN, bytes([ws[0].table]))
        w.expect(TSTATE)
    return ws


def start_table(g, *names):
    ws = open_table(g, *names)
    ws[0].send(START)
    for w in ws:
        while w.state != 2:
            w.expect(TSTATE)
    return ws


def play_on(w, act=ALLIN, until=CLOSED, timeout=30):
    """这个人轮到自己就 act，直到收到 until"""
    end = time.time() + timeout * SLOW
    while time.time() < end:
        t, _, b = w.recv(10)
        if t == TURN and turn(b)["seat"] == w.seat:
            d = turn(b)
            a = act if act != CHECK else (CHECK if d["call"] == 0 else CALL)
            w.send(ACTION, bytes([a]) + b"\0" * 4)
        if t == until:
            return b
    raise TimeoutError


# ---------------------------------------------------------------- 用例：HTTP

def t_static_files():
    """发文件：类型、长度、ETag/304、HEAD、安全头"""
    with Both() as (s, g):
        st, h, b, _ = get(g, "/")
        assert st == 200 and h["content-type"].startswith("text/html") and b == open(g.web + "/index.html", "rb").read()
        assert "default-src 'self'" in h["content-security-policy"] and h["x-content-type-options"] == "nosniff"
        st, h, b, _ = get(g, "/js/a.js?v=2")
        assert st == 200 and h["content-type"].startswith("text/javascript") and b == b"let a=1\n"
        st, h2, b, _ = get(g, "/js/a.js", headers=f"If-None-Match: {h['etag']}\r\n")
        assert st == 304 and b == b""
        st, _, b, _ = get(g, "/js/a.js", headers=f"If-None-Match: W/{h['etag']}\r\n")
        assert st == 304
        st, h, b, _ = get(g, "/big.bin")
        assert st == 200 and b == open(g.web + "/big.bin", "rb").read()
        st, h, b, _ = get(g, "/big.bin", "HEAD")
        assert st == 200 and h["content-length"] == str(1 << 20)
        assert get(g, "/healthz")[0] == 200
        with open(g.web + "/404.html", "wb") as f:
            f.write(b"<h1>custom</h1>")
        st, h, b, _ = get(g, "/no-such-page", headers=f"If-None-Match: {h['etag']}\r\n")
        assert st == 404 and b == b"<h1>custom</h1>"
        assert get(g, "/.env")[0] == 404 and get(g, "/.env")[2] == b"<h1>custom</h1>"


def t_path_traversal():
    """跳不出网页目录，也拿不到隐藏文件"""
    with Both() as (s, g):
        for p in ("/../outside.txt", "/js/../../outside.txt", "/%2e%2e/outside.txt", "/..%2foutside.txt", "//etc/passwd",
                  "/.env", "/.hidden/x", "/js/", "/js", "/nope", "/js/a.js/", "/\\..\\outside.txt", "/./index.html"):
            st, _, b, _ = get(g, p)
            assert st == 404 and b"outside" not in b and b"secret" not in b, (p, st)
        os.symlink(os.path.join(s.dir, "outside.txt"), os.path.join(g.web, "link.txt"))
        assert get(g, "/link.txt")[0] == 404
        assert get(g, "/")[0] == 200


def t_bad_http():
    """方法不对、带请求体、头太大、垃圾：给出状态码，不崩，不影响别人"""
    with Both() as (s, g):
        good = Web(g, "好人")
        for req, want in ((b"POST / HTTP/1.1\r\nContent-Length: 3\r\n\r\nabc", 413), (b"DELETE / HTTP/1.1\r\n\r\n", 405),
                          (b"\x16\x03\x01\x02\x00\r\n\r\n", 400), (b"GET / HTTP/3.9\r\n\r\n", 400),
                          (b"GET / HTTP/1.1\r\nX: " + b"a" * 9000, 431), (b"GET /" + b"a" * 400 + b" HTTP/1.1\r\n\r\n", 414),
                          (frame(LIST) + b"\r\n\r\n", 400)):
            k = conn(g)
            k.sendall(req)
            assert read_response(k)[0] == want, req[:30]
            assert k.recv(100) == b""                # 之后关闭
        good.send(LIST)
        good.expect(TLIST)
        assert g.p.poll() is None


def t_http_bytes_and_pipeline():
    """请求一个字节一个字节来（半包）；三个请求粘在一起来（粘包）；keep-alive 复用连接"""
    with Both() as (s, g):
        k = conn(g)
        for b in b"GET /js/a.js HTTP/1.1\r\nHost: x\r\n\r\n":
            k.sendall(bytes([b]))
        st, h, b, rest = read_response(k)
        assert st == 200 and b == b"let a=1\n" and h["connection"] == "keep-alive"
        k.sendall(b"GET /big.bin HTTP/1.1\r\n\r\nGET /js/a.js HTTP/1.1\r\n\r\nGET /nope HTTP/1.1\r\n\r\n")
        st, _, b, rest = read_response(k)
        assert st == 200 and len(b) == 1 << 20
        st, _, b, rest = read_response(k, rest)
        assert st == 200 and b == b"let a=1\n"
        assert read_response(k, rest)[0] == 404


def t_slow_download():
    """一个人要了大文件却不收：只卡住他自己"""
    with Both() as (s, g):
        k = socket.socket()
        k.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 2048)
        k.connect(("127.0.0.1", g.port))
        k.sendall(b"GET /big.bin HTTP/1.1\r\n\r\n")
        time.sleep(0.3)
        t0 = time.time()
        assert get(g, "/")[0] == 200 and time.time() - t0 < 1 * SLOW


def t_slowloris():
    """慢慢吞吞发请求头的连接到点断开"""
    with Both() as (s, g):
        ks = [conn(g, 20) for _ in range(20)]
        for k in ks:
            k.sendall(b"GET / HTTP/1.1\r\nX-a: 1\r\n")
        assert get(g, "/")[0] == 200
        t0 = time.time()
        assert ks[0].recv(10) == b"" and 8 < time.time() - t0 < 14 * SLOW


# ---------------------------------------------------------------- 用例：WebSocket

def t_handshake_rules():
    """握手：缺 key、版本不对、别的网站来的，都拒绝；同源的放行"""
    with Both() as (s, g):
        base = "Upgrade: websocket\r\nConnection: Upgrade\r\n"
        k16 = "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
        v13 = "Sec-WebSocket-Version: 13\r\n"
        assert get(g, "/ws")[0] == 400
        assert get(g, "/ws", headers=base + v13)[0] == 400
        assert get(g, "/ws", headers=base + "Sec-WebSocket-Key: short\r\n" + v13)[0] == 400
        assert get(g, "/ws", headers=base + k16 + "Sec-WebSocket-Version: 8\r\n")[0] == 426
        assert get(g, "/ws", headers=base + k16 + v13 + "Origin: https://evil.example\r\n")[0] == 403
        assert get(g, "/ws", headers=base + k16 + v13 + "Origin: null\r\n")[0] == 403
        assert get(g, "/ws", "HEAD", headers=base + k16 + v13)[0] == 400
        Web(g, origin=f"http://localhost:{g.port}").close()
        Web(g, origin=f"https://LOCALHOST:{g.port}").close()


def t_ws_rejects():
    """没掩码、文本帧、太大、保留位、不是一整帧、冒充 UDP 消息：用对应的关闭码断开，别人不受影响"""
    with Both() as (s, g):
        good = Web(g, "好人")
        f = frame(LIST)
        for name, make, code in (
                ("没掩码", lambda w: w.ws(2, f, mask=False), 1002), ("文本", lambda w: w.ws(1, b"hi"), 1003),
                ("太大", lambda w: w.ws(2, b"x" * 5000), 1009), ("保留位", lambda w: w.ws(2, f, rsv=4), 1002),
                ("未知操作码", lambda w: w.ws(3, f), 1002), ("没头的续帧", lambda w: w.ws(0, f), 1002),
                ("分片的控制帧", lambda w: w.ws(9, b"x", fin=0), 1002), ("空消息", lambda w: w.ws(2, b""), 1002),
                ("半帧", lambda w: w.ws(2, f[:8]), 1002), ("一条装两帧", lambda w: w.ws(2, f + f), 1002),
                ("魔数不对", lambda w: w.ws(2, frame(LIST, magic=b"NOPE")), 1002),
                ("长度不符", lambda w: w.ws(2, frame(LIST, b"abc", length=2)), 1002),
                ("冒充多播", lambda w: w.ws(2, frame(SNAPSHOT, b"x" * 60)), 1002),
                ("分片拼出来太大", lambda w: w.ws(2, b"x" * 4000, fin=0) + w.ws(0, b"x" * 4000), 1009),
                ("开了没关又开", lambda w: w.ws(2, f[:4], fin=0) + w.ws(2, f), 1002)):
            w = Web(g)
            w.raw(make(w))
            assert w.eof(), name
            assert w.close_code == code, (name, w.close_code)
        good.send(LIST)
        good.expect(TLIST)


def t_ws_fragments():
    """登录消息分三片、中间夹一个 ping、还一个字节一个字节发"""
    with Both() as (s, g):
        w = Web(g)
        m = frame(LOGIN, s8("分片") + bytes([0, PASSWORD]) + s8("abcd1234"))
        bits = w.ws(2, m[:5], fin=0) + w.ws(9, b"hey") + w.ws(0, m[5:13], fin=0) + w.ws(0, m[13:])
        for b in bits:
            w.raw(bytes([b]))
        op, d = w.ws_recv()
        while op != 10:
            op, d = w.ws_recv()
        assert d == b"hey"
        w.expect(LOGIN_OK)


def t_ws_close_handshake():
    """浏览器主动关：回同样的关闭码，再关连接"""
    with Both() as (s, g):
        w = Web(g)
        w.raw(w.ws(8, struct.pack("!H", 1000) + b"bye"))
        assert w.eof() and w.close_code == 1000


def t_message_flood():
    """疯狂发消息的人被断开，别人不受影响"""
    with Both() as (s, g):
        good, bad = Web(g, "好人"), Web(g, "捣乱")
        bad.raw(b"".join(bad.ws(2, frame(LIST)) for _ in range(400)))
        assert bad.eof(8) and bad.close_code == 1008
        good.send(LIST)
        good.expect(TLIST)


# ---------------------------------------------------------------- 用例：登录、会话

def t_login():
    """注册、密码错、没填密码、太短、名字不对；失败后同一个页面能接着试"""
    with Both() as (s, g):
        w = Web(g)
        w.send(LIST)
        w.expect(GERR)                           # 没登录
        w.send(LOGIN, s8("小明") + b"\0")          # 网页上必须有密码
        assert Reader(w.expect(LOGIN_ERR)).u(1) == E_PASSWORD
        for name, pw in (("小明", ""), ("小明", "abc"), ("有 空格", "abcd"), ("", "abcd"), ("长" * 9, "abcd")):
            assert not w.login(name, pw), (name, pw)
        assert w.login("小明", "abcd1234") and w.chips == 10000
        assert w.key == b"\0" * 16, "重新登录的密钥不能给浏览器"
        w2 = Web(g)
        assert not w2.login("小明", "wrong") and w2.error[0] == E_PASSWORD
        assert w2.login("小红", "abcd1234")
        w2.send(LOGIN, s8("再来") + bytes([0, PASSWORD]) + s8("abcd"))
        assert Reader(w2.expect(LOGIN_ERR)).u(1) != 0      # 已经登录了
        w2.send(LIST)
        w2.expect(TLIST)


def t_kind_is_forced():
    """浏览器自称机器人没用：照样按真人算"""
    with Both() as (s, g):
        w = Web(g)
        assert w.login("装的", "abcd1234", kind=1)
        w.send(GETHIST, b"\1")
        assert "装的" in w.expect(HIST)[2:].decode()


def t_takeover_by_password():
    """换台设备登录：密码对就接管，原来那个页面收到通知；原来的会话号作废"""
    with Both() as (s, g):
        a = open_table(g, "小明", "小红")[0]
        b = Web(g)
        assert not b.login("小明", "wrong") and b.error[0] == E_PASSWORD
        assert b.login("小明", "pass1234")
        b.expect(REPLAYED)
        a.expect_gone(G_TAKEN)
        assert b.table == a.table and b.state == 1, "接过来应该还坐在那张桌上"
        assert b.token != a.token
        c = Web(g)
        assert c.resume(a.token) is None and c.gone[0] == G_UNKNOWN
        a.send(LIST)
        a.expect(GERR)
        b.send(LEAVE)


def t_name_online_elsewhere():
    """这个名字正在终端客户端上用着：网关接不过来，如实报错"""
    with Both() as (s, g):
        c = bb.Client(s, "终端", secret=(PASSWORD, "abcd1234"))
        w = Web(g)
        assert not w.login("终端", "abcd1234") and w.error[0] == E_TAKEN
        assert not w.login("终端", "wrong") and w.error[0] == E_PASSWORD
        c.close()


def t_resume_rules():
    """会话号不对 → 过期；正被别的页面用着 → 不抢就不给，抢就接过来"""
    with Both() as (s, g):
        a = Web(g, "小明")
        b = Web(g)
        for bad in ("", "0" * 32, a.token[:-1], a.token + "0", a.token[:-1] + "x"):
            assert b.resume(bad) is None and b.gone[0] == G_UNKNOWN, bad
        assert b.resume(a.token, steal=0) is None and b.gone[0] == G_BUSY
        assert [t for t, _ in b.resume(a.token)] == [LOGIN_OK] and b.token == a.token
        a.expect_gone(G_TAKEN)
        assert [t for t, _ in a.resume(a.token)] == [LOGIN_OK]   # 再抢回来
        b.expect_gone(G_TAKEN)


def t_refresh_in_lobby_and_room():
    """在大厅、在等待室刷新：接回原来的地方，别人看不出你刷新过"""
    with Both() as (s, g):
        a, b = open_table(g, "小明", "小红")
        a.expect(TSTATE)                         # 小红坐下
        token, seat = a.token, a.seat
        a.close()
        time.sleep(0.3)
        c = Web(g)
        got = c.resume(token)
        assert [t for t, _ in got] == [LOGIN_OK, TSTATE] and c.state == 1 and c.seat == seat and c.table == b.table
        assert TSTATE not in [t for t, _ in b.drain(0.5)], "小红不应看到小明离桌"
        c.send(LEAVE)
        b.expect(TSTATE)
        c.close()
        d = Web(g)
        assert [t for t, _ in d.resume(token)] == [LOGIN_OK]


def t_refresh_mid_hand():
    """打到第二手的一半刷新：重放出来的，和没刷新的人这一手收到的一模一样（底牌除外），上一手的不再重放"""
    with Both("-t", 60) as (s, g):
        a, b = start_table(g, "小明", "小红")
        seen, acted = {a: [], b: []}, [0]

        def turns(w):
            seen[w] += w.drain(0.05)
            return [turn(x[1]) for x in seen[w] if x[0] == TURN]

        def act(do=None):
            """轮到谁谁行动：do，或者一直过牌 / 跟注。每次轮到人，两边都会收到一条 TURN"""
            acted[0] += 1
            wait_until(lambda: len(turns(a)) == len(turns(b)) == acted[0], "轮到下一个人")
            d = turns(a)[-1]
            (a if d["seat"] == a.seat else b).send(
                ACTION, bytes([do or (CHECK if d["call"] == 0 else CALL)]) + b"\0" * 4)

        hands = lambda: [i for i, x in enumerate(seen[a]) if x[0] == HSTART]
        act(FOLD)                                # 第一手直接弃掉
        for _ in range(5):                       # 第二手打到转牌左右
            act()
        wait_until(lambda: len(turns(a)) == len(turns(b)) == 7, "轮到下一个人")
        assert len(hands()) == 2
        keep = (HSTART, HOLE, TURN, PACTION, BOARD, SHOW, POT)
        before = [x for x in seen[a][hands()[1]:] if x[0] in keep]
        assert BOARD in [t for t, _ in before]
        a.close()
        time.sleep(1.2)
        c = Web(g)
        got = c.resume(a.token)
        assert [t for t, _ in got][:2] == [LOGIN_OK, TSTATE]
        assert [x for x in got if x[0] in keep] == before
        assert c.seat == a.seat and not c.pending and 1000 <= c.turn_age < 8000 * SLOW
        assert all(x[0] != ERROR for x in b.drain(0.2))
        # 接回来之后能接着打
        last = turn([x for x in got if x[0] == TURN][-1][1])
        who = c if last["seat"] == c.seat else b
        who.send(ACTION, bytes([CHECK if last["call"] == 0 else CALL]) + b"\0" * 4)
        b.expect(PACTION)


def t_refresh_on_result_page():
    """比赛结束、还没回大厅时刷新：名次还在；回过大厅之后就不再重放"""
    with Both() as (s, g):
        a, b = start_table(g, "小明", "小红")
        import threading
        th = threading.Thread(target=play_on, args=(b,))
        th.start()
        play_on(a)
        th.join()
        a.close()
        c = Web(g)
        assert [t for t, _ in c.resume(a.token)] == [LOGIN_OK, TSTATE, CLOSED]      # 带上桌况，才知道是哪一桌
        c.send(LIST)
        c.expect(TLIST)
        c.close()
        d = Web(g)
        assert [t for t, _ in d.resume(a.token)] == [LOGIN_OK]


def t_absent_player_is_not_a_drag():
    """比赛中浏览器断开：连接还在（不算离场），轮到他时很快代为过牌 / 弃牌；心跳停了别人看得到"""
    with Both("-t", 60, gw=("-A", 1)) as (s, g):
        a, b = start_table(g, "小明", "小红")
        b.drain(0.3)
        a.close()
        t0 = time.time()
        autos = 0
        while autos < 3 and time.time() - t0 < 20 * SLOW:
            t, _, body = b.recv(10)
            if t == TURN and turn(body)["seat"] == b.seat:
                b.send(ACTION, bytes([CHECK if turn(body)["call"] == 0 else CALL]) + b"\0" * 4)
            elif t == PACTION and body[0] == a.seat and body[1] in (CHECK, FOLD):
                assert body[2] == 0, "不应该是服务器的超时代劳"
                autos += 1
        assert autos == 3
        assert s.p.poll() is None and "离开牌桌" not in s.log()
        c = Web(g)
        assert c.resume(a.token) is not None and c.state == 2


def t_session_expires():
    """在大厅断开太久：会话结束，名字空出来，等待室的座位也空出来"""
    with Both(gw=("-H", 1)) as (s, g):
        a, b = open_table(g, "小明", "小红")
        a.expect(TSTATE)
        b.close()
        a.expect(TSTATE, 5)                      # 小红的座位空出来了
        wait_until(lambda: "小红：" in s.log(), "大厅已断开小红")
        c = Web(g)
        assert c.resume(b.token) is None and c.gone[0] == G_UNKNOWN
        assert c.login("小红", "pass1234")


def t_logout():
    """退出登录：会话号立刻作废，大厅那边按半关闭正常收尾；同一个页面能换人登录"""
    with Both() as (s, g):
        a = Web(g, "小明")
        a.send(LOGOUT)
        a.expect_gone(G_LOGOUT)
        b = Web(g)
        assert b.resume(a.token) is None
        wait_until(lambda: "小明：正常退出" in s.log(), "半关闭正常收尾")
        assert a.login("小红", "pass1234")
        a.send(QUIT)                             # 浏览器直接发 QUIT 也按退出登录处理
        a.expect_gone(G_LOGOUT)
        wait_until(lambda: "小红：正常退出" in s.log(), "半关闭正常收尾")


# ---------------------------------------------------------------- 用例：房间号、亮牌

def t_join_by_room():
    """凭房间号坐下；刷新后房间号还在；号码不对、已经开打有各自的错误码"""
    with Both("-t", 60) as (s, g):
        a = open_table(g, "甲")[0]
        b = Web(g, "乙")
        b.send(JOINROOM, struct.pack("!I", a.room ^ 1))
        b.expect(ERROR)
        assert b.last_error[0] == E_NOTABLE
        b.send(JOINROOM, struct.pack("!I", a.room))
        b.expect(TSTATE)
        assert (b.table, b.room) == (a.table, a.room)
        b.close()
        c = Web(g)
        assert c.resume(b.token) is not None and c.room == a.room and c.state == 1
        assert table_list(Web(g, "路人"))[a.table]["room"] == a.room
        a.send(START)
        while a.state != 2:
            a.expect(TSTATE)
        d = Web(g, "来晚了")
        d.send(JOINROOM, struct.pack("!I", a.room))
        d.expect(ERROR)
        assert d.last_error[0] == E_STARTED


def t_refresh_while_choosing():
    """一手打完、正在选亮不亮时刷新：重放里有 HAND_END 和别人亮的牌，还带着已经过了多久；接回来还能亮"""
    with Both("-t", 60, "-w", 4000) as (s, g):
        a, b = start_table(g, "甲", "乙")
        for w in (a, b):
            w.expect(HOLE, 10)
        d = turn(a.expect(TURN))
        time.sleep(2 * SLOW)                     # 想了一会儿才弃牌：时间要从一手打完算，不是从轮到他算
        (a if d["seat"] == a.seat else b).send(ACTION, bytes([FOLD]) + b"\0" * 4)
        e = hand_end(a.expect(HEND))
        b.expect(HEND)
        b.send(SHOWME, b"\1")
        shown = a.expect(SHOWN)
        assert b.expect(SHOWN) == shown
        a.close()
        time.sleep(1)
        c = Web(g)
        got = c.resume(a.token)
        kinds = [t for t, _ in got]
        assert kinds.index(HEND) < kinds.index(SHOWN) and hand_end(dict(got)[HEND]) == e and dict(got)[SHOWN] == shown
        assert 900 <= c.turn_age < 1000 + 1500 * SLOW, c.turn_age
        c.send(SHOWME, b"\1")
        assert b.expect(SHOWN)[0] == c.seat
        c.expect(HSTART, 8)


# ---------------------------------------------------------------- 用例：比赛

def t_full_game_in_browser():
    """三个网页玩家从开桌打到分出名次，筹码守恒"""
    with Both() as (s, g):
        ws = start_table(g, "甲", "乙", "丙")
        import threading
        ths = [threading.Thread(target=play_on, args=(w,)) for w in ws[1:]]
        for th in ths:
            th.start()
        r = Reader(play_on(ws[0]))
        for th in ths:
            th.join()
        r.u(1), r.u(1), r.s()
        res = [(r.u(1), r.u(4), r.s()) for _ in range(r.u(1))]
        assert sorted(p for p, _, _ in res) == [1, 2, 3] and sum(m for _, m, _ in res) == 3000
        wait_until(lambda: s.children() == [], "牌桌进程已回收")
        assert sum(s.accounts().values()) == 30000
        ws[0].send(GETHIST, b"\0")
        assert "参赛 1 场" in ws[0].expect(HIST)[2:].decode()


def t_exit_match():
    """比赛中离开：很快回到大厅，能马上再开一桌；原来那桌别人接着打；账目对得上"""
    with Both("-t", 60) as (s, g):
        a, b, c = start_table(g, "甲", "乙", "丙")
        a.drain(0.3)
        a.raw(a.ws(2, frame(EXIT)) + a.ws(2, frame(LIST)))   # 粘在一起发：还没回到大厅，提示稍等
        a.expect(GERR)
        a.expect(LOGIN_OK, 6)
        assert a.state == 0 and a.chips == 9000
        a.send(CREATE, s8("") + b"\2")
        a.expect(TSTATE)
        assert a.state == 1 and a.table != b.table
        import threading
        th = threading.Thread(target=play_on, args=(c,))
        th.start()
        play_on(b)
        th.join()
        wait_until(lambda: s.children() == [], "牌桌进程已回收")
        a.send(LEAVE)
        a.send(LIST)
        a.expect(TLIST)
        assert sum(s.accounts().values()) == 30000
        d = Web(g)
        assert d.resume(a.token) is not None      # 会话号没变


def t_exit_rules():
    """不在比赛中不能“离开比赛”；离开途中刷新页面也能接上"""
    with Both("-t", 60) as (s, g):
        a, b = start_table(g, "甲", "乙")
        x = Web(g, "路人")
        x.send(EXIT)
        x.expect(GERR)
        a.send(EXIT)
        a.close()
        time.sleep(0.05)
        c = Web(g)
        assert c.resume(a.token) is not None
        while c.state != 0:
            c.recv(6)
        c.send(LIST)
        c.expect(TLIST)


def t_server_dies():
    """大厅被 kill：网页收到通知；这时登录有明确报错；大厅回来之后能重新登录，报名费已退"""
    with Both("-t", 60) as (s, g):
        a, b = start_table(g, "甲", "乙")
        kids = [k for k, _ in s.children()]
        s.p.kill()
        s.p.wait()
        for k in kids:
            os.kill(k, signal.SIGKILL)
        a.expect_gone(G_UPSTREAM)
        assert not a.login("甲", "pass1234") and "连不上" in a.error[2] or "没有回应" in a.error[2]
        s.start()
        assert a.login("甲", "pass1234") and a.chips == 10000


def t_table_crash():
    """牌桌进程被 kill -9：网页玩家退回大厅，收到说明，接着能玩"""
    with Both("-t", 60) as (s, g):
        a, b = start_table(g, "甲", "乙")
        os.kill(s.children()[0][0], signal.SIGKILL)
        body = a.expect(CLOSED)
        assert body[1] == 1                      # CLOSED_CRASHED
        a.send(CREATE, s8("") + b"\2")
        a.expect(TSTATE)
        assert a.state == 1
        assert s.accounts()["甲"] == 10000


def t_gateway_restart():
    """网关重启：浏览器收到通知和 1001；机器人子进程不会变成孤儿"""
    with Both() as (s, g):
        a = open_table(g, "甲")[0]
        a.send(ADD_BOT, b"\0")
        a.expect(TSTATE)
        tty = bb.Client(s, "乙")                  # 从终端来的真人也在这桌：网关没了，机器人自己不会走
        tty.send(JOIN, bytes([a.table]))
        tty.expect(TSTATE)
        assert len(g.children()) == 1
        kids = [k for k, _ in g.children()]
        assert g.stop() == 0
        a.expect_gone(G_RESTART)
        assert a.eof() and a.close_code == 1001
        wait_until(lambda: not any(_alive(k) for k in kids), "机器人也退出了")
        g.start()
        c = Web(g)
        assert c.resume(a.token) is None and c.gone[0] == G_UNKNOWN
        wait_until(lambda: c.login("甲", "pass1234"), "能重新登录")


def _alive(pid):
    try:
        os.kill(pid, 0)
        return True
    except OSError:
        return False


# ---------------------------------------------------------------- 用例：直播、跑马灯、弹幕

def t_watch_needs_login():
    """没登录：看不了直播、发不了弹幕，连正在直播的列表都是空的；登录后才有；退出登录、被顶掉之后立刻就没有了"""
    with Both("-t", 60) as (s, g):
        a, b = start_table(g, "甲", "乙")
        time.sleep(1.2)
        w = Web(g)
        for _ in range(2):
            w.send(WATCH, bytes([a.table]))
            w.expect(GERR)
            w.send(SAY, s8("让我看看"))
            w.expect(GERR)
        got = w.drain(2.6)
        assert not {SNAPSHOT, DANMAKU} & {t for t, _ in got}
        pulses = [x for t, x in got if t == PULSE]
        assert pulses and all(len(x) == 5 and x[4] == 0 for x in pulses), "没登录的不该知道有哪些桌在打"
        assert w.login("观众", "pass1234")
        w.send(WATCH, bytes([a.table]))
        w.expect(SNAPSHOT)
        assert w.expect(PULSE, 5)[4] == 1
        w.send(LOGOUT)                           # 看到一半退出登录（没说不看了）
        w.expect_gone(G_LOGOUT)
        assert SNAPSHOT not in [t for t, _ in w.drain(1.6)], "退出登录后还在给画面"
        x = Web(g, "换台设备")                    # 看到一半，在别处登录把这边顶掉
        x.send(WATCH, bytes([a.table]))
        x.expect(SNAPSHOT)
        y = Web(g)
        assert y.login("换台设备", "pass1234")
        x.expect_gone(G_TAKEN)
        assert SNAPSHOT not in [t for t, _ in x.drain(1.6)], "被顶掉后还在给画面"


def t_watch():
    """看直播：有画面，没有没摊开的底牌；PULSE 里列出正在直播的桌；不看了就不再发"""
    with Both("-t", 60) as (s, g):
        a, b = start_table(g, "甲", "乙")
        time.sleep(1.2)
        w = Web(g, "观众")
        w.send(WATCH, bytes([a.table]))
        d = snapshot(w.expect(SNAPSHOT))
        assert {x["name"] for x in d["seats"]} == {"甲", "乙"} and (d["table"], d["room"]) == (a.table, a.room)
        assert all(x["c"] == (255, 255) for x in d["seats"])
        end = time.time() + 8 * SLOW               # 在线人数 2 秒问一次，开桌前问到的要等下一轮才更新
        while True:
            r = Reader(w.expect(PULSE, 5))
            head = (r.u(1), r.u(2), r.u(1), r.u(1))
            if head == (1, 3, 1, 1):              # 甲、乙、观众
                break
            assert time.time() < end, head
        assert (r.u(1), r.u(1), r.u(1)) == (a.table, 2, 2)
        w.send(WATCH, b"\0")
        w.drain(0.3)
        assert SNAPSHOT not in [t for t, _ in w.drain(1.5)], "不看了就不该再发"
        assert SNAPSHOT not in [t for t, _ in a.drain(0.5)], "没点观看的人不该收到"
        w.send(WATCH, b"\x63")                    # 不存在的桌号
        w.send(WATCH, b"")
        w.send(WATCH, b"\2")                      # 没人打的桌
        assert SNAPSHOT not in [t for t, _ in w.drain(0.5)]


def t_watch_ends():
    """比赛结束后，PULSE 里不再有这一桌；观众不会收到旧画面"""
    with Both() as (s, g):
        a, b = start_table(g, "甲", "乙")
        w = Web(g, "观众")
        w.send(WATCH, bytes([a.table]))
        import threading
        th = threading.Thread(target=play_on, args=(b,))
        th.start()
        play_on(a)
        th.join()
        time.sleep(4)
        w.drain(0.2)
        assert Reader(w.expect(PULSE, 5)).b[4] == 0
        x = Web(g, "来晚了")
        x.send(WATCH, bytes([a.table]))
        assert SNAPSHOT not in [t for t, _ in x.drain(0.5)]
        x.send(SAY, s8("还有人吗"))
        x.expect(GERR)


def t_danmaku():
    """弹幕：带着登录的昵称；发太快会被拦；经过真的 UDP 单播 + 多播"""
    with Both("-t", 60) as (s, g):
        a, b = start_table(g, "甲", "乙")
        time.sleep(1.2)
        w, x = Web(g, "小蓝"), Web(g, "小红")
        for c in (w, x, a):
            c.send(WATCH, bytes([a.table]))
            c.expect(SNAPSHOT)
        x.send(SAY, s8("好牌"))
        for c in (w, x, a):
            r = Reader(c.expect(DANMAKU))
            assert (r.s(), r.s()) == ("小红", "好牌")
        w.send(SAY, s8("我也来一句"))
        r = Reader(x.expect(DANMAKU))
        assert (r.s(), r.s()) == ("小蓝", "我也来一句")
        for _ in range(12):
            w.send(SAY, s8("刷屏"))
        w.expect(GERR)
        y = Web(g, "没选桌")
        y.send(SAY, s8("没在看"))                 # 没选桌：忽略
        assert DANMAKU not in [t for t, _ in y.drain(0.4)]


def t_ticker():
    """跑马灯：开打时全服都收到一次"""
    with Both("-t", 60) as (s, g):
        w = Web(g)
        a, b = start_table(g, "甲", "乙")
        assert "开打" in Reader(w.expect(TICKER)).s()
        assert TICKER not in [t for t, _ in w.drain(0.5)]


def t_fake_multicast():
    """别的机器（这里是别的来源地址）往直播组里塞假画面：网关不认"""
    with Both("-t", 60) as (s, g):
        a, b = start_table(g, "甲", "乙")
        time.sleep(1.2)
        w = Web(g, "观众")
        w.send(WATCH, bytes([a.table]))
        real = w.expect(SNAPSHOT)
        k = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        k.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_IF, socket.inet_aton("127.0.0.1"))
        for junk in (b"", b"MUST", os.urandom(200), frame(SNAPSHOT, b"\xff" * 80), frame(ACTION, b"\6\0\0\0\0"),
                     frame(SNAPSHOT, real[:4] + bytes([a.table + 1]) + real[5:], seq=99999),
                     frame(SNAPSHOT, real[:-2] + struct.pack("!H", s.port + 1), seq=99999),   # 同一台机器上的另一台服务器
                     frame(DANMAKU, s8("坏人") + s8("假弹幕"), seq=99999)):
            k.sendto(junk, (f"239.68.78.{a.table}", 5483 + a.table))
        got = w.drain(1.5)
        assert all(snapshot(x)["table"] == a.table and snapshot(x)["port"] == s.port for t, x in got if t == SNAPSHOT)
        assert DANMAKU not in [t for t, _ in got]
        assert g.p.poll() is None


# ---------------------------------------------------------------- 用例：机器人

def t_bots():
    """房主加机器人、移走机器人、凑满、开打、打完；机器人进程都退出，没有僵尸"""
    with Both("-k", 1) as (s, g):                  # 每手都涨盲注，很快打完
        a = open_table(g, "甲", seats=4)[0]
        for i in range(3):
            a.send(ADD_BOT, bytes([i & 1]))
            a.expect(TSTATE)
        names = [n for n in a.places if n != "甲"]
        assert len(names) == 3 and len(g.children()) == 3
        a.send(ADD_BOT, b"\0")
        a.expect(GERR)                            # 坐满了
        a.send(DEL_BOT, s8("没这个"))
        a.expect(GERR)
        a.send(DEL_BOT, s8(names[0]))
        a.expect(TSTATE)
        assert names[0] not in a.places
        wait_until(lambda: len(g.children()) == 2, "被移走的机器人进程已回收")
        a.send(START)
        play_on(a, timeout=120)
        wait_until(lambda: g.children() == [] and s.children() == [], "都已回收", 8)
        assert sum(s.accounts().values()) == 40000


def t_bot_rules():
    """不是房主、不在桌上、已经开打，都不能加机器人"""
    with Both("-t", 60) as (s, g):
        a, b = open_table(g, "甲", "乙")
        x = Web(g, "路人")
        for w in (b, x):
            w.send(ADD_BOT, b"\0")
            w.expect(GERR)
        a.send(START)
        while a.state != 2:
            a.expect(TSTATE)
        a.send(ADD_BOT, b"\0")
        a.expect(GERR)
        assert g.children() == []


def t_bots_leave_empty_table():
    """人都走了，机器人不会占着桌子"""
    with Both() as (s, g):
        a = open_table(g, "甲")[0]
        for _ in range(2):
            a.send(ADD_BOT, b"\0")
            a.expect(TSTATE)
        a.send(LEAVE)
        wait_until(lambda: g.children() == [], "机器人都走了")
        a.send(LIST)
        wait_until(lambda: (a.send(LIST), a.expect(TLIST))[1][0] == 0, "桌子关了")


def bot_table(g, *names):
    """这些人 + 两个机器人，开打"""
    ws = open_table(g, *names)
    for _ in range(2):
        ws[0].send(ADD_BOT, b"\0")
    while len(ws[0].places) != len(names) + 2:
        ws[0].expect(TSTATE)
    ws[0].send(START)
    for w in ws:
        while w.state != 2:
            w.expect(TSTATE)
    return ws


def t_bot_table_closes_on_exit():
    """机器人桌上唯一的真人点了离开：牌局当场关闭，大厅里没有了，机器人进程都退出"""
    with Both("-t", 60) as (s, g):
        a = bot_table(g, "甲")[0]
        a.send(EXIT)
        a.expect(LOGIN_OK, 6)
        wait_until(lambda: g.children() == [] and s.children() == [], "都已回收", 3)
        assert table_list(a) == {}
        assert sum(s.accounts().values()) == 30000 and s.accounts()["甲"] == 9000
        assert "夺得" not in s.log()


def t_bot_table_closes_when_browser_gone():
    """机器人桌上唯一的真人关了浏览器：过了宽限时间就关闭；他再回来能看到说明"""
    with Both("-t", 60, gw=("-L", 1, "-A", 60)) as (s, g):
        a = bot_table(g, "甲")[0]
        a.close()
        t0 = time.time()
        wait_until(lambda: g.children() == [] and s.children() == [], "都已回收", 4)
        assert time.time() - t0 > 0.9
        c = Web(g)
        got = c.resume(a.token)
        assert [t for t, _ in got] == [LOGIN_OK, TSTATE, CLOSED]
        e = closed(got[2][1])
        assert e["reason"] == 3 and e["places"]["甲"] == (3, 0) and "离开" in e["text"]
        assert table_list(c) == {}


def t_bot_table_survives_refresh():
    """刷新、断一小会儿不算走：反复断开又接回来，牌局一直在"""
    with Both("-t", 60, gw=("-L", 2)) as (s, g):
        a = bot_table(g, "甲")[0]
        token = a.token
        for _ in range(4):
            a.close()
            time.sleep(0.9)
            a = Web(g)
            assert a.resume(token) is not None and a.state == 2
        assert len(s.children()) == 1 and len(g.children()) == 2
    with Both("-t", 60, gw=("-L", 1, "-A", 60)) as (s, g):      # 走了一阵已经报过离开，又在别人还在时回来
        a, b = bot_table(g, "甲", "乙")
        a.close()
        time.sleep(2 * SLOW)
        assert len(s.children()) == 1, "乙还在，不该关"
        c = Web(g)
        assert c.resume(a.token) is not None and c.state == 2
        time.sleep(0.3)
        b.close()                                # 乙走了，但甲回来了
        time.sleep(2 * SLOW)
        assert len(s.children()) == 1, "甲回来了，不该关"
        c.send(EXIT)
        wait_until(lambda: s.children() == [] and g.children() == [], "都走了才关", 4)


def t_browser_cannot_fake_presence():
    """“人在不在”只有网关说了算，浏览器自己发没用"""
    with Both("-t", 60) as (s, g):
        a = bot_table(g, "甲")[0]
        a.send(PRESENCE, b"\0")
        a.send(GPING, b"\0" * 4)
        a.expect(GPONG)
        time.sleep(0.5)
        assert len(s.children()) == 1 and a.gone is None


def t_bot_holds_no_gateway_fds():
    """fork 出来的机器人不带着网关的连接：浏览器断开时对方能立刻收到 FIN"""
    with Both() as (s, g):
        a = open_table(g, "甲")[0]
        others = [Web(g) for _ in range(5)]
        a.send(ADD_BOT, b"\0")
        a.expect(TSTATE)
        time.sleep(0.3)
        pid = g.children()[0][0]
        assert g.fds(pid) == 2, "只该有自己的一条 TCP 和一个 UDP"
        assert len(others) == 5


# ---------------------------------------------------------------- 用例：资源

def t_no_leak():
    """反复连接、登录、刷新、断开：网关的 fd 数回到原样"""
    with Both(gw=("-H", 1)) as (s, g):
        Web(g, "热身").close()
        time.sleep(0.3)
        wait_until(lambda: "热身：" in s.log(), "清理", 6)
        base = g.fds()
        for i in range(12):
            ws = [Web(g) for _ in range(8)]
            ws[0].login(f"人{i}", "abcd1234")
            ws[1].resume(ws[0].token)
            ws[2].login(f"人{i}", "wrong")
            ws[3].raw(b"junk")
            ws[4].raw(ws[4].ws(1, b"x"))
            ws[5].send(WATCH, b"\1")
            for w in ws:
                w.close()
            get(g, "/")
            get(g, "/nope")
        wait_until(lambda: g.fds() == base, f"fd 数回到 {base}", 10)


def t_idle_cpu():
    """没人说话时网关应睡在 select 里"""
    with Both() as (s, g):
        ws = [Web(g, f"人{i}") for i in range(5)]

        def cpu():
            out = subprocess.run(["ps", "-o", "time=", "-p", str(g.p.pid)], capture_output=True, text=True).stdout
            m, sec = out.strip().split(":")[-2:]
            return float(m) * 60 + float(sec)
        x = cpu()
        time.sleep(3)
        assert cpu() - x < 0.3 and ws


def t_many_connections():
    """连接数打满：拒绝新的，老的不受影响；散了之后恢复正常"""
    with Both() as (s, g):
        good = Web(g, "好人")
        ks = []
        for _ in range(300):
            try:
                ks.append(socket.create_connection(("127.0.0.1", g.port), 2))
            except OSError:
                break
        time.sleep(0.3)
        good.send(LIST)
        good.expect(TLIST)
        for k in ks:
            k.close()
        wait_until(lambda: _try_get(g), "恢复正常", 5)


def t_whole_class_opens_the_page():
    """同一个出口 IP 的四十个人同时打开网页（每人三十多个请求）：一个都不能被拦；没完没了地刷才拦"""
    with Both() as (s, g):
        k = conn(g, 20)
        one = b"GET /js/a.js HTTP/1.1\r\nHost: x\r\n\r\n"

        def burst(n):
            """一条连接上发 n 个请求，返回状态码列表；被拦的话网关回 503 并关掉连接"""
            out, buf = [], b""
            for _ in range(n // 50):
                k.sendall(one * 50)
                for _ in range(50):
                    st, _, _, buf = read_response(k, buf)
                    out.append(st)
                    if st != 200:
                        return out
            return out
        assert set(burst(1400)) == {200}
        assert burst(20000)[-1] == 503
        assert g.p.poll() is None


def t_one_ip_cannot_take_all():
    """同一个 IP 占不满所有 WebSocket 名额：第 81 条起被拒，已有的照常用"""
    with Both() as (s, g):
        good = Web(g, "好人")
        ws = [Web(g) for _ in range(79)]
        for _ in range(5):
            try:
                Web(g)
                raise RuntimeError("不该连得上")
            except AssertionError as e:
                assert "503" in str(e)
        good.send(LIST)
        good.expect(TLIST)
        ws[0].close()
        wait_until(lambda: _try_ws(g), "空出一个就又能连")


def _try_ws(g):
    try:
        Web(g).close()
        return True
    except (AssertionError, OSError, EOFError):
        return False


def _try_get(g):
    try:
        return get(g, "/")[0] == 200
    except (OSError, EOFError):
        return False


def t_fuzz():
    """随机垃圾、随机截断的合法消息，轰 20 轮：网关和大厅都活着"""
    rnd = random.Random(6878)
    with Both("-t", 60) as (s, g):
        good = Web(g, "好人")
        for i in range(20):
            w = Web(g)
            if i % 2:
                w.login(f"fuzz{i}", "abcd1234")
            try:
                for _ in range(20):
                    t = rnd.choice([LOGIN, LIST, CREATE, JOIN, LEAVE, START, ACTION, CHAT, GETHIST, RESUME, EXIT, WATCH,
                                    SAY, ADD_BOT, DEL_BOT, GPING, JOINROOM, PRESENCE, SHOWME, 0x48, 0x5F, 0x60, 0x7F])
                    w.send(t, os.urandom(rnd.randrange(0, 40)))
                w.raw(os.urandom(rnd.randrange(1, 200)))
            except OSError:
                pass
            w.close()
        good.send(LIST)
        good.expect(TLIST)
        assert g.p.poll() is None and s.p.poll() is None


def main():
    return bb.run_all(globals(), sys.argv[2:])


if __name__ == "__main__":
    sys.exit(main())
