#!/usr/bin/env python3
"""黑盒测试：把服务器当黑盒，用裸 socket 正常地、刁钻地、恶意地跟它说话。

用法：先 make，再 python3 tests/blackbox.py [bin 目录，默认 bin]
只用标准库。每个用例自己起一台服务器（独立端口与数据目录），互不影响。
"""
import os
import shutil
import signal
import socket
import struct
import subprocess
import sys
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BIN = os.path.join(ROOT, sys.argv[1] if len(sys.argv) > 1 else "bin")
SLOW = 4 if "thread" in BIN or "address" in BIN else 1     # sanitizer 版本慢，放宽等待

HELLO, LOGIN, LOGIN_OK, LOGIN_ERR, QUIT, ERROR = 1, 2, 3, 4, 5, 6
LIST, TLIST, CREATE, JOIN, LEAVE, START = 0x10, 0x11, 0x12, 0x13, 0x14, 0x15
TSTATE, CLOSED, GETHIST, HIST, CHAT, JOINROOM, PRESENCE = 0x16, 0x17, 0x18, 0x19, 0x1A, 0x1B, 0x1C
HSTART, HOLE, TURN, ACTION, PACTION, BOARD, SHOW, POT = range(0x30, 0x38)
HEND, SHOWME, SHOWN = 0x38, 0x39, 0x3A           # 一手打完；我要亮牌；有人亮了牌
DISCOVER, OFFER, PING, PONG, SNAPSHOT, TICKER, DANMAKU, STATUS = range(0x80, 0x88)
FOLD, CHECK, CALL, BET, RAISE, ALLIN = range(1, 7)
E_PROTO, E_STATE, E_NAME, E_TAKEN, E_FULL, E_NOTABLE, E_OWNER, E_CHIPS, E_ACTION = range(1, 10)
E_PASSWORD, E_STARTED = 12, 13
VER = 2                                          # 协议版本
PASSWORD, KEY = 1, 2                             # LOGIN 里的凭据种类

HDR = struct.Struct("!4sBBHI")


def wait_until(cond, what, timeout=3.0):
    """轮询等某个条件成立；固定 sleep 在慢机器和 sanitizer 版本上不可靠"""
    end = time.time() + timeout * SLOW
    while not cond():
        assert time.time() < end, f"等了 {timeout * SLOW:.0f} 秒仍不成立：{what}"
        time.sleep(0.05)


def frame(t, body=b"", seq=1, magic=b"MUST", ver=VER, length=None):
    return HDR.pack(magic, ver, t, len(body) if length is None else length, seq) + body


def s8(s):
    b = s.encode() if isinstance(s, str) else s
    return bytes([len(b)]) + b


class Reader:
    def __init__(self, b):
        self.b, self.i = b, 0

    def u(self, n):
        v = int.from_bytes(self.b[self.i:self.i + n], "big")
        self.i += n
        return v

    def s(self):
        n = self.u(1)
        v = self.b[self.i:self.i + n].decode("utf-8", "replace")
        self.i += n
        return v


def spawn(args, log_path, sign):
    """起一个进程，等它自己的日志里出现 sign 才算起来了。
    不能只看端口通不通：端口要是被上次残留的进程占着，连上的是那个旧进程，测的就不是这次编译的代码。"""
    seen = os.path.getsize(log_path) if os.path.exists(log_path) else 0
    p = subprocess.Popen(args, stderr=open(log_path, "ab"))
    end = time.time() + 5 * SLOW
    while p.poll() is None and time.time() < end:
        with open(log_path, "rb") as f:
            f.seek(seen)
            if sign.encode() in f.read():
                return p
        time.sleep(0.02)
    if p.poll() is None:
        p.kill()
        p.wait()
    raise RuntimeError("没起来（端口被占了？）：" + open(log_path, encoding="utf-8", errors="replace").read())


class Server:
    next_port = 27000

    def __init__(self, *args):
        Server.next_port += 40
        self.port = Server.next_port
        self.dir = tempfile.mkdtemp(prefix="mustpoker-")
        self.log_path = os.path.join(self.dir, "log")
        self.args = [os.path.join(BIN, "server"), "-p", str(self.port), "-d",
                     os.path.join(self.dir, "data"), "-i", "127.0.0.1", "-b", "127.0.0.1", "-w", "0", *map(str, args)]
        self.start()

    def start(self):
        self.p = spawn(self.args, self.log_path, "已启动：TCP")

    def log(self):
        return open(self.log_path, encoding="utf-8", errors="replace").read()

    def children(self):
        out = subprocess.run(["ps", "-axo", "pid=,ppid=,stat="], capture_output=True, text=True).stdout
        return [(int(a), st) for a, b, st in (l.split()[:3] for l in out.splitlines())
                if int(b) == self.p.pid]

    def fds(self, pid=None):
        out = subprocess.run(["lsof", "-nP", "-a", "-p", str(pid or self.p.pid), "-i"],
                             capture_output=True, text=True).stdout
        return max(0, len(out.splitlines()) - 1)

    def accounts(self):
        path = os.path.join(self.dir, "data", "accounts.txt")
        if not os.path.exists(path):
            return {}
        return {l.split()[0]: int(l.split()[1]) for l in open(path, encoding="utf-8")}

    def stop(self, sig=signal.SIGINT):
        if self.p.poll() is None:
            self.p.send_signal(sig)
            self.p.wait(10 * SLOW)
        rc = self.p.returncode
        return rc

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
        shutil.rmtree(self.dir, ignore_errors=True)


class Client:
    def __init__(self, srv, name=None, rcvbuf=None, secret=None, kind=0):
        self.srv, self.name = srv, name
        self.k = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        if rcvbuf:
            self.k.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, rcvbuf)
        self.k.connect(("127.0.0.1", srv.port))
        self.k.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        self.buf, self.eof, self.seat, self.udp_port = b"", False, None, None
        self.seen, self.last_error = [], None
        t, _, body = self.recv()
        assert t == HELLO and Reader(body).s() == "Hello, MUST!", "第一条消息必须是 Hello, MUST!"
        if name:
            self.login(name, secret, kind)
            assert self.login_error is None, self.login_error

    def login(self, name, secret=None, kind=0):
        """secret：None，或 (PASSWORD, 密码)，或 (KEY, 十六进制密钥)。成功返回 True"""
        body = s8(name) + bytes([kind])
        if secret:
            body += bytes([secret[0]]) + s8(secret[1])
        self.send(LOGIN, body)
        while True:
            t, _, b = self.recv()
            r = Reader(b)
            if t == LOGIN_OK:
                self.name, self.login_error = name, None
                self.id, self.token, self.chips, self.lobby_udp = r.u(4), r.u(4), r.u(4), r.u(2)
                self.key = b[r.i:r.i + 16].hex()
                return True
            if t == LOGIN_ERR:
                code, _, text = r.u(1), r.u(4), r.s()
                self.login_error = (code, text)
                return False

    def raw(self, b):
        self.k.sendall(b)

    def send(self, t, body=b"", seq=1):
        self.raw(frame(t, body, seq))

    def recv(self, timeout=4.0):
        end = time.time() + timeout * SLOW
        while True:
            if len(self.buf) >= 12:
                magic, ver, t, n, seq = HDR.unpack(self.buf[:12])
                assert magic == b"MUST" and ver == VER, f"服务器发来坏帧 {self.buf[:16]!r}"
                if len(self.buf) >= 12 + n:
                    body, self.buf = self.buf[12:12 + n], self.buf[12 + n:]
                    if t == TSTATE:
                        self.on_state(body)
                    elif t == ERROR:
                        r = Reader(body)
                        code, _, text = r.u(1), r.u(4), r.s()
                        self.last_error = (code, text)
                    self.seen.append(t)
                    return t, seq, body
            left = end - time.time()
            if left <= 0:
                raise TimeoutError(f"{self.name} 等不到消息，最近收到 {self.seen[-8:]}，"
                                   f"最近的错误 {self.last_error}")
            self.k.settimeout(left)
            try:
                d = self.k.recv(65536)
            except socket.timeout:
                continue
            except ConnectionError:
                d = b""
            if not d:
                self.eof = True
                raise EOFError
            self.buf += d

    def on_state(self, body):
        r = Reader(body)
        self.table, self.state, _, self.owner = r.u(1), r.u(1), r.u(1), r.u(1)
        self.udp_port, _ = r.u(2), r.u(2)
        self.room = r.u(4)
        r.s()
        self.places = {}
        self.stacks = {}
        for _ in range(r.u(1)):
            seat, flags, place, pid, stack, name = r.u(1), r.u(1), r.u(1), r.u(4), r.u(4), r.s()
            self.places[name] = place
            self.stacks[name] = stack
            if pid == getattr(self, "id", None):
                self.seat = seat

    def expect(self, t, timeout=4.0):
        end = time.time() + timeout * SLOW
        while True:
            got, _, body = self.recv(max(0.01, (end - time.time()) / SLOW))
            if got == t:
                return body

    def expect_error(self, code=None, timeout=4.0):
        r = Reader(self.expect(ERROR, timeout))
        c, _, text = r.u(1), r.u(4), r.s()
        assert code is None or c == code, f"期望错误码 {code}，实际 {c}（{text}）"
        return c, text

    def read_eof(self, timeout=4.0):
        """一直读到 EOF，返回期间收到的消息类型"""
        types = []
        try:
            while True:
                types.append(self.recv(timeout)[0])
        except EOFError:
            return types

    def close(self):
        self.k.close()


