// 比赛页：我坐在桌上
import { h, fill, fillIf, setText, num } from '../dom.js';
import { icon, lid } from '../art.js';
import { st, act, link, on, emit, toast } from '../store.js';
import { T, ACT, TURN_F, SEAT, ERR } from '../proto.js';
import { Stage } from '../table.js';
import { describe } from '../poker.js';
import { rich } from '../text.js';
import { sound, pref } from '../ui.js';
import { togglePackets } from '../packets.js';
import { side, logList, ranksTab } from './side.js';
import { chatBox } from './chat.js';

export default function play(root) {
  const stage = new Stage('play');
  const g0 = st.game;
  const title = h('h1', { class: 'title' }, g0?.name ?? '');
  const info = h('div', { class: 'facts-line' });
  const lat = h('button', { class: 'lat', title: '网络状况，点开看抓包', onclick: togglePackets });
  const snd = h('button', { class: 'btn iconbtn', onclick: () => { sound.toggle(); drawSound(); } });
  const drawSound = () => { fill(snd, icon(sound.on ? 'sound' : 'mute')); snd.setAttribute('aria-pressed', String(sound.on)); snd.setAttribute('aria-label', sound.on ? '声音：开' : '声音：关'); snd.title = sound.on ? '关掉声音' : '打开声音'; };
  const acts = h('section', { class: 'acts', 'aria-label': '操作' });
  const log = logList(), chat = chatBox('只有这一桌的人看得到');
  const sideBtn = h('button', { class: 'btn iconbtn side-btn', 'aria-label': '记录和聊天', title: '记录和聊天', onclick: () => sd.toggle() }, icon('chat'));

  fill(root, h('header', { class: 'play-head' }, lid(g0?.name ?? ''), title, info,
    h('div', { class: 'tools' }, lat, snd,
      h('button', { class: 'btn iconbtn', 'aria-label': '打开抓包面板', title: '抓包（`）', onclick: togglePackets }, icon('packet')), sideBtn,
      h('button', { class: 'btn iconbtn', 'aria-label': '离开比赛', title: '离开比赛', onclick: () => emit('askleave', { where: 'table' }) }, icon('out')))));
  drawSound();
  const sd = side({
    root,
    tabs: [
      { id: 'log', name: '记录', body: () => log.el },
      { id: 'chat', name: '聊天', body: () => { chat.update(); return chat.log; }, foot: () => h('div', { class: 'sidechat' }, chat.form) },
      ranksTab,
    ],
    onshow: () => { if (st.game) log.draw(st.game, sd.pane); },
  });
  const speak = h('p', { class: 'sr', 'aria-live': 'assertive' });
  root.append(stage.el, acts, sd.el, speak);

  // ---- 操作区 ----
  let sent = null;              // 已经出手、等服务器确认
  let amount = 0, turnKey = '';
  let ui = null;

  const clampTo = (v, t) => Math.max(t.minTo, Math.min(t.maxTo, Math.round(v)));

  function potTo(f) {           // 加注到“几分之几个底池”
    const g = st.game, t = g.turn, bet = g.mine?.bet ?? 0;
    return clampTo(bet + t.toCall + f * (g.pot + t.toCall), t);
  }

  function send(a, v = 0) {
    if (sent || !st.game?.myTurn) return;
    if (!act.action(a, v)) { toast('现在连不上服务器，等一下会自动重连', 'warn'); return; }
    sent = { a, v };
    draw();
  }
  function callOrCheck() {
    const t = st.game?.turn;
    if (st.game?.myTurn) send(t.flags & TURN_F.CAN_CHECK ? ACT.CHECK : ACT.CALL);
  }
  function raise() {
    const t = st.game?.turn;
    if (!st.game?.myTurn || !(t.flags & TURN_F.CAN_RAISE)) return;
    const v = clampTo(amount, t);
    if (v >= t.maxTo) send(ACT.ALLIN);
    else send(t.flags & TURN_F.IS_BET ? ACT.BET : ACT.RAISE, v);
  }
  function setAmount(v) {
    const t = st.game?.turn;
    if (!t || !ui?.range) return;
    amount = clampTo(v || 0, t);
    ui.range.value = amount;
    if (document.activeElement !== ui.numIn) ui.numIn.value = amount;
    drawGo();
  }
  function drawGo() {
    const t = st.game.turn, all = amount >= t.maxTo;
    fill(ui.go, h('span', {}, all ? '全下' : t.flags & TURN_F.IS_BET ? '下注' : '加注到', h('kbd', {}, 'R')), h('small', {}, num(amount)));
    ui.go.classList.toggle('allin', all);
  }

  function buildTurn(g) {
    const t = g.turn, canCheck = !!(t.flags & TURN_F.CAN_CHECK), canRaise = !!(t.flags & TURN_F.CAN_RAISE);
    const stack = g.mine?.stack ?? 0, callAll = !canCheck && t.toCall >= stack;
    ui = {
      clock: h('i'), sec: h('span', { class: 'sec' }), hand: h('div', { class: 'handline' }),
      go: canRaise ? h('button', { class: 'btn go', onclick: raise }) : null,
    };
    amount = t.minTo;
    let box = h('div');
    if (canRaise) {
      ui.range = h('input', { type: 'range', min: t.minTo, max: t.maxTo, step: 1, value: t.minTo, 'aria-label': '加到多少', oninput: () => {
        const v = +ui.range.value;
        setAmount(v <= t.minTo || v >= t.maxTo ? v : Math.round(v / 10) * 10);   // 中间按 10 取整，两头保留精确值
      } });
      ui.numIn = h('input', { class: 'input', type: 'number', inputMode: 'numeric', min: t.minTo, max: t.maxTo, value: t.minTo, 'aria-label': '加到多少，直接填数字', oninput: () => setAmount(+ui.numIn.value), onblur: () => { ui.numIn.value = amount; }, onkeydown: (e) => { if (e.key === 'Enter') raise(); } });
      const pre = [['最小', () => t.minTo], ['半池', () => potTo(0.5)], ['2/3池', () => potTo(2 / 3)], ['满池', () => potTo(1)], ['全下', () => t.maxTo]];
      box = h('div', { class: 'raisebox' }, h('div', { class: 'presets' }, pre.map(([n, f]) => h('button', { class: 'btn', type: 'button', onclick: () => setAmount(f()) }, n))),
        h('div', { class: 'sliderow' }, ui.range, ui.numIn));
    }
    const callBtn = h('button', { class: 'btn call', onclick: callOrCheck },
      h('span', {}, canCheck ? '过牌' : callAll ? '全下跟注' : '跟注', h('kbd', {}, 'C')), canCheck ? h('small', {}, '不加钱') : h('small', {}, num(Math.min(t.toCall, stack))));
    fill(acts, h('div', { class: 'clock' }, ui.clock), h('div', { class: 'turnbox' },
      h('div', { class: 'turninfo' }, h('b', {}, '轮到你', ui.sec), ui.hand), box,
      h('div', { class: 'actbtns' },
        !canCheck && h('button', { class: 'btn fold', onclick: () => send(ACT.FOLD) }, h('span', {}, '弃牌', h('kbd', {}, 'F'))), callBtn, ui.go)));
    if (canRaise) setAmount(t.minTo);
    const left = Math.max(0, g.deadline - Date.now());
    ui.clock.animate([{ transform: `scaleX(${Math.min(1, left / g.turnMs)})` }, { transform: 'scaleX(0)' }], { duration: left, fill: 'forwards' });
  }

  // ---- 一手打完：亮不亮牌。默认不亮，不选也是不亮 ----
  function choose(yes) {
    const g = st.game;
    if (!g?.canChoose) return;
    if (!act.show(yes)) { toast('现在连不上服务器，等一下会自动重连', 'warn'); return; }
    g.chose = yes ? 'show' : 'hide';
    draw();
  }
  const showBtn = (cls = '') => h('button', { class: `btn show ${cls}`, onclick: () => choose(true) }, h('span', {}, icon('eye'), '亮牌', h('kbd', {}, 'S')));
  function buildChoice(g) {
    ui = { clock: h('i'), sec: h('span', { class: 'sec' }) };
    const me = g.mine;
    fill(acts, h('div', { class: 'clock' }, ui.clock), h('div', { class: 'showbox' },
      h('div', { class: 'showask' }, h('b', {}, me.folded ? '弃掉的牌，要亮吗？' : g.shown ? '这手没赢，要亮牌吗？' : me.won ? '没人跟，要亮牌吗？' : '要亮出底牌吗？'),
        h('span', { class: 'muted' }, '不选就是不亮，', ui.sec, g.ended.over ? ' 秒后出名次' : ' 秒后下一手')),
      h('div', { class: 'actbtns' },
        h('button', { class: 'btn', onclick: () => choose(false) }, h('span', {}, icon('eyeoff'), '不亮', h('kbd', {}, 'N'))), showBtn())));
    const left = Math.max(0, g.ended.until - Date.now());
    ui.clock.animate([{ transform: `scaleX(${Math.min(1, left / g.ended.pause)})` }, { transform: 'scaleX(0)' }], { duration: left, fill: 'forwards' });
  }

  function idleText(g) {
    const me = g.mine, hand = me?.cards && !me.folded ? describe(me.cards, g.board) : '';
    if (st.busy === 'exit') return ['正在返回大厅……'];
    if (sent) return ['已出手，等服务器确认……'];
    if (!g.hand) return ['比赛开始，马上发牌'];
    if (!g.active) {
      const next = g.ended?.over ? '马上出名次' : '下一手马上开始';
      if (g.chose === 'hide') return [`没有亮牌，${next}`];
      if (g.chose === 'show') return [`底牌亮给全桌看了，${next}`];
      return [me?.shown ? `你赢了摊牌，按规则亮了底牌，${next}` : `这一手结束，${next}`];
    }
    const who = g.toAct >= 0 ? g.nameOf(g.toAct) : '';
    const head = me?.folded ? '你已弃牌' : me?.allin ? '你已全下，等结果' : who ? `等${who}` : '发牌中';
    return [head, hand && h('span', { class: 'hand' }, `你现在是：${hand}`)];
  }

  function draw() {
    const g = st.game;
    if (!g) return;
    const me = g.mine, out = me && me.place > 0;
    if (g.myTurn && !sent && !out && st.busy !== 'exit') {
      const key = `${g.hand}|${g.deadline}`;
      if (turnKey !== key) { turnKey = key; buildTurn(g); acts.__key = 'turn' + key; }
      acts.classList.add('on');
      setText(ui.hand, me.cards ? describe(me.cards, g.board) || `底池 ${num(g.pot)}` : '');
      tick();
      return;
    }
    acts.classList.remove('on', 'late');
    const pick = g.canChoose && st.busy !== 'exit', over = !!g.ended?.over;
    if (pick && !out) {
      const key = `pick${g.hand}|${g.ended.until}`;
      if (turnKey !== key) { turnKey = key; buildChoice(g); acts.__key = key; }
      tick();
      return;
    }
    turnKey = '';
    ui = null;
    if (out) {                  // 出局的人也可能是刚输掉这一手：亮不亮照样由他选
      fillIf(acts, `out${me.place}${st.busy}${pick}${over}`, () => h('div', { class: 'outbox' }, h('b', {}, me.place === 1 ? '你夺冠了' : `你出局了，第 ${me.place} 名`),
        h('span', { class: 'muted' }, over ? '比赛结束，马上出名次。' : '可以留下看完，名次已经定了。'),
        pick && showBtn('small'),
        !over && h('button', { class: 'btn main', disabled: st.busy === 'exit', onclick: () => act.exitMatch() }, st.busy === 'exit' ? '正在返回大厅……' : '回大厅')));
      return;
    }
    const t = idleText(g), recent = g.logs.slice(-2).map((l) => l.text);
    fillIf(acts, 'idle' + t.map((x) => x?.textContent ?? x).join('|') + recent.join('|'), () => h('div', { class: 'idle' }, t, h('div', { class: 'recent' }, recent.map((x) => h('p', {}, rich(x))))));
  }

  function tick() {
    const g = st.game;
    stage.tick(g);
    if (g?.ended && !g.myTurn) {
      if (!g.canChoose) { if (turnKey.startsWith('pick') || acts.querySelector('.btn.show')) draw(); }      // 时间到，收起来
      else if (ui?.sec) setText(ui.sec, Math.max(1, Math.ceil((g.ended.until - Date.now()) / 1000)));
      return;
    }
    if (!g?.myTurn || !ui) return;
    const left = Math.max(0, g.deadline - Date.now()), sec = Math.ceil(left / 1000);
    if (ui.sec.textContent !== `${sec}`) {
      setText(ui.sec, sec);
      if (sec <= 5 && sec > 0) sound.play('tick');
    }
    acts.classList.toggle('late', left < 5500);
  }

  function drawInfo(g) {
    const left = g.hand ? g.handsPerLevel - ((g.hand - 1) % g.handsPerLevel) : 0;
    const alive = g.aliveCount;
    fillIf(info, `${g.hand}|${g.sb}|${alive}`, () => g.hand ? [h('span', {}, '盲注 ', h('b', {}, `${g.sb}/${g.bb}`)), h('span', {}, '第 ', h('b', {}, g.hand), ' 手'), h('span', {}, `再过 ${left} 手涨盲`), h('span', {}, '还剩 ', h('b', {}, alive), ' 人')] : []);
  }

  function drawNet() {
    const p = st.net, off = link.state !== 'open';
    const lost = !off && p && (p.unreachable || (p.loss !== 255 && p.loss > 5));
    fill(lat, icon('wifi'), off ? '断开' : link.rtt === null ? '…' : `${link.rtt} ms`);
    lat.classList.toggle('bad', off || lost);
  }

  function update() {
    const g = st.game;
    if (!g) return;
    setText(title, g.name);
    stage.draw(g, st.replaying || first);
    drawInfo(g);
    log.draw(g, sd.current === 'log' ? sd.pane : null);
    if (sd.current === 'chat') { const end = chat.log.scrollHeight; chat.update(); if (chat.log.scrollHeight !== end) sd.pane.scrollTop = sd.pane.scrollHeight; }
    draw();
    document.title = g.myTurn ? '轮到你了 · MUST Poker' : `${g.name} · MUST Poker`;
    first = false;
  }

  let first = true;
  const offs = [
    on('game', ({ type, m }) => {
      const g = st.game;
      if (type === T.PLAYER_ACTION && m.seat === g?.me) sent = null;
      if (type === T.HAND_START || type === T.YOUR_TURN) sent = null;
      if (type === T.PLAYER_ACTION && m.amount > 0) sound.play('chip');
      else if (type === T.COMMUNITY_CARDS || type === T.HOLE_CARDS || type === T.SHOW_CARDS) sound.play('card');
      else if (type === T.HAND_END && g?.canChoose) speak.textContent = '这一手打完了，可以亮出底牌，不选就是不亮';
      else if (type === T.POT_AWARD && m.kind === 0) { stage.award(m.seat, m.amount); if (m.seat === g?.me) sound.play('win'); }
    }),
    on('myturn', () => {
      sound.play('turn');
      const t = st.game.turn;
      speak.textContent = `轮到你，底池 ${t.pot}，${t.flags & TURN_F.CAN_CHECK ? '可以过牌' : `跟注要 ${t.toCall}`}，还有 ${t.timeout} 秒`;
    }),
    on('refused', (m) => { if (sent && m.code !== ERR.SHUTDOWN) { sent = null; turnKey = ''; draw(); } }),
    on('chat', () => { sd.bump('chat'); drawUnread(); }),
    on('danmaku', (m) => { if (pref.get('danmaku', true)) stage.fly(m.from, m.text, m.from === st.name); }),
    on('net', drawNet),
  ];
  function drawUnread() {
    sideBtn.querySelector('.unread')?.remove();
    if (sd.unread && !root.classList.contains('side-open') && getComputedStyle(sd.el).display === 'none') sideBtn.append(h('span', { class: 'unread' }, sd.unread));
  }
  sideBtn.addEventListener('click', drawUnread);

  function onKey(e) {
    if (e.metaKey || e.ctrlKey || e.altKey || document.querySelector('dialog[open]')) return;
    const typing = e.target.closest?.('input:not([type="range"]), textarea');
    if (typing) return;
    const g = st.game, k = e.key.toLowerCase();
    if (g?.canChoose && (k === 's' || k === 'n')) { e.preventDefault(); choose(k === 's'); return; }
    if (!g?.myTurn || sent) return;
    const t = g.turn, step = Math.max(10, g.bb);
    if (k === 'f') { if (t.flags & TURN_F.CAN_CHECK) toast('可以免费过牌，不用弃'); else send(ACT.FOLD); }
    else if (k === 'c') callOrCheck();
    else if (k === 'r') raise();
    else if (e.key === 'ArrowUp') setAmount(amount + step);
    else if (e.key === 'ArrowDown') setAmount(amount - step);
    else return;
    e.preventDefault();
  }
  addEventListener('keydown', onKey);
  const timer = setInterval(() => { tick(); }, 250);
  if (g0) act.watch(g0.id);               // 也收本桌的多播：观众的弹幕从这里来
  drawNet();
  update();
  return {
    update,
    unmount() {
      clearInterval(timer);
      removeEventListener('keydown', onKey);
      offs.forEach((f) => f());
      stage.destroy();
      chat.unmount();
      act.watch(0);
    },
  };
}
export { SEAT };
