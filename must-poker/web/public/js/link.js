// link.js —— 到网关的 WebSocket：断了自动重连，连上之后接回原来的会话。

import { T, GONE, OtherVersion, pack, unpack, decode, msg, via } from './proto.js';

const KEY_TAB = 'mustpoker.session';    // 这个标签页的会话；刷新还在，关掉就没
const KEY_LAST = 'mustpoker.last';      // 这个浏览器最近用过的几个会话；误关标签页后重新打开，还能接回去
const KEY_FRESH = 'mustpoker.refreshed'; // 上次因为版本不对自动刷新的时刻
const DEAD_MS = 12000;                  // 网关每 2 秒必有一条，这么久没动静就当断了

const store = {
  get(s, k) { try { return s.getItem(k); } catch { return null; } },
  set(s, k, v) { try { v === null ? s.removeItem(k) : s.setItem(k, v); } catch { /* 无痕模式可能不让存 */ } },
};

class Link {
  #ws = null;
  #seq = 0;
  #tries = 0;
  #timer = 0;
  #lastRx = 0;
  #listeners = [];
  #logSubs = new Set();
  #left = null;
  tried = null;                         // 正在接（或刚接上）的会话号
  state = 'connecting';                 // connecting | open | waiting
  retryAt = 0;
  outdated = false;                     // 网站更新了，这个页面还是旧的
  log = [];                             // 最近的帧，给“抓包”用
  counts = { tx: 0, rx: 0, udp: 0, bytes: 0 };
  rtt = null;

  onFrame(f) { this.#listeners.push(f); }
  onLog(f) { this.#logSubs.add(f); return () => this.#logSubs.delete(f); }

  start() {
    this.#open();
    setInterval(() => this.#watchdog(), 1000);
    addEventListener('online', () => this.retryNow());
    document.addEventListener('visibilitychange', () => { if (!document.hidden) this.retryNow(); });
    // 离开这一页时自己把连接关掉：浏览器可能把整页冻起来留着给“后退”用，连接也跟着留着，
    // 网关还以为人在。从“后退”回来的话再连上，接回原来的会话。
    addEventListener('pagehide', () => this.#hangUp());
    addEventListener('pageshow', (e) => { if (e.persisted) this.retryNow(); });
  }

  #hangUp() {
    const ws = this.#ws;
    clearTimeout(this.#timer);
    this.#ws = null;
    this.state = 'waiting';
    this.retryAt = Date.now();
    if (!ws) return;
    ws.onclose = ws.onmessage = null;
    ws.close();
  }

  get token() { return store.get(sessionStorage, KEY_TAB); }
  get recent() { return (store.get(localStorage, KEY_LAST) ?? '').split(' ').filter((t) => /^[0-9a-f]{32}$/.test(t)); }
  #saveRecent(list) { store.set(localStorage, KEY_LAST, list.length ? list.slice(0, 4).join(' ') : null); }
  keep(token) {
    this.tried = token;
    store.set(sessionStorage, KEY_TAB, token);
    this.#saveRecent([token, ...this.recent.filter((t) => t !== token)]);
  }
  forget() {                              // 会话没了：两处都删掉
    const t = this.token ?? this.tried;
    store.set(sessionStorage, KEY_TAB, null);
    this.#saveRecent(this.recent.filter((x) => x !== t));
  }
  forgetTab() { store.set(sessionStorage, KEY_TAB, null); }

  // 没有自己的会话时，挨个问最近用过的还在不在、有没有别的页面占着
  tryNext() {
    const list = this.#left ?? [];
    this.tried = list.shift() ?? null;
    if (!this.tried) return false;
    return this.send(T.GW_RESUME, msg.resume(this.tried, false));
  }

  send(type, body) {
    if (!this.#ws || this.#ws.readyState !== WebSocket.OPEN) return false;
    const bytes = pack(type, ++this.#seq, body);
    this.#ws.send(bytes);
    this.counts.tx++;
    this.#note('out', unpack(bytes));
    return true;
  }

  retryNow() {
    if (this.state === 'waiting') { clearTimeout(this.#timer); this.#open(); }
  }

  #open() {
    this.state = 'connecting';
    this.#emit({ type: 'link' });
    const ws = new WebSocket(`${location.protocol === 'https:' ? 'wss' : 'ws'}://${location.host}/ws`);
    ws.binaryType = 'arraybuffer';
    this.#ws = ws;
    this.#lastRx = Date.now();
    ws.onopen = () => { this.#lastRx = Date.now(); };
    ws.onmessage = (e) => { if (ws === this.#ws) this.#onMessage(e.data); };
    ws.onclose = () => { if (ws === this.#ws) this.#onClose(); };
  }

  #onClose() {
    this.#ws = null;
    this.state = 'waiting';
    const wait = Math.min(8000, 400 * 2 ** this.#tries++) * (0.8 + Math.random() * 0.4);
    this.retryAt = Date.now() + wait;
    this.#timer = setTimeout(() => this.#open(), wait);
    this.#emit({ type: 'link' });
  }

  #onMessage(data) {
    this.#lastRx = Date.now();
    let f, m;
    try {
      f = unpack(new Uint8Array(data));
      m = decode(f);
    } catch (err) {
      if (err instanceof OtherVersion) this.#stale();
      else console.error('收到解不开的消息', err);
      return;
    }
    this.counts.rx++;
    this.counts.bytes += f.raw.length;
    if (via(f.type) === 'udp') this.counts.udp++;
    this.#note('in', f);

    if (f.type === T.HELLO) {            // 连上了：有会话就先接回来
      this.state = 'open';
      this.#tries = 0;
      this.#emit({ type: 'link' });
      this.#left = this.token ? null : this.recent;
      if (this.token) { this.tried = this.token; this.send(T.GW_RESUME, msg.resume(this.token, true)); }
      else if (!this.tryNext()) this.#emit({ type: 'anonymous' });
    } else if (f.type === T.GW_SESSION) {
      this.keep(m.token);
    } else if (f.type === T.GW_PONG) {
      this.rtt = (performance.now() - m.t) & 0xffff;
    }
    this.#emit({ type: 'frame', frame: f, m });
  }

  // 网站更新了，这个标签页里还是旧网页：自动刷新一次。一分钟内不再刷，免得两边都旧的时候刷个没完
  #stale() {
    this.outdated = true;
    if (Date.now() - (+store.get(sessionStorage, KEY_FRESH) || 0) > 60000) {
      store.set(sessionStorage, KEY_FRESH, String(Date.now()));
      location.reload();
    } else this.#emit({ type: 'link' });
  }

  resumeHere() {                          // “在这里继续”
    return !!this.tried && this.send(T.GW_RESUME, msg.resume(this.tried, true));
  }

  #watchdog() {
    const now = Date.now();
    if (this.state === 'waiting') { this.#emit({ type: 'link' }); return; }
    if (this.#ws && now - this.#lastRx > DEAD_MS) {
      const ws = this.#ws;
      this.#ws = null;
      ws.onclose = null;
      ws.close();
      this.#onClose();
      return;
    }
    if (this.state === 'open' && now % 2000 < 1000 && !document.hidden)
      this.send(T.GW_PING, msg.ping(performance.now() >>> 0));
  }

  #note(dir, f) {
    this.log.push({ dir, at: Date.now(), f });
    if (this.log.length > 400) this.log.splice(0, 100);
    for (const s of this.#logSubs) s();
  }

  #emit(ev) { for (const f of this.#listeners) f(ev); }
}

export const link = new Link();
export { GONE };