def seat_players(srv, *names, start=True):
    """第一个人开桌，其余加入，然后开始"""
    cs = [Client(srv, n) for n in names]
    cs[0].send(CREATE, s8("") + bytes([6]))
    cs[0].expect(TSTATE)
    for c in cs[1:]:
        c.send(JOIN, bytes([cs[0].table]))
        c.expect(TSTATE)
    if start:
        cs[0].send(START)
        for c in cs:
            while not (getattr(c, "state", 0) == 2 and c.udp_port):
                c.expect(TSTATE)
    return cs


def table_list(c):
    """问一次桌子列表，返回 {桌号: {...}}"""
    c.send(LIST)
    r, out = Reader(c.expect(TLIST)), {}
    for _ in range(r.u(1)):
        tid, st, seated, seats, hand, room, name, owner = (r.u(1), r.u(1), r.u(1), r.u(1), r.u(4), r.u(4), r.s(), r.s())
        out[tid] = dict(state=st, seated=seated, max=seats, hand=hand, room=room, name=name, owner=owner)
    return out


def hand_end(body):
    r = Reader(body)
    return dict(hand=r.u(4), pause=r.u(4), can=r.u(1), over=r.u(1))


def closed(body):
    r = Reader(body)
    tid, reason, text = r.u(1), r.u(1), r.s()
    return dict(table=tid, reason=reason, text=text, places={n: (p, m) for p, m, n in
                                                             ((r.u(1), r.u(4), r.s()) for _ in range(r.u(1)))})


def turn(body):
    r = Reader(body)
    return dict(seat=r.u(1), flags=r.u(1), timeout=r.u(2), call=r.u(4), lo=r.u(4), hi=r.u(4), pot=r.u(4))


def play_to_end(cs, extra=b"", calm_hands=0):
    """前 calm_hands 手只过牌 / 跟注，之后每次都全下，直到比赛结束。
    extra 跟在每个 ACTION 后面一起发。"""
    by_seat = {c.seat: c for c in cs}
    hands = 0
    while True:
        t, _, body = cs[0].recv(10)
        if t == HSTART:
            hands += 1
        elif t == TURN:
            d = turn(body)
            act = ALLIN if hands > calm_hands else CHECK if d["call"] == 0 else CALL
            if d["seat"] in by_seat:             # 不在名单里的座位（已经走了的人）由服务器代劳
                by_seat[d["seat"]].raw(frame(ACTION, bytes([act]) + b"\0\0\0\0") + extra)
        elif t == CLOSED:
            return body


# ------------------------------------------------------------------ 用例

def t_hello_and_ports():
    """TCP 与 UDP 同号监听；连上第一句是 Hello, MUST!"""
    with Server() as s:
        Client(s).close()
        u = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        u.settimeout(2)
        u.sendto(frame(DISCOVER, struct.pack("!I", 77), seq=9), ("127.0.0.1", s.port))
        d, a = u.recvfrom(2000)
        magic, ver, t, n, seq = HDR.unpack(d[:12])
        r = Reader(d[12:])
        assert (t, seq, r.u(4), r.u(2)) == (OFFER, 9, 77, s.port)


def t_garbage_tcp():
    """乱发数据（浏览器、nc、随机字节、魔数对但长度离谱、UDP 类型混进 TCP）只断开捣乱的人"""
    with Server() as s:
        good = Client(s, "好人")
        bad = [b"GET / HTTP/1.1\r\n\r\n", os.urandom(300), frame(LOGIN, b"", magic=b"NOPE"),
               frame(LOGIN, b"", ver=9), frame(LOGIN, b"", length=65535), frame(PING, b"x" * 12),
               b"MUST" + b"\xff" * 8]
        for b in bad:
            c = Client(s)
            c.raw(b)
            assert HIST not in c.read_eof(), "坏连接应被关闭"
        good.send(LIST)
        good.expect(TLIST)
        assert s.p.poll() is None


def t_byte_by_byte():
    """登录帧拆成一个字节一个字节发（半包）"""
    with Server() as s:
        c = Client(s)
        for b in frame(LOGIN, s8("慢慢") + b"\0"):
            c.raw(bytes([b]))
            time.sleep(0.005)
        c.expect(LOGIN_OK)


def t_sticky():
    """登录 + 五个请求粘在一个包里发"""
    with Server() as s:
        c = Client(s)
        c.raw(frame(LOGIN, s8("粘包") + b"\0") + b"".join(frame(LIST, seq=i) for i in range(5)))
        c.expect(LOGIN_OK)
        for _ in range(5):
            c.expect(TLIST)


def t_bad_payloads():
    """帧头合法、负载残缺或多余：报错但不断线、不崩"""
    with Server() as s:
        c = Client(s, "残缺")
        c.send(CREATE, b"")
        c.expect_error(E_PROTO)
        c.send(CREATE, s8("x") + b"\6" + b"extra bytes")
        c.expect_error(E_PROTO)
        c.send(JOIN, b"")
        c.expect_error(E_NOTABLE)
        c.send(JOIN, bytes([200]))
        c.expect_error(E_NOTABLE)
        c.send(0x7F, b"abc")
        c.expect_error(E_STATE)
        c.send(LIST)
        c.expect(TLIST)


def t_login_rules():
    """名字为空、太长、带空格、重名、未登录就操作"""
    with Server() as s:
        c = Client(s)
        c.send(LIST)
        c.expect_error(E_STATE)
        for name in ("", "有 空格", "长" * 9, "\x1b[2J"):
            c.send(LOGIN, s8(name) + b"\0")
            assert Reader(c.expect(LOGIN_ERR)).u(1) == E_NAME
        assert not c.login("大厅") and c.login_error[0] == E_TAKEN      # 系统说话用的名字
        c.send(LOGIN, s8("独一份") + b"\0")
        c.expect(LOGIN_OK)
        d = Client(s)
        d.send(LOGIN, s8("独一份") + b"\0")
        assert Reader(d.expect(LOGIN_ERR)).u(1) == E_TAKEN
        c.close()
        wait_until(lambda: "独一份：" in s.log(), "原主的连接已清理")
        d.send(LOGIN, s8("独一份") + b"\0")      # 原主走了就能用
        d.expect(LOGIN_OK)


