import { h, fill, fillIf, setText } from '../dom.js';
import { icon, bigLid } from '../art.js';
import { st, act, emit, toast } from '../store.js';
import { SEAT } from '../proto.js';
import { chatBox } from './chat.js';
import { roomText } from '../text.js';

export default function room(root) {
  const g0 = st.game;
  const title = h('h1', {}, g0?.name ?? ''), sub = h('p', { class: 'muted' });
  const cells = h('ul', { class: 'seats6' });
  const start = h('button', { class: 'btn main', onclick: () => act.start() }, '开始比赛');
  const hint = h('span', { class: 'muted grow' });
  const chat = chatBox('等人的时候聊两句');
  const code = h('b', { class: 'roomno' });
  let pending = 0, pendingAt = 0;

  fill(root, h('div', { class: 'room' },
    h('section', { class: 'tin' },
      h('div', { class: 'room-top' }, bigLid(g0?.name ?? ''), h('div', {}, title, sub),
        h('div', { class: 'roomcode' }, h('span', { class: 'label' }, '房间号'), code,
          h('button', { class: 'btn small', 'aria-label': '复制房间号', onclick: copyCode }, icon('copy'), '复制'))),
      cells,
      h('div', { class: 'room-foot' }, start, hint,
        h('button', { class: 'btn', onclick: invite }, icon('link'), '复制邀请'),
        h('button', { class: 'btn plain', onclick: () => emit('askleave', { where: 'room' }) }, icon('out'), '离开'))),
    h('div', { class: 'side' },
      h('section', { class: 'tin' }, h('div', { class: 'in' }, h('h2', {}, '聊天'), chat.el)),
      h('section', { class: 'tin' }, h('div', { class: 'in prose' }, h('h2', {}, '这场怎么算'),
        h('p', {}, '每人 1,500 筹码开局，打到只剩一个人。每 8 手涨一次盲注，所以不会打很久。'),
        h('p', { class: 'muted' }, '轮到你时有倒计时。超时会自动过牌，不能过就弃牌。'))))));

  async function copyCode() {
    if (await copy(String(st.game.room))) toast('房间号已复制');
    else prompt('复制这个房间号发给同学', String(st.game.room));
  }

  async function invite() {
    const { name, room } = st.game;
    const text = `来 MUST Poker 打德州扑克，${name}，房间号 ${roomText(room)}，点开就能进：${location.origin}${location.pathname}#/join/${room}`;
    if (await copy(text)) toast('邀请已复制，发给同学');
    else prompt('复制这段话发给同学', text);
  }

  async function copy(text) {
    try { await navigator.clipboard.writeText(text); return true; } catch { /* 没有 HTTPS 时浏览器不给这个接口，用老办法 */ }
    const t = h('textarea', { class: 'sr', value: text });
    document.body.append(t);
    t.select();
    const done = document.execCommand('copy');
    t.remove();
    return done;
  }

  function addBot(style) {
    pending++;
    pendingAt = Date.now();
    act.addBot(style);
    update();
  }

  function update() {
    const g = st.game;
    if (!g) return;
    const owner = g.owner === g.me, n = g.seats.length;
    if (Date.now() - pendingAt > 2500) pending = 0;
    setText(title, g.name);
    setText(sub, `${n} / ${g.max} 人`);
    setText(code, roomText(g.room));
    const key = JSON.stringify([g.seats.map((s) => [s.name, s.flags]), g.max, owner, pending > 0, !!st.quick]);
    if (fillIf(cells, key, () => Array.from({ length: g.max }, (_, i) => {
      const s = g.seats[i];
      if (!s) return h('li', { class: 'seatcell empty' }, h('span', {}, st.quick ? '机器人在路上……' : owner && i === n ? '加机器人' : '空位'),
        owner && i === n && !st.quick && h('div', { class: 'botpick' },
          h('button', { class: 'btn small', title: '有好牌才跟', onclick: () => addBot(0) }, icon('bot'), '稳健的'),
          h('button', { class: 'btn small', title: '随手加注', onclick: () => addBot(1) }, icon('bot'), '激进的')));
      const bot = !!(s.flags & SEAT.BOT), me = i === g.me;
      return h('li', { class: `seatcell ${me ? 'me' : ''}` }, bot && icon('bot'), h('b', {}, h('bdi', {}, s.name)),
        (i === g.owner || me) && h('span', { class: 'tag' }, i === g.owner ? (me ? '房主，你' : '房主') : '你'),
        bot && owner && h('button', { class: 'btn small iconbtn plain tag-x', 'aria-label': `移走机器人 ${s.name}`, onclick: () => act.delBot(s.name) }, icon('close')));
    }))) pending = 0;
    start.hidden = !owner;
    start.disabled = n < 2 || !!st.quick;
    setText(hint, st.quick ? '机器人到齐就开打' : owner ? (n < 2 ? '把房间号告诉同学，或者加机器人' : '人齐了随时可以开始') : `等房主 ${g.seats[g.owner]?.name ?? ''} 开始`);
    chat.update();
  }
  update();
  return { update, unmount() { chat.unmount(); } };
}
