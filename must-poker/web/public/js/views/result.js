import { h, fill, num } from '../dom.js';
import { bigLid, icon } from '../art.js';
import { st, act } from '../store.js';
import { CLOSED } from '../proto.js';
import { sound } from '../ui.js';

export default function result(root) {
  const r = st.result ?? { places: [], text: '', reason: 0, name: '' };
  const mine = r.places.find((p) => p.name === r.me), champ = r.places.find((p) => p.place === 1);
  const empty = r.reason === CLOSED.EMPTY;                  // 机器人桌上真人都走了，提前关闭
  const ok = (r.reason === CLOSED.NORMAL || empty) && r.places.length > 0;
  const title = !ok ? '比赛中止' : empty ? '牌局已关闭' : mine?.place === 1 ? '你夺冠了' : mine ? `你是第 ${mine.place} 名` : `${champ?.name ?? ''} 夺冠`;
  if (ok && !empty && mine?.place === 1) sound.play('win');

  fill(root, h('section', { class: 'tin clip result' },
    h('div', { class: 'result-top' }, bigLid(r.name, mine?.place === 1 ? { top: `${r.name}冠军`, bottom: 'CHAMPION' } : mine ? { bottom: `第 ${mine.place} 名` } : {}), h('h1', {}, title),
      h('p', {}, empty ? `${r.text}，按离开时的名次结算。` : ok ? (mine?.prize ? `奖金 ${num(mine.prize)} MOP 已入账。` : `${r.name}，${r.places.length} 人赛。`) : r.text)),
    ok && h('table', { class: 'table' },
      h('thead', {}, h('tr', {}, h('th', {}, '名次'), h('th', {}, '玩家'), h('th', { class: 'r' }, '奖金'))),
      h('tbody', {}, r.places.map((p) => h('tr', { class: p.name === r.me ? 'me' : '' },
        h('td', { class: 'no' }, p.place), h('td', {}, h('bdi', {}, p.name), p.name === r.me ? '（你）' : ''), h('td', { class: 'r n' }, p.prize ? `${num(p.prize)} MOP` : '—'))))),
    h('div', { class: 'result-foot' },
      h('button', { class: 'btn main', onclick: () => act.dismissResult() }, '回大厅'),
      h('button', { class: 'btn', onclick: () => { act.dismissResult(); act.quickPlay(4); } }, icon('bot'), '再和机器人打一局'))));
  return {};
}