def t_passwords():
    """密码：第一次登录就是设密码；之后不带、带错都不行；文件里没有原文"""
    with Server() as s:
        c = Client(s)
        assert not c.login("小红", (PASSWORD, "abc")) and c.login_error[0] == E_PASSWORD    # 太短
        assert c.login("小红", (PASSWORD, "意诚格物"))
        c.close()
        wait_until(lambda: "小红：" in s.log(), "已下线")
        d = Client(s)
        for bad in (None, (PASSWORD, "意诚格"), (PASSWORD, "意诚格物 "), (KEY, "0" * 32), (KEY, "")):
            assert not d.login("小红", bad) and d.login_error[0] == E_PASSWORD, bad
        assert d.login("小红", (PASSWORD, "意诚格物"))
        text = open(os.path.join(s.dir, "data", "accounts.txt"), encoding="utf-8").read()
        assert "意诚格物" not in text and len(text.split()[7]) == 64
        d.close()
        s.stop()
        s.start()                                # 重启后密码还在
        e = Client(s)
        assert not e.login("小红") and e.login("小红", (PASSWORD, "意诚格物"))


def t_password_lockout():
    """连续输错 5 次：锁一会儿，锁住期间对的密码也不行；一条连接试太多次会被断开"""
    with Server() as s:
        Client(s, "小红", secret=(PASSWORD, "correct")).close()
        wait_until(lambda: "小红：" in s.log(), "已下线")
        c = Client(s)
        for _ in range(5):
            assert not c.login("小红", (PASSWORD, "wrong"))
        assert "太多次" not in c.login_error[1]
        assert not c.login("小红", (PASSWORD, "correct")) and "太多次" in c.login_error[1]
        assert not c.login("小红", (PASSWORD, "correct"))
        c.login("小红", (PASSWORD, "correct"))
        c.read_eof()
        assert Client(s, "别人", secret=(PASSWORD, "another"))      # 别的账户不受影响


def t_password_cannot_be_planted():
    """有人在线、账户还没设密码时，别人不能趁机替他设一个"""
    with Server() as s:
        a = Client(s, "没密码")
        b = Client(s)
        assert not b.login("没密码", (PASSWORD, "hijack")) and b.login_error[0] == E_TAKEN
        a.close()
        wait_until(lambda: "没密码：" in s.log(), "已下线")
        assert Client(s, "没密码")                # 仍然没有密码


def t_login_error_hides_online():
    """不知道密码的人，分不出这个名字在不在线"""
    with Server() as s:
        Client(s, "离线", secret=(PASSWORD, "abcd1234")).close()
        online = Client(s, "在线", secret=(PASSWORD, "abcd1234"))
        wait_until(lambda: "离线：" in s.log(), "已下线")
        c = Client(s)
        c.login("离线", (PASSWORD, "wrong"))
        e1 = c.login_error
        c.login("在线", (PASSWORD, "wrong"))
        assert e1 == c.login_error and e1[0] == E_PASSWORD
        online.close()


def t_relogin_while_table_runs():
    """比赛中退出，不等那桌打完就能用密钥重新登录、再开一桌；账目最后对得上"""
    with Server("-t", 30) as s:
        cs = seat_players(s, "甲", "乙", "丙")
        key = cs[2].key
        d = Client(s)
        assert not d.login("丙", (KEY, key)) and d.login_error[0] == E_TAKEN    # 还在打，不行
        cs[2].send(QUIT)
        cs[2].k.shutdown(socket.SHUT_WR)
        cs[2].read_eof()
        cs[2].close()
        assert not d.login("丙", (KEY, "00" * 16)) and d.login_error[0] == E_PASSWORD
        wait_until(lambda: d.login("丙", (KEY, key)), "能重新登录")
        assert d.chips == 9000
        d.send(CREATE, s8("") + b"\2")
        d.expect(TSTATE)
        assert d.table != cs[0].table
        place = closed(play_to_end(cs[:2]))["places"]["丙"][0]
        r = Reader(d.expect(CHAT, 5))            # 人已经不在那桌了，打完也要告诉他结果
        assert (r.s(), r.s()) == ("大厅", f"你离开的大三巴结束了：第 {place} 名")
        wait_until(lambda: s.children() == [], "牌桌进程已回收")
        d.send(LEAVE)
        d.send(LIST)
        d.expect(TLIST)                          # 那桌结束、旧连接清理，不影响新连接
        assert sum(s.accounts().values()) == 30000


def t_names_cannot_be_faked():
    """零宽字符、方向控制符、坏 UTF-8 都能造出看上去一样的名字：拒绝"""
    with Server() as s:
        c = Client(s)
        for name in ("小\u200b明", "小明\u202e", "\ufeff小明", "小\u2060明", "小\u3000明", "小\u00a0明"):
            assert not c.login(name) and c.login_error[0] == E_NAME, repr(name)
        c2 = Client(s)
        c2.send(LOGIN, s8(b"\xe5\xb0") + b"\0")
        assert Reader(c2.expect(LOGIN_ERR)).u(1) == E_NAME


def t_accounts_full():
    """账户表满了：挤掉从没打过的，打过比赛的、在线的都不动；全打过就明说满了"""
    with Server() as s:
        s.stop()
        path = os.path.join(s.dir, "data", "accounts.txt")
        with open(path, "w", encoding="utf-8") as f:
            f.writelines(f"老{i} 10000 {1 if i else 0} 0\n" for i in range(4096))      # 只有“老0”没打过
        s.start()
        a = Client(s, "新来的")
        assert a.chips == 10000
        b = Client(s)
        assert not b.login("又一个") and "已满" in b.login_error[1]      # “新来的”在线，也不能挤
        names = s.accounts()
        assert "老0" not in names and "新来的" in names and len(names) == 4096
        a.close()
        wait_until(lambda: "新来的：" in s.log(), "已下线")
        assert b.login("又一个")


def t_bot_accounts():
    """机器人账户：真人不能用，不上排行榜"""
    with Server() as s:
        Client(s, "杏仁饼", kind=1).close()
        wait_until(lambda: "杏仁饼：" in s.log(), "已下线")
        c = Client(s)
        assert not c.login("杏仁饼", (PASSWORD, "abcd")) and c.login_error[0] == E_TAKEN
        assert c.login("真人", (PASSWORD, "abcd"))
        c.send(GETHIST, b"\1")
        rank = c.expect(HIST)[2:].decode()
        assert "真人" in rank and "杏仁饼" not in rank


def t_table_rules():
    """非房主开始、一个人开始、坐满、房主离开后易主"""
    with Server() as s:
        a, b = Client(s, "甲"), Client(s, "乙")
        a.send(CREATE, s8("") + b"\2")
        a.expect(TSTATE)
        a.send(START)
        a.expect_error(E_STATE)
        b.send(JOIN, bytes([a.table]))
        b.expect(TSTATE)
        b.send(START)
        b.expect_error(E_OWNER)
        c = Client(s, "丙")
        c.send(JOIN, bytes([a.table]))
        c.expect_error(E_FULL)
        a.send(LEAVE)
        b.expect(TSTATE)
        c.send(JOIN, bytes([b.table]))
        c.expect(TSTATE)
        b.expect(TSTATE)
        b.send(START)                            # 现在乙是房主
        while c.state != 2:
            c.expect(TSTATE)


