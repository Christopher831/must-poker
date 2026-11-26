import { h, fill, fillIf, num } from '../dom.js';
import { icon, lid } from '../art.js';
import { st, act, link, on, toast } from '../store.js';
import { WAITING } from '../proto.js';
import { facts, togglePackets } from '../packets.js';
import { chatBox } from './chat.js';
import { pref } from '../ui.js';
import { roomText, findRoom } from '../text.js';

export const seg = (name, options, value, onpick, label) => h('div', { class: 'seg', role: 'radiogroup', 'aria-label': label },
  options.map(([v, t]) => h('label', {}, h('input', { type: 'radio', name, value: v, checked: v === value, onchange: () => onpick(v) }), h('span', {}, t))));

export const dots = (n, max) => h('div', { class: 'dots', role: 'img', 'aria-label': `${n} 人，共 ${max} 个座位` },
  Array.from({ length: max }, (_, i) => h('i', { class: i < n ? 'on' : '' })), h('span', { class: 'n', 'aria-hidden': 'true' }, `${n}/${max}`));

// 凭房间号加入。可以整段粘贴邀请，会自己找出号码
function joinByRoom() {
  const input = h('input', { class: 'input', id: 'roomno', inputMode: 'numeric', maxLength: 7, placeholder: '6 位数字', autocomplete: 'off', enterKeyHint: 'go',
    'aria-describedby': 'room-err', oninput: () => ok(),
    onpaste: (e) => {
      const n = findRoom(e.clipboardData?.getData('text') ?? '');
      if (n) { e.preventDefault(); input.value = roomText(n); ok(); }
    } });
  const btn = h('button', { class: 'btn', type: 'submit', 'aria-label': '凭房间号加入' }, '加入');      // 列表里也有“加入”，读屏要分得清
  const err = h('p', { class: 'err', id: 'room-err', role: 'alert' });
  const ok = () => { input.removeAttribute('aria-invalid'); err.textContent = ''; };
  const wrong = (text) => { input.setAttribute('aria-invalid', 'true'); err.textContent = text; input.focus(); input.select(); };
  const el = h('form', { class: 'roomjoin', noValidate: true, onsubmit: (e) => {
    e.preventDefault();
    const n = findRoom(input.value);
    if (!n) return wrong('房间号是 6 位数字，房主的等待室里有');
    ok();
    act.joinRoom(n, true);
    update();
  } }, h('label', { for: 'roomno' }, '房间号'), input, btn, err);
  function update() {
    btn.disabled = !!st.joining;
    btn.textContent = st.joining ? '正在加入' : '加入';
  }
  const off = on('noroom', (text) => { update(); wrong(text); });
  return { el, update, unmount: off };
}

export default function lobby(root) {
  let seats = pref.get('seats', 6);
  const online = h('span', { class: 'muted' });
  const list = h('div', { class: 'tin' });
  const nameIn = h('input', { class: 'input', maxLength: 8, placeholder: '不填就用澳门地名' });
  const f = facts();
  const chat = chatBox('大厅里的人都能看到');
  const join = joinByRoom();

  fill(root, h('div', { class: 'lobby' },
    h('section', { class: 'stack' }, h('div', {}, h('div', { class: 'lobby-head' }, h('h1', {}, '大厅'), online, join.el), list),
      h('section', { class: 'tin' }, h('div', { class: 'in' }, h('h2', {}, '聊天'), chat.el))),
    h('div', { class: 'side' },
      h('section', { class: 'tin' }, h('div', { class: 'in newtable' },
        h('h2', {}, '开打'),
        h('button', { class: 'btn main wide', onclick: () => act.quickPlay(4) }, icon('bot'), '马上和机器人打一局'),
        h('div', { class: 'or' }, '或者开一桌等同学'),
        h('label', { class: 'field' }, h('span', {}, '桌名'), nameIn),
        h('div', { class: 'field' }, h('span', {}, '几个座位'), seg('seats', [2, 3, 4, 5, 6].map((x) => [x, x]), seats, (v) => { seats = v; pref.set('seats', v); }, '几个座位')),
        h('button', { class: 'btn wide', onclick: create }, '开一桌'),
        h('small', { class: 'muted' }, '报名费 1,000 MOP。三人内冠军独得，四人起前两名七三分。'))),
      h('section', { class: 'tin' }, h('div', { class: 'in factsbox' }, f, h('button', { class: 'btn small', onclick: togglePackets }, icon('packet'), '抓包'))))));

  function create() {
    const n = nameIn.value.trim();
    if (/\s/.test(n)) return toast('桌名里不能有空格', 'warn');
    act.create(n, seats);
  }

  const alive = (t) => st.pulse.live.find((x) => x.id === t.id)?.alive ?? t.seated;
  const row = (t) => {
    const waiting = t.state === WAITING, full = t.seated >= t.max;
    return h('li', {},
      lid(t.name),
      h('div', {}, h('strong', { class: 'disp' }, t.name), h('small', {}, `房间号 ${roomText(t.room)}`)),
      h('div', { class: 'meta' },
        h('div', { class: 'c-state' }, h('span', { class: `state ${waiting ? '' : 'playing'}` }, waiting ? '等人' : '比赛中'), h('small', {}, waiting ? `房主 ${t.owner}` : t.hand ? `第 ${t.hand} 手` : '刚开打')),
        h('div', { class: 'c-seats' }, waiting ? dots(t.seated, t.max) : h('span', {}, '还剩 ', h('span', { class: 'n' }, `${alive(t)}/${t.seated}`), ' 人'))),
      waiting
        ? h('button', { class: 'btn main', disabled: full, onclick: () => act.join(t.id) }, full ? '满了' : '加入')
        : h('a', { class: 'btn', href: `#/watch/${t.id}` }, icon('eye'), '观看'));
  };

  function update() {
    const p = st.pulse;
    online.textContent = p.up ? `在线 ${Math.max(1, p.online)} 人` : '';   // 人数 2 秒问一次，至少有我自己
    fillIf(list, JSON.stringify([st.tables, st.tables?.map(alive)]), () => {
      if (!st.tables) return [1, 2, 3].map(() => h('div', { class: 'skeleton', 'aria-hidden': 'true' }));
      if (!st.tables.length) return h('div', { class: 'blank' }, lid('官也街'), h('h2', {}, '还没有人开桌'),
        h('p', { class: 'muted' }, '开一桌等同学来坐，或者先和三个机器人打一局熟悉规则。'),
        h('button', { class: 'btn main', onclick: () => act.quickPlay(4) }, icon('bot'), '马上和机器人打一局'));
      const order = [...st.tables].sort((a, b) => a.state - b.state || a.id - b.id);   // 能坐的排前面
      return h('ul', { class: 'rows' }, order.map(row));
    });
    join.update();
    chat.update();
  }

  act.refreshTables();
  const timer = setInterval(() => { if (!document.hidden && link.state === 'open') act.refreshTables(); }, 2000);
  const off = on('net', () => f.draw());
  update();
  return { update, unmount() { clearInterval(timer); off(); join.unmount(); chat.unmount(); } };
}
export { num };
