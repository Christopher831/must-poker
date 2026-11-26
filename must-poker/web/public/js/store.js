// store.js —— 全站状态。只有这里改状态，界面只管照着画。

import { link, GONE } from './link.js';
import { T, SEAT, WAITING, PLAYING, ERR, msg } from './proto.js';
import { Game } from './game.js';
import { tidy } from './text.js';

export const st = {
  ready: false,            // 知道自己有没有登录了（接回会话有了结果）
  me: null,                // { id, name, chips }
  name: '',
  busy: '',                // 'login' | 'exit' | ''：正在等服务器
  loginError: null,
  notice: null,            // 登录页上的提示：{ text, resume }
  tables: null,            // 大厅桌子列表
  game: null,              // 我所在的桌（等待或比赛）
  result: null,            // 刚结束的比赛
  watch: 0,                // 在看哪一桌
  watchGame: null,
  watchAt: 0,
  pulse: { up: 1, online: 0, tables: 0, live: [] },
  pulseAt: 0,
  chat: [],
  ticker: [],
  stats: null, rank: null, hands: null,
  net: null,               // 最近一次 GW_PONG
  quick: null,             // 正在自动凑一桌机器人
  joining: null,           // 正凭房间号加入：{ room, typed 是手填的, started 那桌已经开打 }
  replaying: false,
  resuming: false,         // 点了“在这里继续”，还没结果
};

const subs = new Set(), events = new EventTarget();
let queued = false;

export function subscribe(f) { subs.add(f); return () => subs.delete(f); }
export function changed() {
  if (queued) return;
  queued = true;
  queueMicrotask(() => { queued = false; for (const f of [...subs]) f(); });
}
export function on(name, f) {
  const g = (e) => f(e.detail);
  events.addEventListener(name, g);
  return () => events.removeEventListener(name, g);
}
export function emit(name, detail) { events.dispatchEvent(new CustomEvent(name, { detail })); }
export const toast = (text, kind = 'info') => emit('toast', { text, kind });

// ---- 牌局消息排队播放 ----
// 服务器会把“全下之后的三轮公共牌 + 摊牌 + 分池”一口气发完，原样显示就一闪而过。
// 这里按类型给每条消息一点停留时间；积压多了或页面在后台，就直接追上。

const DWELL = {
  [T.HAND_START]: 350, [T.HOLE_CARDS]: 550, [T.PLAYER_ACTION]: 420, [T.COMMUNITY_CARDS]: 800,
  [T.SHOWDOWN]: 1500, [T.POT_AWARD]: 900, [T.SHOW_CARDS]: 700,
};
const queue = [];
let timer = 0, busyUntil = 0;

function dwellOf(q) {
  const base = DWELL[q.type] ?? 0;
  if (q.type === T.COMMUNITY_CARDS && queue.length && queue[0].type !== T.YOUR_TURN) return 1300;   // 全下后逐张翻
  if (q.type === T.POT_AWARD && q.m.kind === 1) return 250;        // 退还没人跟的注，不用停，时间留给选亮不亮
  return base;
}

function pump() {
  clearTimeout(timer);
  timer = 0;
  while (queue.length) {
    const now = performance.now();
    const backlog = queue.reduce((t, q) => t + (DWELL[q.type] ?? 0), 0);
    const hurry = st.replaying || document.hidden || backlog > 9000;
    if (!hurry && now < busyUntil) {
      timer = setTimeout(pump, busyUntil - now);
      return;
    }
    const q = queue.shift();
    applyNow(q);
    busyUntil = hurry ? 0 : performance.now() + dwellOf(q);
  }
}

function applyNow(q) {
  if (q.type === T.TABLE_CLOSED) return closed(q.m);
  if (!st.game) return;
  const before = st.game.myTurn;
  // 选亮牌的截止时刻要扣掉一个来回：到点才点的话，送到服务器就晚了
  st.game.apply(q.type, q.m, q.type === T.HAND_END ? q.at - (link.rtt ?? 0) : q.at, st.me?.id);
  if (!st.replaying) emit('game', { type: q.type, m: q.m });
  if (!before && st.game.myTurn && !st.replaying) emit('myturn');
  changed();
}

function enqueue(type, m) {
  queue.push({ type, m, at: Date.now() });
  pump();
}

function closed(m) {
  st.result = { ...m, name: st.game?.name ?? '', me: st.name, at: Date.now() };
  st.game = null;
  st.quick = null;
  act.history(0);            // 大厅一接手就会回，顶栏的筹码跟着变
  changed();
}

function dropTable() {
  queue.length = 0;
  clearTimeout(timer);
  timer = 0;
  busyUntil = 0;
  st.game = null;
  st.quick = null;
  st.joining = null;
}

document.addEventListener('visibilitychange', () => pump());

// ---- 收到消息 ----

const history = { 0: '', 1: '', 2: '' };
let turnAge = 0;

