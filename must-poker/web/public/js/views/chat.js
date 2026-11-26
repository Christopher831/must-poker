// 聊天框：大厅、等待室、牌桌都用它
import { h, fill, setText } from '../dom.js';
import { st, act, toast } from '../store.js';

export function chatBox(hint, send = (t) => act.chat(t), big = true) {
  const log = h('div', { class: 'chatlog', role: 'log', 'aria-label': '聊天记录', tabIndex: 0 });
  const input = h('input', { class: 'input', maxLength: 80, placeholder: '说点什么', 'aria-label': `聊天，${hint}`, enterKeyHint: 'send', autocomplete: 'off' });
  let drawn = -1, lastAt = 0;
  const form = h('form', { class: 'chatform', onsubmit: (e) => {
    e.preventDefault();
    const t = input.value.trim();
    if (!t) return;
    input.value = '';
    if (t === '/must') { egg(); return; }
    send(t);
  } }, input, h('button', { class: 'btn', type: 'submit' }, '发送'));
  const el = h('div', { class: 'chatbox' }, big && log, form);

  function update() {
    if (!big || (drawn === st.chat.length && st.chat.at(-1)?.at === lastAt)) return;
    drawn = st.chat.length;
    lastAt = st.chat.at(-1)?.at ?? 0;
    const atEnd = log.scrollHeight - log.scrollTop - log.clientHeight < 40;
    fill(log, st.chat.length ? st.chat.map((c) => h('p', {}, h('b', { class: c.from === st.name ? 'me' : '' }, h('bdi', {}, c.from)), c.text)) : h('p', { class: 'empty' }, hint));
    if (atEnd) log.scrollTop = log.scrollHeight;
  }
  update();
  return { el, log, form, input, update, unmount() {} };
}

export function egg() { toast('意诚格物'); }
export { setText };