def t_room_numbers():
    """房间号：六位、互不相同；凭号能坐下；号码不对、坐满、已开打各有说法；从开桌到散桌不变，散了就作废"""
    with Server("-t", 30) as s:
        hosts = []
        for i in range(16):
            c = Client(s, f"房主{i}")
            c.send(CREATE, s8("") + bytes([2 if i == 0 else 6]))
            c.expect(TSTATE)
            hosts.append(c)
        rooms = [c.room for c in hosts]
        assert len(set(rooms)) == 16 and all(100000 <= x <= 999999 for x in rooms), rooms
        a, b, x = hosts[0], Client(s, "乙"), Client(s, "丙")
        listed = table_list(x)
        assert {t["room"] for t in listed.values()} == set(rooms) and listed[a.table]["room"] == a.room
        for bad in (0, 1, 99999, 1000000, 0xFFFFFFFF, next(n for n in range(100000, 100100) if n not in rooms)):
            x.send(JOINROOM, struct.pack("!I", bad))
            x.expect_error(E_NOTABLE)
        for junk in (b"", b"\1", struct.pack("!I", a.room) + b"x"):
            x.send(JOINROOM, junk)
            x.expect_error(E_NOTABLE)
        b.send(JOINROOM, struct.pack("!I", a.room))
        b.expect(TSTATE)
        assert (b.table, b.room) == (a.table, a.room)
        b.send(JOINROOM, struct.pack("!I", hosts[1].room))
        b.expect_error(E_STATE)                  # 已经坐着
        x.send(JOINROOM, struct.pack("!I", a.room))
        x.expect_error(E_FULL)
        a.send(LEAVE)                            # 房主换人，号码不变
        b.expect(TSTATE)
        while len(b.places) != 1:
            b.expect(TSTATE)
        assert b.room == rooms[0]
        a.send(JOINROOM, struct.pack("!I", rooms[0]))
        a.expect(TSTATE)
        b.send(START)
        for c in (a, b):
            while c.state != 2:
                c.expect(TSTATE)
            assert c.room == rooms[0]
        assert table_list(x)[a.table]["room"] == rooms[0]
        x.send(JOINROOM, struct.pack("!I", rooms[0]))
        x.expect_error(E_STARTED)
        x.send(JOIN, bytes([a.table]))
        x.expect_error(E_STARTED)
        play_to_end([a, b])
        wait_until(lambda: s.children() == [], "牌桌进程已回收")
        x.send(JOINROOM, struct.pack("!I", rooms[0]))
        x.expect_error(E_NOTABLE)                # 散了就作废
        seen = set(rooms)                        # 同一张桌子反复开，号码次次不同
        for _ in range(120):
            x.send(CREATE, s8("") + b"\6")
            x.expect(TSTATE)
            assert x.room not in seen, "房间号重复了"
            seen.add(x.room)
            x.send(LEAVE)


def seated(srv, spec, *args, **kw):
    """spec 形如 "甲 乙 *丙"，带 * 的是机器人。返回 Client 列表，已经开打"""
    cs = []
    for n in spec.split():
        cs.append(Client(srv, n.lstrip("*"), kind=1 if n[0] == "*" else 0))
        if len(cs) == 1:
            cs[0].send(CREATE, s8("") + bytes([6]))
        else:
            cs[-1].send(JOIN, bytes([cs[0].table]))
        cs[-1].expect(TSTATE)
    cs[0].send(START)
    for c in cs:
        while not (c.state == 2 and c.udp_port):
            c.expect(TSTATE)
    return cs


def fold_hand(cs):
    """这一手大家都弃牌给大盲。返回每个人的底牌 {座位: 两字节}，以及 HAND_END"""
    holes = {c.seat: c.expect(HOLE, 10) for c in cs}
    by = {c.seat: c for c in cs}
    while True:
        t, _, body = cs[0].recv(6)
        if t == TURN:
            d = turn(body)
            by[d["seat"]].send(ACTION, bytes([CHECK if d["call"] == 0 else FOLD]) + b"\0" * 4)
        elif t == HEND:
            return holes, hand_end(body)


def t_show_after_fold():
    """没摊牌的一手：默认谁的牌都不公开；谁想亮谁亮，只亮他自己的；亮一次就够；弃了牌的也能亮"""
    with Server("-t", 30, "-w", 3000) as s:
        k = mcast_socket(1)
        a, b, c = cs = seated(s, "甲 乙 丙")
        b.send(SHOWME, b"\1")
        b.expect_error(E_STATE)                  # 还没打完，亮不了
        holes, end = fold_hand(cs)
        assert end["can"] == 0b111 and end["over"] == 0 and end["pause"] == 3000 + 3000 * 27 // 100, end
        assert SHOW not in a.seen
        for w in (b, c):
            assert hand_end(w.expect(HEND)) == end and SHOW not in w.seen and SHOWN not in w.seen
        a.send(SHOWME, b"")
        a.expect_error(E_PROTO)
        a.send(SHOWME, b"\1")
        for w in cs:
            body = w.expect(SHOWN)
            assert body[0] == a.seat and body[1:3] == holes[a.seat] and body[3:] == b"\0"      # 没有公共牌，说不出牌型
        a.send(SHOWME, b"\1")                    # 再亮一次：没有第二条
        b.send(SHOWME, b"\0")                    # 明说不亮
        end_at = time.time() + 1.0
        while time.time() < end_at:
            try:
                t, _, body = c.recv(0.3)
            except TimeoutError:
                continue
            assert t != SHOWN, "没亮的牌被公开了"
        cards = set()                            # 直播里也只有甲的牌
        k.settimeout(0.5)
        try:
            while True:
                d, _ = k.recvfrom(2000)
                if HDR.unpack(d[:12])[2] == SNAPSHOT:
                    snap = snapshot(d[12:])
                    if snap["port"] == s.port:
                        cards |= {(x["seat"], x["c"]) for x in snap["seats"] if x["c"] != (255, 255)}
                        assert snap["room"] == a.room
        except socket.timeout:
            pass
        assert cards == {(a.seat, tuple(holes[a.seat]))}, cards
        c.expect(HSTART, 6)
        b.send(SHOWME, b"\1")
        b.expect_error(E_STATE)                  # 下一手开始了，来不及了
        hidden, end_at = 0, time.time() + 1.5    # 下一手的底牌必须重新扣上，上一手亮过的人也一样
        while time.time() < end_at:
            try:
                d, _ = k.recvfrom(2000)
            except socket.timeout:
                continue
            if HDR.unpack(d[:12])[2] == SNAPSHOT:
                snap = snapshot(d[12:])
                if snap["port"] == s.port and snap["hand"] == 2:
                    assert all(x["c"] == (255, 255) for x in snap["seats"]), "上一手亮过牌的人，这一手的底牌泄露了"
                    hidden += 1
        assert hidden > 0
        k.close()


def t_showdown_hides_losers():
    """摊牌：只有赢了底池的人亮，输的人默认不亮；他自己要亮才亮"""
    with Server("-t", 30, "-w", 1500) as s:
        k = mcast_socket(1)
        cs = seated(s, "甲 乙 丙")
        by = {c.seat: c for c in cs}
        hidden, may = 0, {}                      # may：每一手允许公开的 (座位, 底牌)
        for hand in range(1, 7):
            holes = {c.seat: c.expect(HOLE) for c in cs}
            shows, wins, board = None, set(), b""
            while True:
                t, _, body = cs[0].recv(8)
                if t == TURN:
                    d = turn(body)
                    by[d["seat"]].send(ACTION, bytes([CHECK if d["call"] == 0 else CALL]) + b"\0" * 4)
                elif t == BOARD:
                    board = body[2:]
                elif t == SHOW:
                    r, shows = Reader(body), {}
                    for _ in range(r.u(1)):
                        seat = r.u(1)
                        shows[seat] = (bytes([r.u(1), r.u(1)]), r.s())
                elif t == POT and body[0] == 0:
                    wins.add(body[2])
                elif t == HEND:
                    end = hand_end(body)
                    break
            assert shows is not None and set(shows) == wins and all(shows[x][0] == holes[x] for x in shows)
            losers = {c.seat for c in cs} - wins
            assert end["can"] == sum(1 << x for x in losers) and end["pause"] == 1500 + 1500 * 62 // 100
            hidden += len(losers)
            if losers:                           # 输的人里挑一个亮
                x = min(losers)
                by[x].send(SHOWME, b"\1")
                body = cs[0].expect(SHOWN)
                assert body[0] == x and body[1:3] == holes[x] and len(body) > 4 and len(board) == 5
            may[hand] = {(x, tuple(holes[x])) for x in wins | set(sorted(losers)[:1])}
        assert hidden > 0
        k.settimeout(0.3)
        seen = 0
        try:
            while True:
                d, _ = k.recvfrom(2000)
                if HDR.unpack(d[:12])[2] != SNAPSHOT:
                    continue
                snap = snapshot(d[12:])
                if snap["port"] == s.port and snap["hand"] in may:
                    for x in snap["seats"]:
                        if x["c"] != (255, 255):
                            assert snap["street"] == 4 and (x["seat"], x["c"]) in may[snap["hand"]], "直播里有不该亮的牌"
                            seen += 1
        except socket.timeout:
            pass
        assert seen > 0
        k.close()
        hist = os.listdir(os.path.join(s.dir, "data", "history"))
        text = open(os.path.join(s.dir, "data", "history", hist[0]), encoding="utf-8").read()
        assert "摊牌" in text and "亮牌" in text