function onFrame(type, m) {
  switch (type) {
    case T.GW_SESSION:
      st.name = m.name;
      break;
    case T.GW_RESUMED:
      st.replaying = true;
      st.busy = m.pending ? 'exit' : '';
      dropTable();
      st.result = null;
      st.chat = [];
      turnAge = m.turnAge;
      break;
    case T.GW_REPLAYED:
      st.replaying = false;
      if (st.game?.turn) st.game.deadline = Date.now() + st.game.turnMs - turnAge;
      if (st.game?.ended) st.game.ended.until = Date.now() + st.game.ended.pause - turnAge - (link.rtt ?? 0);
      st.ready = true;
      if (st.watch) link.send(T.GW_WATCH, msg.u8(st.watch));       // 断线重连后接着看；要等接回会话，没登录看不了
      if (!st.game && !st.result && !st.busy) refreshLobby();      // 在名次页就先别问大厅：一问网关就不再留名次了
      break;
    case T.LOGIN_OK:
      dropTable();
      st.me = { id: m.id, name: st.name, chips: m.chips };
      st.busy = '';
      st.loginError = null;
      st.notice = null;
      st.ready = true;
      if (!st.replaying) { st.result = null; refreshLobby(); }
      break;
    case T.LOGIN_ERR:
      st.busy = '';
      st.loginError = m;
      break;
    case T.GW_GONE: onGone(m); break;
    case T.GW_ERROR: toast(m.text, 'warn'); break;
    case T.GW_PULSE: st.pulse = m; st.pulseAt = Date.now(); break;
    case T.GW_PONG: st.net = m; emit('net'); return;
    case T.ERROR:
      if (st.joining && m.code === ERR.STARTED) {            // 已经开打：查到是哪一桌，带他去看直播
        st.joining.started = true;
        act.refreshTables();
        toast(m.text, 'warn');
      } else {
        const typed = st.joining?.typed;
        st.joining = null;
        if (typed) emit('noroom', m.text);                   // 写在输入框下面，不用提示条
        else if (m.code !== ERR.SHUTDOWN) toast(m.text, 'warn');
      }
      emit('refused', m);
      st.quick = null;
      break;
    case T.TABLE_LIST: {
      st.tables = m.tables;
      if (!st.joining?.started) break;
      const t = m.tables.find((x) => x.room === st.joining.room);
      st.joining = null;
      if (t?.state === PLAYING) emit('watchroom', t.id);
      break;
    }
    case T.TABLE_STATE: onTableState(m); break;
    case T.TABLE_CLOSED: enqueue(type, m); break;
    case T.CHAT:
      st.chat.push({ ...m, at: Date.now() });
      if (st.chat.length > 80) st.chat.splice(0, 20);
      if (m.from === '大厅' && !st.replaying) refreshLobby();      // 补了筹码，数字要跟着变
      emit('chat', m);
      break;
    case T.HISTORY_DATA:
      history[m.kind] += m.text;
      if (m.last) { onHistory(m.kind, history[m.kind]); history[m.kind] = ''; }
      break;
    case T.TICKER:
      st.ticker.push({ text: tidy(m.text), at: Date.now() });
      if (st.ticker.length > 20) st.ticker.shift();
      emit('ticker', m);
      break;
    case T.SNAPSHOT:
      if (m.id !== st.watch) return;
      st.watchGame ??= new Game();
      st.watchGame.snapshot(m, Date.now());
      st.watchAt = Date.now();
      emit('snapshot');
      break;
    case T.DANMAKU: emit('danmaku', m); return;
    default:
      if (type >= T.HAND_START && type <= T.SHOW_CARDS) enqueue(type, m);
  }
  changed();
}

function onTableState(m) {
  st.joining = null;
  if (!st.game || m.state === WAITING) {
    const wasRoom = st.game?.state === WAITING;
    if (!st.game) { st.game = new Game(); st.result = null; }
    queue.length = 0;
    st.game.apply(T.TABLE_STATE, m, Date.now(), st.me?.id);
    if (m.state === WAITING) advanceQuick(wasRoom);
    return;
  }
  const opening = st.game.state === WAITING && m.state === PLAYING;
  if (opening && !st.replaying) emit('opening', st.game);
  if (opening) { st.game.apply(T.TABLE_STATE, m, Date.now(), st.me?.id); return; }
  enqueue(T.TABLE_STATE, m);
}

