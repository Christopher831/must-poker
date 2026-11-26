// 观战页：只收多播快照。登录之后从大厅进
import { h, fill, fillIf, setText } from '../dom.js';
import { icon, lid } from '../art.js';
import { st, act, link, on } from '../store.js';
import { Stage } from '../table.js';
import { togglePackets } from '../packets.js';
import { pref } from '../ui.js';
import { side, logList, ranksTab } from './side.js';
import { egg } from './chat.js';

export default function watch(root, id) {
  root.classList.add('watching');
  const stage = new Stage('watch');
  const title = h('h1', { class: 'title' }, `第 ${id} 桌`), info = h('div', { class: 'facts-line' });
  const acts = h('section', { class: 'acts', 'aria-label': '弹幕' });
  const log = logList(), logoBox = h('div');
  const bul = h('div', { class: 'loglist' });
  let showFly = pref.get('danmaku', true);
  const flyBtn = h('button', { class: 'btn iconbtn', onclick: () => { showFly = !showFly; pref.set('danmaku', showFly); drawFly(); } });
  const drawFly = () => { fill(flyBtn, icon(showFly ? 'danmu' : 'danmuoff')); flyBtn.setAttribute('aria-pressed', String(showFly)); flyBtn.title = showFly ? '关掉弹幕' : '打开弹幕'; flyBtn.setAttribute('aria-label', showFly ? '弹幕：开' : '弹幕：关'); };
  drawFly();

  fill(root, h('header', { class: 'play-head' }, logoBox, title, info, h('div', { class: 'tools' }, flyBtn,
    h('button', { class: 'btn iconbtn', 'aria-label': '打开抓包面板', title: '抓包（`）', onclick: togglePackets }, icon('packet')),
    h('button', { class: 'btn iconbtn side-btn', 'aria-label': '记录和弹幕', title: '记录和弹幕', onclick: () => sd.toggle() }, icon('chat')),
    h('a', { class: 'btn', href: '#/lobby' }, icon('out'), h('span', { class: 'hide-s' }, '回大厅'), h('span', { class: 'sr' }, '返回')))));
  const sd = side({ root, tabs: [{ id: 'log', name: '记录', body: () => log.el }, { id: 'bul', name: '弹幕', body: () => bul }, ranksTab] });
  root.append(stage.el, acts, sd.el);

  const input = h('input', { class: 'input', maxLength: 60, placeholder: `以 ${st.name} 的名字发弹幕`, 'aria-label': '发弹幕', autocomplete: 'off', enterKeyHint: 'send' });
  const form = h('form', { class: 'chatform', onsubmit: (e) => {
    e.preventDefault();
    const t = input.value.trim();
    input.value = '';
    if (t === '/must') egg();
    else if (t) act.danmaku(t);
  } }, input, h('button', { class: 'btn main', type: 'submit' }, '发送'));

  let started = Date.now(), emptyDrawn = false;
  const ended = () => Date.now() - (st.watchAt || started) > 4500;

  function update() {
    const g = st.watchGame;
    if (g) {
      setText(title, g.name);
      fillIf(logoBox, g.name, () => lid(g.name));
      const alive = g.aliveCount;
      fillIf(info, `${g.hand}|${g.sb}|${alive}`, () => [h('span', {}, '盲注 ', h('b', {}, `${g.sb}/${g.bb}`)), h('span', {}, '第 ', h('b', {}, g.hand), ' 手'), h('span', {}, '还剩 ', h('b', {}, alive), ' 人')]);
      stage.draw(g, first);
      first = false;
      log.draw(g, sd.current === 'log' ? sd.pane : null);
      document.title = `${g.name} 直播 · MUST Poker`;
    }
    const live = g && !ended();
    if (live) {
      if (acts.__key !== 'form') { acts.__key = 'form'; fill(acts, form); }
      stage.el.hidden = false;
    } else if (ended() && link.state === 'open') {
      const again = st.pulse.live.filter((x) => x.id !== id || !g);
      fillIf(acts, `end${again.map((x) => x.id)}${!!g}`, () => h('div', { class: 'outbox' }, h('b', {}, g ? '比赛结束了' : '这一桌没在打'),
        again.filter((x) => x.id !== id).map((x) => h('a', { class: 'btn', href: `#/watch/${x.id}` }, icon('eye'), `看${x.name}`)),
        h('a', { class: 'btn main', href: '#/lobby' }, '回大厅')));
      if (!g && !emptyDrawn) { emptyDrawn = true; stage.el.hidden = true; root.append(h('div', { class: 'splash watch-empty' }, lid('松山'), h('h2', {}, `第 ${id} 桌现在没有直播`), h('p', { class: 'muted' }, '可能还没开打，或者已经打完了。'))); }
    } else fillIf(acts, 'wait', () => h('div', { class: 'idle' }, '正在加入直播……'));
  }

  let first = true;
  act.watch(id);
  const offs = [
    on('snapshot', update),
    on('danmaku', (m) => {
      if (showFly) stage.fly(m.from, m.text, m.from === st.name);
      bul.append(h('p', {}, h('b', {}, h('bdi', {}, m.from)), ' ', m.text));
      while (bul.children.length > 120) bul.firstChild.remove();
      sd.bump('bul');
    }),
  ];
  const timer = setInterval(update, 1000);
  update();
  return { update, unmount() { clearInterval(timer); offs.forEach((f) => f()); stage.destroy(); act.watch(0); } };
}