def t_show_choices_speed_up():
    """真人都选好了就提前开下一手；有人刚亮牌，至少留一会儿给别人看；机器人不选也不耽误"""
    with Server("-t", 30, "-w", 6000) as s:
        a, b, bot = cs = seated(s, "甲 乙 *机器")
        _, end = fold_hand(cs)
        assert end["pause"] > 7000
        t0 = time.time()
        a.send(SHOWME, b"\0")
        try:
            a.expect(HSTART, 1.5 / SLOW)
            raise AssertionError("乙还没选就开下一手了")
        except TimeoutError:
            pass
        b.send(SHOWME, b"\0")
        a.expect(HSTART)
        assert time.time() - t0 < 4 * SLOW
        _, end = fold_hand(cs)
        a.send(SHOWME, b"\0")
        t0 = time.time()
        b.send(SHOWME, b"\1")
        a.expect(SHOWN)
        a.expect(HSTART, 6)
        assert 2.8 < time.time() - t0 < 5 * SLOW, "亮完牌要停 3 秒"
        _, end = fold_hand(cs)
        bot.send(SHOWME, b"\1")                  # 机器人也能亮，但不算“选好了”
        a.expect(SHOWN)
        b.close()                                # 走了的人不用等
        a.send(SHOWME, b"\0")
        a.expect(HSTART, 5)


def t_show_on_last_hand():
    """最后一手也能选：输的人选完才出名次；没人要选（都按规则亮了，或只有机器人能选）就马上出"""
    with Server("-t", 30, "-w", 4000) as s:
        for choice in (b"\0", b"\1"):
            cs = seated(s, "甲 乙")
            by, over = {c.seat: c for c in cs}, None
            while not over:
                t, _, body = cs[0].recv(15)
                if t == TURN:
                    by[turn(body)["seat"]].send(ACTION, bytes([ALLIN]) + b"\0" * 4)
                elif t == HEND:
                    e = hand_end(body)
                    if e["over"]:
                        over = e
                    else:                        # 平分了，再来一手
                        for c in cs:
                            c.send(SHOWME, b"\0")
            assert over["pause"] > 4000
            loser = next(c for c in cs if over["can"] >> c.seat & 1)
            winner = cs[1] if loser is cs[0] else cs[0]
            t0 = time.time()
            loser.send(SHOWME, choice)
            if choice == b"\1":
                assert winner.expect(SHOWN)[0] == loser.seat
            body = winner.expect(CLOSED, 6)
            took = time.time() - t0
            assert closed(body)["reason"] == 0 and (took < 1.5 * SLOW if choice == b"\0" else 1.8 < took < 4 * SLOW), took
            wait_until(lambda: s.children() == [], "牌桌进程已回收")
            for c in cs:
                c.close()
            wait_until(lambda: all(f"{n}：" in s.log() for n in "甲乙"), "已下线")
            time.sleep(0.2)
        a, bot = seated(s, "丙 *机器")
        by = {c.seat: c for c in (a, bot)}
        while True:
            t, _, body = a.recv(15)
            if t == TURN:
                by[turn(body)["seat"]].send(ACTION, bytes([ALLIN]) + b"\0" * 4)
            elif t == HEND:
                e = hand_end(body)
                if not e["over"]:
                    a.send(SHOWME, b"\0")
                elif not e["can"] >> a.seat & 1:  # 丙赢了，按规则已经亮了；机器人不选
                    assert e["pause"] == 0
                    a.expect(CLOSED, 2)
                    break
                else:
                    a.send(SHOWME, b"\0")
                    a.expect(CLOSED, 3)
                    break


def t_bot_table_closes_without_humans():
    """机器人桌：真人全走了（退出、断线、网关报告离开）就当场关闭；还有一个真人在就接着打"""
    with Server("-t", 30) as s:
        for how in ("quit", "close", "away", "leave"):
            a, b1, b2 = cs = seated(s, f"真人{how} *甲{how} *乙{how}")
            a.expect(TURN)                       # 正打到一半
            t0 = time.time()
            if how == "quit":
                a.send(QUIT)
                a.k.shutdown(socket.SHUT_WR)
                assert HIST in a.read_eof()
            elif how == "close":
                a.close()
            else:                                # leave：终端里认输了，人还连着，在等回大厅
                a.send(*((PRESENCE, b"\0") if how == "away" else (LEAVE,)))
            e = closed(b1.expect(CLOSED))
            assert time.time() - t0 < 1.5 * SLOW
            assert e["reason"] == 3 and e["places"][a.name] == (3, 0), e
            assert sorted(p for p, _ in e["places"].values()) == [1, 2, 3] and sum(m for _, m in e["places"].values()) == 3000
            b2.expect(CLOSED)
            wait_until(lambda: s.children() == [], "牌桌进程已回收")
            b1.send(LIST)
            assert b1.expect(TLIST)[0] == 0, "大厅里不该还有这一桌"
            acc = s.accounts()                   # 走的人输掉报名费，不是当成牌桌出错退款
            assert acc[a.name] == 9000 and sorted((acc[b1.name], acc[b2.name])) == [9000, 12000], acc
            assert "异常" not in s.log()
            if how in ("away", "leave"):         # 连接还在：回到大厅，什么都能用
                assert closed(a.expect(CLOSED))["reason"] == 3
                if how == "away":
                    a.send(PRESENCE, b"\1")      # 晚到一步，不该报错
                a.send(LIST)
                a.expect(TLIST)
                assert a.seen.count(ERROR) == (how == "leave")      # 认输那一句说明
        assert sum(s.accounts().values()) == 120000
        wins = [int(l.split()[3]) for l in open(os.path.join(s.dir, "data", "accounts.txt"), encoding="utf-8")]
        assert sum(wins) == 0 and "夺得" not in s.log(), "提前关闭不算夺冠"
        assert s.log().count("真人都离开了，牌局关闭") >= 4

        a, b, bot = seated(s, "子 丑 *寅")       # 两个真人：走一个不关
        a.send(QUIT)
        a.k.shutdown(socket.SHUT_WR)
        a.read_eof()
        b.expect(HSTART, 6)
        b.send(PRESENCE, b"\0")
        assert closed(bot.expect(CLOSED))["places"]["寅"][0] == 1

        a, b, bot = seated(s, "卯 辰 *巳")       # 走了又回来，就不算走
        a.send(PRESENCE, b"\0")
        time.sleep(0.3)
        a.send(PRESENCE, b"\1")
        time.sleep(0.3)
        b.close()
        time.sleep(0.5)
        assert len(s.children()) == 1 and CLOSED not in bot.seen
        a.send(PRESENCE, b"\0")
        bot.expect(CLOSED)