function onGone(m) {
  const had = link.token;
  dropTable();
  st.me = null;
  st.busy = '';
  st.ready = true;
  st.result = null;
  setTimeout(() => { st.resuming = false; });
  st.stats = st.hands = null;
  switch (m.why) {
    case GONE.UNKNOWN:
      link.forget();
      if (had || st.resuming) st.notice = { text: '登录已过期，请重新登录。' };
      else if (link.tryNext()) st.ready = false;
      break;
    case GONE.BUSY:                                       // 别的标签页正用着：看看还有没有别的
      if (link.tryNext()) st.ready = false;
      break;
    case GONE.TAKEN: link.forgetTab(); st.notice = { text: '你在另一个页面打开了这个账号，这里已断开。', resume: true }; break;
    case GONE.UPSTREAM: link.forget(); st.notice = { text: `${m.text}。报名费会退还，请重新登录。` }; break;
    case GONE.RESTART: link.forget(); st.notice = { text: '服务器正在更新，稍等几秒再登录。' }; break;
    case GONE.LOGOUT: link.forget(); st.notice = null; break;
  }
}

function onHistory(kind, text) {
  if (kind === 1) {
    st.rank = text.split('\n').map((l) => l.match(/^\s*(\d+)\. (\S+)\s+(\d+) MOP\s+参赛 (\d+)\s+夺冠 (\d+)/)).filter(Boolean)
      .map((x) => ({ no: +x[1], name: x[2], chips: +x[3], games: +x[4], wins: +x[5] }));
  } else if (kind === 2) {
    st.hands = /^还没有牌谱/.test(text) ? '' : text;
  } else {
    const x = text.match(/筹码 (\d+) MOP，参赛 (\d+) 场，夺冠 (\d+) 次/);
    if (x) {
      st.stats = { chips: +x[1], games: +x[2], wins: +x[3] };
      if (st.me) st.me.chips = +x[1];
    }
  }
  changed();
}

// ---- 操作 ----

export const act = {
  login(name, password) {
    st.busy = 'login';
    st.loginError = null;
    st.name = name;
    if (!link.send(T.LOGIN, msg.login(name, password))) { st.busy = ''; toast('还没连上服务器，稍等一下', 'warn'); }
    changed();
  },
  logout() { link.send(T.GW_LOGOUT); },
  refreshTables() { link.send(T.LIST_TABLES); },
  create(name, seats) { st.result = null; link.send(T.CREATE_TABLE, msg.create(name, seats)); },
  join(id) { st.result = null; link.send(T.JOIN_TABLE, msg.u8(id)); },
  joinRoom(room, typed = false) {
    st.result = null;
    if (link.send(T.JOIN_ROOM, msg.u32(room))) st.joining = { room, typed, started: false };
    else toast('还没连上服务器，稍等一下', 'warn');
  },
  leaveRoom() {
    link.send(T.LEAVE_TABLE);
    dropTable();
    refreshLobby();
    changed();
  },
  start() { link.send(T.START); },
  addBot(style) { link.send(T.GW_ADD_BOT, msg.u8(style)); },
  delBot(name) { link.send(T.GW_DEL_BOT, msg.str(name)); },
  quickPlay(seats = 4) {
    st.quick = { seats, asked: 0, at: Date.now() };
    act.create('', seats);
  },
  action(a, amount = 0) { return link.send(T.ACTION, msg.action(a, amount)); },
  show(yes) { return link.send(T.SHOW, msg.u8(yes ? 1 : 0)); },
  exitMatch() {
    st.busy = 'exit';
    link.send(T.GW_EXIT);
    changed();
  },
  chat(text) { link.send(T.CHAT, msg.chat(text)); },
  watch(id) {
    if (st.watch !== id) { st.watch = id; st.watchGame = null; st.watchAt = 0; }
    link.send(T.GW_WATCH, msg.u8(id));
    changed();
  },
  danmaku(text) { link.send(T.GW_DANMAKU, msg.str(text)); },
  history(kind) { history[kind] = ''; link.send(T.GET_HISTORY, msg.u8(kind)); },
  dismissResult() { st.result = null; refreshLobby(); changed(); },
  resumeHere() { st.notice = null; st.resuming = true; link.resumeHere(); changed(); },
};

function refreshLobby() {
  link.send(T.LIST_TABLES);
  act.history(0);
}

// 一键和机器人打：建桌 → 把空位叫满 → 到齐就开
function advanceQuick() {
  const q = st.quick, g = st.game;
  if (!q || st.replaying || g.owner !== g.me) return;
  const bots = g.seats.filter((s) => s.flags & SEAT.BOT).length;
  if (q.asked === 0) for (let i = 1; i < q.seats; i++) { act.addBot(i & 1); q.asked++; }
  if (bots >= q.seats - 1) { st.quick = null; act.start(); }
}
setInterval(() => {                        // 有机器人没叫来：等几秒就用现有的人开
  const q = st.quick;
  if (!q || Date.now() - q.at < 6000) return;
  st.quick = null;
  if (st.game?.state === WAITING && st.game.seats.length >= 2) act.start();
  else toast('机器人都在忙，等一会儿再试', 'warn');
  changed();
}, 1000);

link.onFrame((ev) => {
  if (ev.type === 'frame') onFrame(ev.frame.type, ev.m);
  else if (ev.type === 'anonymous') { st.ready = true; changed(); }
  else changed();
});
export { link };
