// 牌桌右边的三个标签：记录、聊天（或弹幕）、牌型
import { h, fill, add } from '../dom.js';
import { handRanks } from '../cards.js';
import { rich } from '../text.js';

export function side({ tabs, root, onshow }) {
  let cur = tabs[0].id;
  const pane = h('div', { class: 'sidepane', role: 'tabpanel', tabIndex: 0 });
  const bar = h('div', { class: 'sidetabs', role: 'tablist' });
  const el = h('aside', { class: 'play-side', 'aria-label': '记录和聊天' }, bar, pane);
  const unread = new Map();

  function drawBar() {
    fill(bar, tabs.map((t) => h('button', { role: 'tab', 'aria-selected': String(t.id === cur), onclick: () => show(t.id) }, t.name, unread.get(t.id) ? h('span', { class: 'unread' }, unread.get(t.id)) : null)));
  }
  function show(id, first) {
    cur = id;
    unread.delete(id);
    const t = tabs.find((x) => x.id === id);
    el.querySelector('.sidechat')?.remove();
    fill(pane, t.body());
    if (t.foot) el.append(t.foot());
    drawBar();
    if (!first) onshow?.(id);
    pane.scrollTop = pane.scrollHeight;
  }
  show(cur, true);
  return {
    el, pane, show,
    get current() { return cur; },
    visible: () => el.offsetParent !== null || getComputedStyle(el).display !== 'none',
    bump(id) { if (id !== cur || getComputedStyle(el).display === 'none') { unread.set(id, (unread.get(id) ?? 0) + 1); drawBar(); } },
    toggle() { root.classList.toggle('side-open'); if (root.classList.contains('side-open')) { unread.delete(cur); drawBar(); pane.scrollTop = pane.scrollHeight; } },
    get unread() { return [...unread.values()].reduce((a, b) => a + b, 0); },
  };
}

// 记录：只追加新的行，滚到底部时自动跟着走
export function logList() {
  const el = h('div', { class: 'loglist', role: 'log', 'aria-live': 'polite' });
  let lastN = 0;
  return {
    el,
    draw(g, pane) {
      const end = g.logs.at(-1)?.n ?? 0;
      if (end === lastN) return;
      if (end < lastN) { fill(el); lastN = 0; }
      const stick = !pane || pane.scrollHeight - pane.scrollTop - pane.clientHeight < 60;
      add(el, g.logs.filter((l) => l.n > lastN).map((l) => h('p', { class: l.kind }, rich(l.text))));
      while (el.children.length > 260) el.firstChild.remove();
      lastN = end;
      if (pane && stick) pane.scrollTop = pane.scrollHeight;
    },
  };
}

export const ranksTab = { id: 'ranks', name: '牌型', body: () => handRanks() };