def t_human_table_plays_on():
    """没有机器人的桌：人走了（浏览器离开）也打到分出胜负；全是机器人的桌不受影响"""
    with Server("-t", 30) as s:
        a, b, c = cs = seated(s, "甲 乙 丙")
        for x in cs:
            x.send(PRESENCE, b"\0")
        time.sleep(0.8)
        assert len(s.children()) == 1
        assert table_list(Client(s, "路人"))[a.table]["state"] == 2, "没分出胜负，大厅里要一直有"
        e = closed(play_to_end(cs))
        assert e["reason"] == 0
        wait_until(lambda: s.children() == [], "牌桌进程已回收")
        bots = seated(s, "*机1 *机2 *机3")
        time.sleep(0.5)
        assert len(s.children()) == 1
        assert closed(play_to_end(bots))["reason"] == 0


def t_presence_from_lobby_is_ignored():
    """不在比赛中说“我走了”“我要亮牌”：不理，也不报错"""
    with Server() as s:
        a = Client(s, "甲")
        for body in (b"\0", b"\1", b"", b"xx"):
            a.send(PRESENCE, body)
            a.send(SHOWME, body)
        a.send(CREATE, s8("") + b"\6")
        a.expect(TSTATE)
        a.send(PRESENCE, b"\0")
        a.send(LIST)
        a.expect(TLIST)
        assert ERROR not in a.seen


def t_illegal_bets():
    """没轮到、下太少、下太多、负数（无符号溢出）、未知动作：一律拒绝，状态不变"""
    with Server("-t", 30) as s:
        cs = seat_players(s, "甲", "乙")
        d = turn(cs[0].expect(TURN))
        me, other = (cs[0], cs[1]) if cs[0].seat == d["seat"] else (cs[1], cs[0])
        for c in (me, other):
            if c is not cs[0]:
                c.expect(TURN)
        other.send(ACTION, bytes([CALL]) + b"\0" * 4)
        other.expect_error(E_ACTION)
        for act, amt in ((CHECK, 0), (RAISE, 1), (RAISE, d["hi"] + 1), (RAISE, 0xFFFFFFFF),
                         (BET, 100), (99, 0), (0, 0), (8, 0)):
            me.send(ACTION, bytes([act]) + struct.pack("!I", amt))
            me.expect_error(E_ACTION)
        me.send(ACTION, b"\1")                   # 负载太短
        me.expect_error(E_PROTO)
        me.send(ACTION, bytes([CALL]) + b"\0" * 4)
        other.expect(PACTION)


def t_hole_cards_are_private():
    """每人每手只收到自己的两张牌；别人的连接上不出现"""
    with Server("-t", 30) as s:
        cs = seat_players(s, "甲", "乙", "丙")
        holes = [c.expect(HOLE) for c in cs]
        assert all(len(h) == 2 and h[0] < 52 and h[1] < 52 for h in holes)
        assert len({x for h in holes for x in h}) == 6, "底牌重复"
        time.sleep(0.3)
        for c in cs:
            c.k.setblocking(False)
            try:
                c.buf += c.k.recv(65536)
            except BlockingIOError:
                pass
            types = []
            while len(c.buf) >= 12:
                n = HDR.unpack(c.buf[:12])[3]
                types.append(c.buf[5])
                c.buf = c.buf[12 + n:]
            assert HOLE not in types and SHOW not in types


def t_turn_timeout():
    """不说话：倒计时到点自动弃牌，牌局继续"""
    with Server("-t", 1) as s:
        cs = seat_players(s, "甲", "乙")
        t0 = time.time()
        while True:
            body = cs[0].expect(PACTION, 5)
            if body[1] in (FOLD, CHECK):
                break
        assert body[1] == FOLD and body[2] == 1, "应为自动弃牌"
        assert 0.8 < time.time() - t0 < 3 * SLOW
        cs[0].expect(HSTART)                     # 下一手照常开始


def t_disconnect_midgame():
    """打到一半拔网线（直接关 socket）：判离场，其他人接着打，大厅最后清理干净"""
    with Server("-t", 30) as s:
        cs = seat_players(s, "甲", "乙", "丙")
        cs[2].close()
        time.sleep(0.2)
        play = {c.seat: c for c in cs[:2]}
        while True:
            t, _, body = cs[0].recv(10)
            if t == TURN and turn(body)["seat"] in play:
                play[turn(body)["seat"]].raw(frame(ACTION, bytes([ALLIN]) + b"\0" * 4))
            elif t == CLOSED:
                break
        wait_until(lambda: s.children() == [], "牌桌进程已回收")
        # 丙的接收缓冲里还有没读的数据就 close，系统发的是 RST 而不是 FIN，两种断开原因都可能
        wait_until(lambda: any("断开" in l and " 丙：" in l for l in s.log().splitlines()), "丙被清理")
        assert sum(s.accounts().values()) == 30000


def t_quit_midgame_half_close():
    """比赛中退出：发 QUIT + shutdown(SHUT_WR)，应很快读到结算和 EOF。
    父进程还握着同一条连接，子进程若只 close 不 shutdown，这里会一直等到比赛结束。"""
    with Server("-t", 30) as s:
        cs = seat_players(s, "甲", "乙", "丙")
        q = cs[1]
        t0 = time.time()
        q.send(QUIT)
        q.k.shutdown(socket.SHUT_WR)
        types = q.read_eof()
        assert HIST in types, "应收到结算"
        assert time.time() - t0 < 1.5 * SLOW, "EOF 来得太慢"
        assert len(s.children()) == 1, "比赛应还在进行"


def t_quit_lobby_half_close():
    with Server() as s:
        c = Client(s, "再见")
        c.send(QUIT)
        c.k.shutdown(socket.SHUT_WR)
        assert c.read_eof()[-1] == HIST
        wait_until(lambda: "再见：正常退出" in s.log(), "大厅读到 EOF")


def t_frames_survive_fork():
    """START 和一句聊天粘在同一个包里：聊天在 fork 之前就被大厅读进了缓冲，
    应由子进程处理，且只处理一次"""
    with Server("-t", 30) as s:
        cs = seat_players(s, "甲", "乙", start=False)
        m = s8("") + s8("开打啦")
        cs[0].raw(frame(START) + frame(CHAT, m))
        n = 0
        end = time.time() + 1.5 * SLOW
        while time.time() < end:
            try:
                t, _, body = cs[1].recv(0.5)
            except TimeoutError:
                continue
            if t == CHAT:
                r = Reader(body)
                assert (r.s(), r.s()) == ("甲", "开打啦")
                n += 1
        assert n == 1, f"聊天出现了 {n} 次"
        play_to_end(cs)                          # 回到大厅后，大厅不能把自己那份旧缓冲再处理一遍
        for c in cs:
            try:
                while True:
                    assert c.recv(0.5)[0] != CHAT, "聊天被大厅又发了一遍"
            except TimeoutError:
                pass


def t_frames_survive_finish():
    """每个 ACTION 后面粘一个 LIST_TABLES。比赛中它该被牌桌拒绝；
    粘在最后一个 ACTION 后面的那个，会被子进程读走但没处理，应随结果文件交回大厅并得到回应"""
    with Server("-t", 30) as s:
        cs = seat_players(s, "甲", "乙")
        play_to_end(cs, extra=frame(LIST))
        got = 0
        for c in cs:
            try:
                c.expect(TLIST, 1.5)
                got += 1
            except TimeoutError:
                pass
        assert got >= 1, "交接时丢了一帧"
        cs[0].send(LIST)
        cs[0].expect(TLIST)


