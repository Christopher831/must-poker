// packets.js —— 抓包面板：这个页面收发的每一帧，按 12 字节帧头拆开给你看。
// 一帧就是一件包裹：上面是它的标签（魔数、版本、类型、长度、序号），下面是流水。

import { h, fill, add, num, setText } from './dom.js';
import { icon } from './art.js';
import { link, st, on } from './store.js';
import { T, HDR, typeName, via, decode } from './proto.js';
import { pref } from './ui.js';

const WHAT = {
  [T.HELLO]: '问候', [T.LOGIN]: '登录', [T.LOGIN_OK]: '登录成功', [T.LOGIN_ERR]: '登录失败', [T.ERROR]: '拒绝',
  [T.LIST_TABLES]: '问桌子列表', [T.TABLE_LIST]: '桌子列表', [T.CREATE_TABLE]: '开桌', [T.JOIN_TABLE]: '加入', [T.JOIN_ROOM]: '凭房间号加入', [T.LEAVE_TABLE]: '离桌',
  [T.START]: '开始', [T.TABLE_STATE]: '桌况', [T.TABLE_CLOSED]: '比赛结束', [T.GET_HISTORY]: '问战绩', [T.HISTORY_DATA]: '战绩', [T.CHAT]: '聊天',
  [T.HAND_START]: '新的一手', [T.HOLE_CARDS]: '底牌', [T.YOUR_TURN]: '轮到谁', [T.ACTION]: '我的动作', [T.PLAYER_ACTION]: '有人行动',
  [T.COMMUNITY_CARDS]: '公共牌', [T.SHOWDOWN]: '摊牌', [T.POT_AWARD]: '分池', [T.HAND_END]: '一手打完', [T.SHOW]: '亮不亮', [T.SHOW_CARDS]: '有人亮牌',
  [T.GW_RESUME]: '接回会话', [T.GW_LOGOUT]: '退出登录', [T.GW_EXIT]: '离开比赛', [T.GW_WATCH]: '看直播', [T.GW_DANMAKU]: '发弹幕', [T.GW_ADD_BOT]: '加机器人',
  [T.GW_DEL_BOT]: '移走机器人', [T.GW_PING]: '测延迟', [T.GW_SESSION]: '会话号', [T.GW_RESUMED]: '开始重放', [T.GW_REPLAYED]: '重放完毕', [T.GW_GONE]: '会话没了',
  [T.GW_PULSE]: '大厅近况', [T.GW_PONG]: '延迟回应', [T.GW_ERROR]: '没办成',
  [T.SNAPSHOT]: '直播快照', [T.TICKER]: '跑马灯', [T.DANMAKU]: '弹幕',
};
const VIA = { tcp: 'TCP', udp: 'UDP', gw: '网关' };
const NOTE = {
  tcp: '网关和大厅、牌桌之间走 TCP：不丢、不乱序，管钱和牌的消息都在这条路上。',
  udp: '牌桌用 UDP 多播发出，网关在同一台机器上收到后转给你：丢了不重传，下一份会补上。',
  gw: '只在你的浏览器和网关之间，游戏服务器不知道有这些消息。',
};

export function facts() {
  const el = h('section', { class: 'facts', 'aria-label': '网络成分表' });
  const rows = {};
  const row = (key, name, small, cls) => h('div', { class: cls }, h('dt', {}, name, small && h('small', {}, small)), rows[key] = h('dd', {}, '—'));
  const both = (a, b) => [a, icon('swap'), h('span', { class: 'sr' }, '到'), b];
  add(el, [h('h2', {}, '网络成分表'), h('dl', {},
    row('a', both('浏览器', '网关'), 'WebSocket，底下是 TCP'),
    row('b', both('网关', '牌桌'), 'UDP 心跳，每秒一个'),
    row('c', '心跳丢包'),
    row('d', '收到 / 发出的帧', null, 'thick'),
    row('e', '其中 UDP 多播来的'))]);
  el.draw = () => {
    const p = st.net;
    setText(rows.a, link.state === 'open' && link.rtt !== null ? `${link.rtt} ms` : '断开');
    setText(rows.b, !st.me || !p ? '登录后才有' : p.unreachable ? '不可达' : p.samples ? `${(p.rttUs / 1000).toFixed(2)} ms` : '—');
    setText(rows.c, !st.me || !p || p.loss === 255 ? '—' : `${p.loss}%`);
    setText(rows.d, `${num(link.counts.rx)} / ${num(link.counts.tx)}`);
    setText(rows.e, num(link.counts.udp));
    rows.b.classList.toggle('bad', !!p?.unreachable);
    rows.c.classList.toggle('bad', !!p && p.loss !== 255 && p.loss > 5);
  };
  el.draw();
  return el;
}

