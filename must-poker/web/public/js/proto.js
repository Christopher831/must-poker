// proto.js —— 和 C 那边 proto.h / messages.c 一一对应的协议编解码。
// 12 字节帧头："MUST" | 版本 u8 | 类型 u8 | 长度 u16 | 序号 u32，全部网络字节序。
// DataView 默认就是大端，正好是网络字节序，不用转换。

export const VERSION = 2;
export const T = {
  HELLO: 0x01, LOGIN: 0x02, LOGIN_OK: 0x03, LOGIN_ERR: 0x04, QUIT: 0x05, ERROR: 0x06,
  LIST_TABLES: 0x10, TABLE_LIST: 0x11, CREATE_TABLE: 0x12, JOIN_TABLE: 0x13, LEAVE_TABLE: 0x14,
  START: 0x15, TABLE_STATE: 0x16, TABLE_CLOSED: 0x17, GET_HISTORY: 0x18, HISTORY_DATA: 0x19, CHAT: 0x1a,
  JOIN_ROOM: 0x1b, PRESENCE: 0x1c,
  HAND_START: 0x30, HOLE_CARDS: 0x31, YOUR_TURN: 0x32, ACTION: 0x33, PLAYER_ACTION: 0x34,
  COMMUNITY_CARDS: 0x35, SHOWDOWN: 0x36, POT_AWARD: 0x37, HAND_END: 0x38, SHOW: 0x39, SHOW_CARDS: 0x3a,
  GW_RESUME: 0x40, GW_LOGOUT: 0x41, GW_EXIT: 0x42, GW_WATCH: 0x43, GW_DANMAKU: 0x44, GW_ADD_BOT: 0x45,
  GW_DEL_BOT: 0x46, GW_PING: 0x47,
  GW_SESSION: 0x50, GW_RESUMED: 0x51, GW_REPLAYED: 0x52, GW_GONE: 0x53, GW_PULSE: 0x54, GW_PONG: 0x55,
  GW_ERROR: 0x56,
  SNAPSHOT: 0x84, TICKER: 0x85, DANMAKU: 0x86,
};

const NAME = Object.fromEntries(Object.entries(T).map(([k, v]) => [v, k]));
export const typeName = (t) => NAME[t] ?? `0x${t.toString(16).padStart(2, '0')}`;

// 一帧走的是哪条路：浏览器和网关之间永远是 WebSocket，这里说的是它在服务器那一侧怎么走
export function via(type) {
  if (type & 0x80) return 'udp';
  return type >= 0x40 && type <= 0x5f ? 'gw' : 'tcp';
}

export const ACT = { FOLD: 1, CHECK: 2, CALL: 3, BET: 4, RAISE: 5, ALLIN: 6, SB: 7, BB: 8 };
export const ACT_NAME = ['', '弃牌', '过牌', '跟注', '下注', '加注', '全下', '小盲', '大盲'];
export const SEAT = { CONNECTED: 1, ALIVE: 2, IN_HAND: 4, ALLIN: 8, HB_LOST: 16, BOT: 32 };
export const WAITING = 1, PLAYING = 2;
export const TURN_F = { CAN_CHECK: 1, CAN_RAISE: 2, IS_BET: 4 };
export const GONE = { UNKNOWN: 1, BUSY: 2, TAKEN: 3, UPSTREAM: 4, RESTART: 5, LOGOUT: 6 };
export const ERR = { NAME_TAKEN: 4, SHUTDOWN: 11, PASSWORD: 12, STARTED: 13 };
export const CLOSED = { NORMAL: 0, CRASHED: 1, ABORTED: 2, EMPTY: 3 };     // EMPTY：机器人桌上真人都走了
export const CARD_NONE = 0xff;

const enc = new TextEncoder(), dec = new TextDecoder();

