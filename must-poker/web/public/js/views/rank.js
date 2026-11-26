import { h, fill, fillIf, num } from '../dom.js';
import { st, act } from '../store.js';

export default function rank(root) {
  const box = h('div', { class: 'tin clip' });
  fill(root, h('h1', {}, '排行榜'), box);
  act.history(1);
  const timer = setInterval(() => act.history(1), 8000);
  function update() {
    fillIf(box, JSON.stringify([st.rank, st.name]), () => {
      if (!st.rank) return [1, 2, 3].map(() => h('div', { class: 'skeleton' }));
      if (!st.rank.length) return h('div', { class: 'blank' }, h('p', {}, '还没有人。'));
      return h('table', { class: 'table' },
        h('thead', {}, h('tr', {}, h('th', {}, '名次'), h('th', {}, '玩家'), h('th', { class: 'r opt' }, '参赛'), h('th', { class: 'r' }, '夺冠'), h('th', { class: 'r' }, '筹码 MOP'))),
        h('tbody', {}, st.rank.map((x) => h('tr', { class: x.name === st.name ? 'me' : '' },
          h('td', { class: 'no' }, x.no), h('td', {}, h('bdi', {}, x.name), x.name === st.name ? '（你）' : ''),
          h('td', { class: 'r opt' }, x.games), h('td', { class: 'r' }, x.wins), h('td', { class: 'r n' }, num(x.chips))))));
    });
  }
  update();
  return { update, unmount() { clearInterval(timer); } };
}