const hex2 = (b) => b.toString(16).padStart(2, '0').toUpperCase();
const clock = (at) => {
  const d = new Date(at), p = (x, n = 2) => String(x).padStart(n, '0');
  return `${p(d.getHours())}:${p(d.getMinutes())}:${p(d.getSeconds())}.${Math.floor(d.getMilliseconds() / 100)}`;
};
const secret = (t) => t === T.LOGIN || t === T.GW_RESUME || t === T.GW_SESSION;

// 心跳和大厅列表每 2 秒一轮，混在“全部”里会把别的刷走；点 TCP、网关还是看得到
const noisy = new Set([T.GW_PING, T.GW_PONG, T.GW_PULSE, T.LIST_TABLES, T.TABLE_LIST]);

let panel = null, off = null;
const mem = { tab: 'frames', filter: pref.get('pkfilter', 'all'), paused: false, pick: null };   // 换页后照旧

export function togglePackets() { panel ? close() : open(true); }

// 换页前调用：面板先撤下，返回的函数在换页后把它按原样装回去
export function suspendPackets() {
  if (!panel) return () => {};
  close(true);
  return () => open(false);
}

function open(focus) {
  const list = h('div', { class: 'pk-list' }), label = h('div', { class: 'parcel', tabIndex: 0, 'aria-label': '这一帧的标签' });
  const body = h('div', { class: 'pk-frames' }), f = facts();
  let shown = null, lastTop = null;

  const radio = (name, opts, cur, pick, text, cls = '') => h('div', { class: `seg ${cls}`, role: 'radiogroup', 'aria-label': text },
    opts.map(([v, t]) => h('label', {}, h('input', { type: 'radio', name, value: v, checked: cur === v, onchange: () => pick(v) }), h('span', {}, t))));
  const pauseBtn = h('button', { class: 'btn small', onclick: () => { mem.paused = !mem.paused; drawPause(); draw(true); } });
  const drawPause = () => fill(pauseBtn, icon(mem.paused ? 'play' : 'pause'), mem.paused ? '继续' : '暂停');

  const items = () => link.log.filter((x) => (mem.filter === 'all' ? !noisy.has(x.f.type) : via(x.f.type) === mem.filter)).slice(-90).reverse();

  function draw(force) {
    if (mem.tab === 'facts') { f.draw(); return; }
    if (mem.paused && !force) return;
    const all = items();
    if (mem.pick && !link.log.includes(mem.pick)) mem.pick = null;
    const cur = mem.pick ?? all[0] ?? null;               // 没点哪一帧，标签就跟着最新的走
    if (force || all[0] !== lastTop) {
      lastTop = all[0];
      const keep = list.scrollTop;
      fill(list, all.length ? all.map(row) : h('p', { class: 'pk-empty' }, '还没有这一类的帧。', mem.filter === 'udp' ? '看一桌直播，或者坐上桌，就会有多播。' : ''));
      list.scrollTop = keep;
    }
    if (force || cur !== shown) { shown = cur; drawLabel(cur); }
  }

  function row(x) {
    const fr = x.f, v = via(fr.type), on_ = mem.pick === x;
    return h('button', { 'aria-pressed': String(on_), onclick: () => { mem.pick = on_ ? null : x; draw(true); } },
      h('time', {}, clock(x.at)), h('span', { class: `t ${v}` }, VIA[v]),
      h('span', { class: `nm ${x.dir}` }, h('i', {}, x.dir === 'out' ? '发' : '收'), WHAT[fr.type] ?? typeName(fr.type)),
      h('span', { class: 'sz' }, `${fr.raw.length} 字节`), icon('down'));
  }

  function drawLabel(x) {
    if (!x) { fill(label); label.hidden = true; return; }
    label.hidden = false;
    const fr = x.f, v = via(fr.type), b = (i, n) => [...fr.raw.subarray(i, i + n)].map(hex2).join(' ');
    let m = {};
    try { m = decode(fr); } catch { /* 解不开就只看十六进制 */ }
    const rows = Object.entries(m).map(([k, val]) => [k, secret(fr.type) && k === 'token' ? '（不显示）' : val === null || typeof val !== 'object' ? String(val) : JSON.stringify(val).replace(/"/g, '').slice(0, 260)]);
    const cell = (cls, name, val, i, n) => h('div', { class: cls }, h('small', {}, name), h('b', {}, val), h('code', {}, b(i, n)));
    fill(label,
      h('h3', {}, `${x.dir === 'out' ? '发出' : '收到'}：${WHAT[fr.type] ?? '未知'}`, h('code', {}, typeName(fr.type)), h('span', { class: `t ${v}` }, VIA[v])),
      h('div', { class: 'hdrcells' }, cell('m', '魔数', 'MUST', 0, 4), cell('h', '版本', fr.ver, 4, 1), cell('h', '类型', `0x${hex2(fr.type)}`, 5, 1), cell('h', '长度', fr.length, 6, 2), cell('h', '序号', fr.seq, 8, 4)),
      h('p', { class: 'note' }, `净含量：帧头 ${HDR} + 内容 ${fr.length} = ${fr.raw.length} 字节。${NOTE[v]}`),
      rows.length > 0 && h('dl', {}, rows.flatMap(([k, val]) => [h('dt', {}, k), h('dd', {}, val)])),
      secret(fr.type) ? h('p', { class: 'note' }, '这一帧里有密码或会话号，不显示原始字节。') : h('details', {}, h('summary', {}, '原始字节'), hex(fr.raw)));
  }

  function drawTab() {
    const frames = mem.tab === 'frames';
    pauseBtn.hidden = !frames;
    fill(body, frames
      ? [h('div', { class: 'pk-bar' }, tabs, radio('pkf', [['all', '全部'], ['tcp', 'TCP'], ['udp', 'UDP'], ['gw', '网关']], mem.filter, (v) => { mem.filter = v; mem.pick = null; pref.set('pkfilter', v); draw(true); }, '看哪些帧')), label, list]
      : [h('div', { class: 'pk-bar' }, tabs), h('div', { class: 'pk-facts' }, f)]);
    draw(true);
  }
  const tabs = radio('pkt', [['frames', '逐帧'], ['facts', '成分表']], mem.tab, (v) => { mem.tab = v; drawTab(); }, '看什么', 'pk-tabs');

  const shut = h('button', { class: 'btn small iconbtn', 'aria-label': '关闭抓包面板', onclick: () => close() }, icon('close'));
  panel = h('aside', { class: 'pk', 'aria-label': '抓包' }, h('div', { class: 'pk-head' }, h('h2', {}, '抓包'), pauseBtn, shut), body);
  drawPause();
  drawTab();
  const host = document.querySelector('.play');          // 牌桌页停靠在右栏里，别的页浮在右边
  (host ?? document.body).append(panel);
  host?.classList.add('with-pk');

  let queued = false;
  const a = link.onLog(() => { if (!queued) { queued = true; setTimeout(() => { queued = false; if (panel) draw(); }, 150); } });
  const c = on('net', () => f.draw());
  const esc = (e) => { if (e.key === 'Escape' && !document.querySelector('dialog[open]')) close(); };
  addEventListener('keydown', esc);
  off = () => { a(); c(); removeEventListener('keydown', esc); host?.classList.remove('with-pk'); };
  if (focus) shut.focus({ preventScroll: true });
}

function close(keep) {
  off?.();
  panel?.remove();
  panel = off = null;
  if (!keep) { mem.pick = null; mem.paused = false; }
}

function hex(raw) {
  const out = [];
  for (let i = 0; i < raw.length && i < 320; i += 8) {
    const part = raw.subarray(i, i + 8);
    out.push(i.toString(16).padStart(4, '0') + '  ');
    part.forEach((x, k) => {
      const cls = i + k < 4 ? 'm' : i + k < HDR ? 'h' : '';
      out.push(cls ? h('span', { class: cls }, hex2(x)) : hex2(x), ' ');
    });
    out.push(' '.repeat(3 * (8 - part.length) + 1), [...part].map((x) => (x >= 32 && x < 127 ? String.fromCharCode(x) : '.')).join('') + '\n');
  }
  if (raw.length > 320) out.push('……\n');
  return h('div', { class: 'hex', tabIndex: 0, 'aria-label': '原始字节' }, out);
}