def t_half_frame_survives_finish():
    """每个 ACTION 后面粘半个 LIST_TABLES，比赛结束后再补上后半个：帧边界不能错位"""
    with Server("-t", 30) as s:
        cs = seat_players(s, "甲", "乙")
        by_seat = {c.seat: c for c in cs}
        half = {c: b"" for c in cs}
        lst = frame(LIST)
        while True:
            t, _, body = cs[0].recv(10)
            if t == TURN:
                c = by_seat[turn(body)["seat"]]
                c.raw(half[c] + frame(ACTION, bytes([ALLIN]) + b"\0" * 4) + lst[:7])
                half[c] = lst[7:]                # 下次先补完上次那半帧
            elif t == CLOSED:
                break
        for c in cs:
            if c is not cs[0]:
                c.expect(CLOSED, 5)
            c.raw(half[c] or lst)
            c.expect(TLIST)


def t_history_chunks():
    """下载牌谱会分成多块，每一块都必须是完整的 UTF-8，不能把汉字切成两半"""
    with Server("-t", 30) as s:
        cs = seat_players(s, "甲乙丙丁", "戊己庚辛")
        play_to_end(cs, calm_hands=20)
        cs[0].send(GETHIST, b"\2")
        chunks = []
        while True:
            body = cs[0].expect(HIST)
            assert body[0] == 2
            chunks.append(body[2:])
            if body[1]:
                break
        assert len(chunks) > 3, "牌谱太短，没有测到分块"
        for c in chunks:
            c.decode("utf-8")                    # 切断汉字会在这里抛异常
            assert len(c) <= 1000
        text = b"".join(chunks).decode("utf-8")
        assert "第 20 手" in text and "夺冠" in text
        assert "你的底牌" not in text


def t_resync_after_kill():
    """子进程读走半帧之后被 kill -9：后半帧成了孤儿，大厅应跳过它，认出后面的完整帧"""
    with Server("-t", 30) as s:
        cs = seat_players(s, "甲", "乙")
        f = frame(CHAT, s8("") + s8("x" * 100))
        cs[0].raw(f[:40])
        time.sleep(0.3)                          # 等子进程把前半截读走
        os.kill(s.children()[0][0], signal.SIGKILL)
        body = cs[0].expect(CLOSED)
        assert body[1] == 1                      # 原因：崩溃
        cs[0].raw(f[40:] + frame(LIST))
        cs[0].expect(TLIST)
        cs[0].send(LIST)
        cs[0].expect(TLIST)
        assert s.accounts() == {"甲": 10000, "乙": 10000}, "应全额退款"


def t_kill_is_isolated():
    """两桌同时打，kill -9 第一桌，第二桌不受影响，没有僵尸"""
    with Server("-t", 30) as s:
        a = seat_players(s, "甲1", "甲2")
        b = seat_players(s, "乙1", "乙2")
        pids = sorted(p for p, _ in s.children())
        assert len(pids) == 2
        os.kill(pids[0], signal.SIGKILL)
        a[0].expect(CLOSED)
        a[1].expect(CLOSED)
        a[0].send(CREATE, s8("") + b"\2")        # 同一条连接立刻能再开一桌
        a[0].expect(TSTATE)
        b[0].expect(HOLE)
        kids = s.children()
        assert [p for p, _ in kids] == [pids[1]] and not any("Z" in st for _, st in kids)
        play_to_end(b)


def t_child_holds_no_foreign_fds():
    """比赛开始前就在大厅的路人，被大厅断开时应立刻收到 EOF。
    子进程若没关掉继承来的别人的 fd，引用计数不归零，路人会一直等到比赛结束"""
    with Server("-t", 30) as s:
        passer = Client(s, "路人")
        cs = seat_players(s, "甲", "乙")
        assert s.fds(s.children()[0][0]) == len(cs) + 2      # 两条 TCP + 牌桌 UDP + 后台线程 UDP
        t0 = time.time()
        passer.raw(b"garbage garbage garbage")
        passer.read_eof()
        assert time.time() - t0 < 1.5 * SLOW


def t_udp_cannot_change_game():
    """把 ACTION 塞进 UDP 发给牌桌和大厅：毫无作用；乱发 UDP 也不会崩"""
    with Server("-t", 30) as s:
        cs = seat_players(s, "甲", "乙")
        d = turn(cs[0].expect(TURN))
        u = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        fold = frame(ACTION, bytes([FOLD]) + b"\0" * 4)
        for port in (s.port, cs[0].udp_port):
            for pkt in (fold, b"", b"x", os.urandom(1400), frame(PING, b"short"),
                        frame(SNAPSHOT, os.urandom(50)), frame(STATUS, os.urandom(22)),
                        frame(DANMAKU, b"\xff" * 20), frame(DISCOVER, b"")):
                u.sendto(pkt, ("127.0.0.1", port))
        time.sleep(0.3)
        by = {c.seat: c for c in cs}
        by[d["seat"]].send(ACTION, bytes([CALL]) + b"\0" * 4)    # 还是轮到他，说明没被弃牌
        body = cs[0].expect(PACTION)
        assert body[0] == d["seat"] and body[1] == CALL and body[2] == 0


def t_ping_auth():
    """心跳：原样回送；token 不对的不理"""
    with Server("-t", 30) as s:
        cs = seat_players(s, "甲", "乙")
        u = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        u.settimeout(1)
        me = cs[0]
        for port in (s.port, me.udp_port):
            body = struct.pack("!III", me.id, me.token, 123456)
            u.sendto(frame(PING, body, seq=42), ("127.0.0.1", port))
            d, _ = u.recvfrom(2000)
            assert HDR.unpack(d[:12])[2:] == (PONG, 12, 42) and d[12:] == body
            u.sendto(frame(PING, struct.pack("!III", me.id, me.token ^ 1, 1)), ("127.0.0.1", port))
            try:
                u.recvfrom(2000)
                raise AssertionError("token 错误也得到了回应")
            except socket.timeout:
                pass


def mcast_socket(table):
    k = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    k.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    if hasattr(socket, "SO_REUSEPORT"):
        k.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEPORT, 1)
    k.bind(("", 5483 + table))
    k.setsockopt(socket.IPPROTO_IP, socket.IP_ADD_MEMBERSHIP,
                 socket.inet_aton(f"239.68.78.{table}") + socket.inet_aton("127.0.0.1"))
    k.settimeout(3)
    return k


def snapshot(b):
    r = Reader(b)
    d = dict(epoch=r.u(4), table=r.u(1), udp=r.u(2), hand=r.u(4), pot=r.u(4), sb=r.u(4), bb=r.u(4),
             street=r.u(1), button=r.u(1), to_act=r.u(1), shown=r.u(1))
    d["board"] = [r.u(1) for _ in range(r.u(1))]
    d["seats"] = [dict(seat=r.u(1), flags=r.u(1), c=(r.u(1), r.u(1)), stack=r.u(4), bet=r.u(4), name=r.s())
                  for _ in range(r.u(1))]
    d["room"], d["name"], d["last"], d["port"] = r.u(4), r.s(), r.s(), r.u(2)
    return d


def t_multicast_never_leaks_holes():
    """观战直播里，摊牌之前任何人的底牌都必须是 0xFF"""
    with Server("-t", 30) as s:
        k = mcast_socket(1)
        cs = seat_players(s, "甲", "乙")
        hidden = 0
        shown = 0
        for c in cs:
            c.expect(HOLE)
        k.settimeout(1.2)
        closed = [None]
        import threading
        th = threading.Thread(target=lambda: closed.__setitem__(0, play_to_end(cs)))
        time.sleep(1.3 * SLOW)                   # 先让还没摊牌时的快照流出来
        started = False
        end = time.time() + 8 * SLOW
        while time.time() < end:
            try:
                d, _ = k.recvfrom(2000)
            except socket.timeout:
                if started and not th.is_alive():
                    break
                continue
            if HDR.unpack(d[:12])[2] != SNAPSHOT:
                continue
            snap = snapshot(d[12:])
            if snap["port"] != s.port:
                continue
            for x in snap["seats"]:
                if x["c"] == (0xFF, 0xFF):
                    hidden += 1
                else:
                    assert snap["street"] == 4 and snap["shown"], "还没摊牌就泄露了底牌"
                    shown += 1
            if not started and hidden >= 2:
                started = True
                th.start()
        th.join(10)
        assert hidden > 0 and shown > 0, (hidden, shown)
        k.close()