export class Writer {
  #b = [];
  u8(v) { this.#b.push(v & 255); return this; }
  u16(v) { return this.u8(v >> 8).u8(v); }
  u32(v) { return this.u8(v >>> 24).u8(v >>> 16).u8(v >>> 8).u8(v); }
  str(s) {
    let b = enc.encode(s);
    if (b.length > 255) {              // 退到一个完整字符的边界再截
      let n = 255;
      while (n > 0 && (b[n] & 0xc0) === 0x80) n--;
      b = b.subarray(0, n);
    }
    this.u8(b.length);
    this.#b.push(...b);
    return this;
  }
  get bytes() { return Uint8Array.from(this.#b); }
}

export class Reader {
  constructor(bytes) {
    this.b = bytes;
    this.v = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
    this.i = 0;
  }
  u8() { const x = this.v.getUint8(this.i); this.i += 1; return x; }
  u16() { const x = this.v.getUint16(this.i); this.i += 2; return x; }
  u32() { const x = this.v.getUint32(this.i); this.i += 4; return x; }
  bytes(n) { const x = this.b.subarray(this.i, this.i + n); this.i += n; return x; }
  str() { return dec.decode(this.bytes(this.u8())); }
  list(n, f) { return Array.from({ length: n }, () => f(this)); }
  get left() { return this.b.length - this.i; }
}

export const HDR = 12;

export function pack(type, seq, body = new Uint8Array()) {
  const out = new Uint8Array(HDR + body.length);
  const v = new DataView(out.buffer);
  out.set([0x4d, 0x55, 0x53, 0x54, VERSION, type]);      // "MUST"，版本，类型
  v.setUint16(6, body.length);
  v.setUint32(8, seq);
  out.set(body, HDR);
  return out;
}

// 网关换了协议版本：手里这份网页是旧的，得刷新
export class OtherVersion extends Error {}

export function unpack(bytes) {
  const r = new Reader(bytes);
  if (bytes.length < HDR || r.u32() !== 0x4d555354) throw new Error('魔数不对');
  const ver = r.u8(), type = r.u8(), length = r.u16(), seq = r.u32();
  if (ver !== VERSION) throw new OtherVersion(`协议版本 ${ver}，这个页面是 ${VERSION}`);
  if (bytes.length !== HDR + length) throw new Error('帧头不对');
  return { ver, type, length, seq, body: bytes.subarray(HDR), raw: bytes };
}

// ---- 每种消息 ----

const seatInfo = (r) => ({ seat: r.u8(), flags: r.u8(), place: r.u8(), pid: r.u32(), stack: r.u32(), name: r.str() });

const DEC = {
  [T.HELLO]: (r) => ({ banner: r.str(), server: r.str() }),
  [T.LOGIN_OK]: (r) => ({ id: r.u32(), token: r.u32(), chips: r.u32(), udpPort: r.u16() }),
  [T.LOGIN_ERR]: (r) => ({ code: r.u8(), ref: r.u32(), text: r.str() }),
  [T.ERROR]: (r) => ({ code: r.u8(), ref: r.u32(), text: r.str() }),
  [T.TABLE_LIST]: (r) => ({
    tables: r.list(r.u8(), () => ({
      id: r.u8(), state: r.u8(), seated: r.u8(), max: r.u8(), hand: r.u32(), room: r.u32(), name: r.str(), owner: r.str(),
    })),
  }),
  [T.TABLE_STATE]: (r) => ({
    id: r.u8(), state: r.u8(), max: r.u8(), owner: r.u8(), udpPort: r.u16(), livePort: r.u16(), room: r.u32(), name: r.str(),
    seats: r.list(r.u8(), seatInfo),
  }),
  [T.TABLE_CLOSED]: (r) => ({
    id: r.u8(), reason: r.u8(), text: r.str(),
    places: r.list(r.u8(), () => ({ place: r.u8(), prize: r.u32(), name: r.str() })),
  }),
  [T.HISTORY_DATA]: (r) => ({ kind: r.u8(), last: r.u8(), text: dec.decode(r.bytes(r.left)) }),
  [T.CHAT]: (r) => ({ from: r.str(), text: r.str() }),
  [T.HAND_START]: (r) => ({
    hand: r.u32(), sb: r.u32(), bb: r.u32(), level: r.u8(), button: r.u8(), sbSeat: r.u8(), bbSeat: r.u8(),
  }),
  [T.HOLE_CARDS]: (r) => ({ cards: [r.u8(), r.u8()] }),
  [T.YOUR_TURN]: (r) => ({
    seat: r.u8(), flags: r.u8(), timeout: r.u16(), toCall: r.u32(), minTo: r.u32(), maxTo: r.u32(), pot: r.u32(),
  }),
  [T.PLAYER_ACTION]: (r) => ({
    seat: r.u8(), action: r.u8(), auto: r.u8(), amount: r.u32(), bet: r.u32(), stack: r.u32(), pot: r.u32(),
  }),
  [T.COMMUNITY_CARDS]: (r) => ({ street: r.u8(), cards: r.list(r.u8(), () => r.u8()) }),
  [T.SHOWDOWN]: (r) => ({ shows: r.list(r.u8(), () => ({ seat: r.u8(), cards: [r.u8(), r.u8()], hand: r.str() })) }),
  [T.POT_AWARD]: (r) => ({ kind: r.u8(), index: r.u8(), seat: r.u8(), amount: r.u32() }),
  [T.HAND_END]: (r) => ({ hand: r.u32(), pause: r.u32(), canShow: r.u8(), over: r.u8() }),
  [T.SHOW_CARDS]: (r) => ({ seat: r.u8(), cards: [r.u8(), r.u8()], hand: r.str() }),
  [T.GW_SESSION]: (r) => ({ token: r.str(), name: r.str() }),
  [T.GW_RESUMED]: (r) => ({ pending: r.u8(), turnAge: r.u32() }),
  [T.GW_REPLAYED]: () => ({}),
  [T.GW_GONE]: (r) => ({ why: r.u8(), text: r.str() }),
  [T.GW_PULSE]: (r) => ({
    up: r.u8(), online: r.u16(), tables: r.u8(),
    live: r.list(r.u8(), () => ({
      id: r.u8(), alive: r.u8(), seats: r.u8(), hand: r.u32(), pot: r.u32(), bb: r.u32(), name: r.str(),
    })),
  }),
  [T.GW_PONG]: (r) => ({
    t: r.u32(), rttUs: r.u32(), loss: r.u8(), samples: r.u8(), unreachable: r.u8(),
    tcpTx: r.u32(), tcpRx: r.u32(), udpTx: r.u32(), udpRx: r.u32(),
  }),
  [T.GW_ERROR]: (r) => ({ code: r.u8(), text: r.str() }),
  [T.SNAPSHOT]: (r) => ({
    epoch: r.u32(), id: r.u8(), udpPort: r.u16(), hand: r.u32(), pot: r.u32(), sb: r.u32(), bb: r.u32(),
    street: r.u8(), button: r.u8(), toAct: r.u8(), shown: r.u8(), board: r.list(r.u8(), () => r.u8()),
    seats: r.list(r.u8(), () => ({
      seat: r.u8(), flags: r.u8(), cards: [r.u8(), r.u8()], stack: r.u32(), bet: r.u32(), name: r.str(),
    })),
    room: r.u32(), name: r.str(), last: r.str(), serverPort: r.u16(),
  }),
  [T.TICKER]: (r) => ({ text: r.str(), serverPort: r.u16() }),
  [T.DANMAKU]: (r) => ({ from: r.str(), text: r.str() }),
  // 下面这些是我们自己发的，解回来只为了在“抓包”里看
  [T.LOGIN]: (r) => ({ name: r.str(), kind: r.u8(), secretKind: r.left ? r.u8() : 0, secret: '（不显示）' }),
  [T.CREATE_TABLE]: (r) => ({ name: r.str(), maxSeats: r.u8() }),
  [T.JOIN_TABLE]: (r) => ({ table: r.u8() }),
  [T.JOIN_ROOM]: (r) => ({ room: r.u32() }),
  [T.SHOW]: (r) => ({ show: r.u8() }),
  [T.GET_HISTORY]: (r) => ({ kind: r.u8() }),
  [T.ACTION]: (r) => ({ action: r.u8(), amount: r.u32() }),
  [T.GW_RESUME]: (r) => { r.str(); return { session: '（不显示）', steal: r.u8() }; },
  [T.GW_WATCH]: (r) => ({ table: r.u8() }),
  [T.GW_DANMAKU]: (r) => ({ text: r.str() }),
  [T.GW_ADD_BOT]: (r) => ({ style: r.u8() }),
  [T.GW_DEL_BOT]: (r) => ({ name: r.str() }),
  [T.GW_PING]: (r) => ({ t: r.u32() }),
};

export function decode(f) {
  const d = DEC[f.type];
  return d ? d(new Reader(f.body)) : {};
}

export const msg = {
  login: (name, password) => new Writer().str(name).u8(0).u8(1).str(password).bytes,
  create: (name, seats) => new Writer().str(name).u8(seats).bytes,
  u8: (v) => new Writer().u8(v).bytes,
  u32: (v) => new Writer().u32(v).bytes,
  str: (s) => new Writer().str(s).bytes,
  chat: (text) => new Writer().str('').str(text).bytes,
  action: (a, amount) => new Writer().u8(a).u32(amount).bytes,
  resume: (token, steal) => new Writer().str(token).u8(steal ? 1 : 0).bytes,
  ping: (t) => new Writer().u32(t).bytes,
};
