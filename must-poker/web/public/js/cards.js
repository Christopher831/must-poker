// cards.js —— 画一张牌
import { h } from './dom.js';
import { suitSvg, backArt } from './art.js';
import { rankText, suitOf, isRed, valid, cardLabel, rankOf } from './poker.js';

export function card(c, cls = '') {
  if (!valid(c)) return h('div', { class: `card back ${cls}`, role: 'img', 'aria-label': '扣着的牌' }, backArt());
  return h('div', { class: `card ${isRed(c) ? 'red' : ''} ${cls}`, role: 'img', 'aria-label': cardLabel(c) },
    h('span', { class: 'rk' }, rankText(c)), suitSvg(suitOf(c), 'sm'), suitSvg(suitOf(c), 'lg'));
}

const c = (r, s) => 'cdhs'.indexOf(s) * 13 + ['2', '3', '4', '5', '6', '7', '8', '9', '10', 'J', 'Q', 'K', 'A'].indexOf(r);
const EX = [
  ['同花顺', '同一花色连着五张', ['9s', '8s', '7s', '6s', '5s']], ['四条', '四张一样的', ['Kc', 'Kd', 'Kh', 'Ks', '3d']],
  ['葫芦', '三张加一对', ['Jh', 'Js', 'Jd', '6c', '6h']], ['同花', '同一花色五张', ['Ad', 'Jd', '8d', '6d', '2d']],
  ['顺子', '连着五张，A 可以当 1', ['10c', '9h', '8s', '7d', '6c']], ['三条', '三张一样的', ['7s', '7h', '7d', 'Kc', '2s']],
  ['两对', '两个对子', ['Qh', 'Qs', '5d', '5c', '9h']], ['一对', '两张一样的', ['10d', '10s', 'Ah', '8c', '4d']],
  ['高牌', '什么都没有，比最大的一张', ['As', 'Jd', '9c', '6h', '3s']],
];
export function handRanks() {
  return h('ol', { class: 'handrank' }, EX.map(([n, t, cs]) => h('li', {}, h('div', {}, h('b', {}, n), h('small', { class: 'muted' }, h('br'), t)),
    h('div', { class: 'cards', vars: { '--w': '38px' }, role: 'img', 'aria-label': `例子：${cs.map((x) => cardLabel(c(x.slice(0, -1), x.at(-1)))).join('、')}` }, cs.map((x) => card(c(x.slice(0, -1), x.at(-1))))))));
}
export { rankOf };