def t_danmaku():
    """观众发弹幕：UDP 单播到牌桌，牌桌多播给所有人；每秒限 5 条"""
    with Server("-t", 30) as s:
        k = mcast_socket(1)
        cs = seat_players(s, "甲", "乙")
        u = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        for i in range(50):
            u.sendto(frame(DANMAKU, s8("路人") + s8(f"加油{i}")), ("127.0.0.1", cs[0].udp_port))
        n = 0
        end = time.time() + 0.8
        while time.time() < end:
            k.settimeout(max(0.05, end - time.time()))
            try:
                d, _ = k.recvfrom(2000)
            except socket.timeout:
                break
            n += HDR.unpack(d[:12])[2] == DANMAKU
        assert 1 <= n <= 10, n
        k.close()


def t_slow_reader():
    """一个人只连接不收数据，别人拼命聊天：他被踢掉，其他人不受影响"""
    with Server("-t", 30) as s:
        a, b = Client(s, "甲"), Client(s, "乙")
        lazy = Client(s, "懒", rcvbuf=2048)
        a.send(CREATE, s8("") + b"\6")
        a.expect(TSTATE)
        for c in (b, lazy):
            c.send(JOIN, bytes([a.table]))
        b.expect(TSTATE)
        time.sleep(0.2)
        a.send(START)
        while a.state != 2:
            a.expect(TSTATE)
        msg = frame(CHAT, s8("") + s8("x" * 250))
        end = time.time() + 20 * SLOW
        a.k.settimeout(0.2)
        while "懒 离开牌桌" not in s.log() and time.time() < end:
            b.raw(msg * 50)
            for c in (a, b):                     # 甲、乙照常收
                c.k.settimeout(0.05)
                try:
                    while True:
                        if not c.k.recv(1 << 20):
                            raise EOFError
                except socket.timeout:
                    pass
        assert "懒 离开牌桌：发送失败" in s.log()
        assert len(s.children()) == 1


def t_restart_immediately():
    """服务器主动断开所有连接后立刻重启：SO_REUSEADDR 让 bind 不受 TIME_WAIT 影响"""
    with Server() as s:
        cs = [Client(s, f"玩家{i}") for i in range(5)]
        s.stop()
        for c in cs:
            c.read_eof()
        for _ in range(3):
            s.start()
            Client(s, "又来了").close()
            s.stop()
        assert "Address already in use" not in s.log()


def t_ctrl_c_midgame():
    """比赛中 Ctrl+C（信号发给整个进程组）：牌桌收尾、退款、没有孤儿进程"""
    with Server("-t", 30) as s:
        cs = seat_players(s, "甲", "乙")
        kids = [p for p, _ in s.children()]
        for p in kids + [s.p.pid]:
            os.kill(p, signal.SIGINT)
        assert s.p.wait(10 * SLOW) == 0
        body = cs[0].expect(CLOSED)
        assert body[1] == 2                      # 原因：服务器关闭
        time.sleep(0.2)
        for p in kids:
            try:
                os.kill(p, 0)
                raise AssertionError("牌桌进程成了孤儿")
            except ProcessLookupError:
                pass
        assert s.accounts() == {"甲": 10000, "乙": 10000}


def t_lobby_crash_refunds():
    """大厅被 kill -9：磁盘上的账户没扣报名费，重启后自动等于退款"""
    with Server("-t", 30) as s:
        cs = seat_players(s, "甲", "乙")         # 必须留着引用，否则 socket 被回收，比赛就结束了
        kids = [p for p, _ in s.children()]
        s.p.kill()
        s.p.wait()
        assert s.accounts() == {"甲": 10000, "乙": 10000}
        assert len(cs) == 2
        for p in kids:
            os.kill(p, 0)                        # 牌桌成了孤儿但还活着，没有陪葬
        s.start()
        Client(s, "新来的").close()
        for p in kids:
            os.kill(p, signal.SIGKILL)


def t_no_leak_over_many_games():
    """连打 27 场：大厅的 fd 数不变，没有僵尸，没有残留结果文件"""
    with Server("-t", 30) as s:
        pairs = [[Client(s, f"甲{k}"), Client(s, f"乙{k}")] for k in range(3)]
        before = None
        for cs in pairs:
            for _ in range(9):                   # 报名费 1000、本金 10000：9 场之内不可能破产
                cs[0].send(CREATE, s8("") + b"\2")
                cs[0].expect(TSTATE)
                cs[1].send(JOIN, bytes([cs[0].table]))
                cs[1].expect(TSTATE)
                cs[0].send(START)
                for c in cs:
                    while c.state != 2:
                        c.expect(TSTATE)
                play_to_end(cs)
                cs[1].expect(CLOSED, 5)
                if before is None:               # 打完第一场再数：Linux 上没发过数据的 UDP socket 还没绑端口，lsof 看不到它
                    wait_until(lambda: s.children() == [], "没有僵尸")
                    before = s.fds()
        cs[0].send(LIST)
        cs[0].expect(TLIST)
        wait_until(lambda: s.children() == [], "没有僵尸")
        assert s.fds() == before, (before, s.fds())
        assert os.listdir(os.path.join(s.dir, "data", "results")) == []
        assert sum(s.accounts().values()) == 60000      # 筹码守恒


def t_idle_cpu():
    """没人说话时大厅和牌桌都应睡在 select 里，不空转"""
    with Server("-t", 30) as s:
        cs = seat_players(s, "甲", "乙")
        pids = [s.p.pid] + [p for p, _ in s.children()]
        assert len(cs) == 2 and len(pids) == 2

        def cpu(pid):
            out = subprocess.run(["ps", "-o", "time=", "-p", str(pid)], capture_output=True, text=True).stdout.strip()
            m, sec = out.split(":")[-2:]
            return float(m) * 60 + float(sec)

        a = [cpu(p) for p in pids]
        time.sleep(3)
        b = [cpu(p) for p in pids]
        for x, y in zip(a, b):
            assert y - x < 0.3, f"3 秒里用了 {y - x:.2f} 秒 CPU"


def t_connection_flood():
    """超过上限的连接被礼貌拒绝，已在线的人不受影响"""
    with Server() as s:
        me = Client(s, "在线")
        ks = []
        for _ in range(160):                     # 大厅最多 128 个名额
            k = socket.create_connection(("127.0.0.1", s.port), 2)
            ks.append(k)
        time.sleep(0.5)
        me.send(LIST)
        me.expect(TLIST)
        for k in ks:
            k.close()
        time.sleep(0.5)
        Client(s, "后来的").close()


def run_all(scope, only):
    tests = [(n, f) for n, f in scope.items() if n.startswith("t_") and callable(f)]
    bad = 0
    for n, f in tests:
        if only and n not in only:
            continue
        t0 = time.time()
        try:
            f()
            print(f"  通过 {n}  ({time.time() - t0:.1f}s)  {(f.__doc__ or '').strip().splitlines()[0] if f.__doc__ else ''}")
        except Exception as e:
            bad += 1
            print(f"  失败 {n}: {type(e).__name__}: {e}")
            import traceback
            traceback.print_exc()
        sys.stdout.flush()
    print("全部通过" if bad == 0 else f"{bad} 个失败")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(run_all(globals(), sys.argv[2:]))
