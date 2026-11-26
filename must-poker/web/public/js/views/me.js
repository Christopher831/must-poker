import { h, fill, fillIf, num } from '../dom.js';
import { icon } from '../art.js';
import { rich, tidy } from '../text.js';
import { st, act } from '../store.js';

export default function me(root) {
  const stats = h('div', { class: 'tin mefacts' }), hands = h('div', { class: 'tin' });
  fill(root, h('h1', {}, '我的'), h('div', { class: 'stack' }, stats, hands));
  act.history(0);
  act.history(2);

  function download() {
    const a = h('a', { href: URL.createObjectURL(new Blob([st.hands], { type: 'text/plain' })), download: 'must-poker-hands.txt' });
    a.click();
    setTimeout(() => URL.revokeObjectURL(a.href), 1000);
  }

  function update() {
    const s = st.stats;
    fillIf(stats, JSON.stringify(s), () => h('section', { class: 'in facts' }, h('h2', {}, '战绩成分表'), h('dl', {}, [
      ['筹码', s && `${num(s.chips)} MOP`], ['参赛', s && `${s.games} 场`], ['夺冠', s && `${s.wins} 次`],
      ['夺冠率', s && (s.games ? `${Math.round((s.wins / s.games) * 100)}%` : '还没打过')]].map(([k, v]) => h('div', {}, h('dt', {}, k), h('dd', {}, v ?? '…'))))));
    fillIf(hands, String(st.hands), () => {
      if (st.hands === null) return h('div', { class: 'skeleton' });
      if (!st.hands) return h('div', { class: 'blank' }, h('h2', {}, '还没有牌谱'), h('p', { class: 'muted' }, '打完一场，这里会有每一手的经过。底牌只有摊开的才会记下来。'));
      const blocks = split(st.hands);
      return [h('div', { class: 'in handshead' }, h('h2', {}, `最近一场的牌谱，${blocks.length} 手`), h('button', { class: 'btn small', onclick: download }, icon('save'), '下载')),
        h('div', { class: 'hands' }, blocks.map((b) => h('details', {}, h('summary', {}, b.title, icon('down')), h('pre', {}, b.lines.map((l) => [rich(tidy(l)), '\n'])))))];
    });
  }
  update();
  return { update };
}

function split(text) {
  const out = [];
  for (const l of text.split('\n')) {
    if (/^第 \d+ 手/.test(l)) out.push({ title: l, lines: [] });
    else if (l && out.length && !/^=====/.test(l)) out.at(-1).lines.push(l);
  }
  return out.reverse();
}
