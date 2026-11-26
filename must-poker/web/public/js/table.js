// table.js —— 牌桌的台面：座位、公共牌、底池、下注、倒计时。玩家页和观战页共用。

import { h, fill, fillIf, setText, num, calm, svg } from './dom.js';
import { ring, landmark, chipIcon, icon } from './art.js';
import { card } from './cards.js';
import { SEAT } from './proto.js';
import { streetName } from './game.js';
import { bestFive } from './poker.js';
import { roomText } from './text.js';

// 座位坐标（台面宽高的百分比），0 号永远在正下方，其余按顺时针。
// 第三个数是锚点：b 贴底、t 贴顶（牌朝下亮）、m 居中。
const WIDE = {
  2: [[50, 98, 'b'], [50, 1.5, 't']],
  3: [[50, 98, 'b'], [14, 27, 'm'], [86, 27, 'm']],
  4: [[50, 98, 'b'], [10, 47, 'm'], [50, 1.5, 't'], [90, 47, 'm']],
  5: [[50, 98, 'b'], [11, 68, 'm'], [24, 1.5, 't'], [76, 1.5, 't'], [89, 68, 'm']],
  6: [[50, 98, 'b'], [11, 72, 'm'], [11, 29, 'm'], [50, 1.5, 't'], [89, 29, 'm'], [89, 72, 'm']],
};
const WIDE_BET = {
  2: [[50, 63], [63, 20]], 3: [[50, 63], [29, 21], [71, 21]], 4: [[50, 63], [27, 63], [63, 20], [73, 63]],
  5: [[50, 63], [27, 63], [36, 21], [64, 21], [73, 63]], 6: [[50, 63], [27, 65], [26, 29], [63, 20], [74, 29], [73, 65]],
};
const TALL = {
  2: [[50, 99, 'b'], [50, 1, 't']],
  3: [[50, 99, 'b'], [19, 1, 't'], [81, 1, 't']],
  4: [[50, 99, 'b'], [15.5, 19.5, 'm'], [50, 1, 't'], [84.5, 19.5, 'm']],
  5: [[50, 99, 'b'], [15.5, 65, 'm'], [20, 1, 't'], [80, 1, 't'], [84.5, 65, 'm']],
  6: [[50, 99, 'b'], [15.5, 66, 'm'], [15.5, 19.5, 'm'], [50, 1, 't'], [84.5, 19.5, 'm'], [84.5, 66, 'm']],
};
const TALL_BET = {
  2: [[80, 84], [76, 11]], 3: [[80, 84], [19, 27], [81, 27]], 4: [[80, 84], [39, 21], [76, 11], [61, 21]],
  5: [[80, 84], [39, 66], [20, 27], [80, 27], [61, 66]], 6: [[80, 84], [39, 67], [39, 21], [76, 11], [61, 21], [61, 67]],
};

export class Stage {
  constructor(mode) {
    this.mode = mode;                      // 'play' | 'watch'
    this.seats = new Map();
    this.boardKey = '';
    this.shownCards = [];
    this.pot = h('span', { class: 'n' }, '0');
    this.street = h('span', { class: 'streetname' });
    this.board = h('div', { class: 'board', 'aria-label': '公共牌' });
    this.said = h('div', { class: 'said' });
    this.wm = h('div');
    this.printL = h('div', { class: 'print l', 'aria-hidden': 'true' });
    this.printR = h('div', { class: 'print r', 'aria-hidden': 'true' });
    this.layer = h('div');
    this.danmaku = h('div', { class: 'danmaku', 'aria-hidden': 'true' });
    this.el = h('section', { class: 'stage', 'aria-label': '牌桌' },
      h('div', { class: 'tray' }, this.wm, this.printL, this.printR),
      h('div', { class: 'center' }, h('div', { class: 'potline' }, this.street, chipIcon(), h('span', {}, '底池'), this.pot), this.board, this.said),
      this.layer, this.danmaku);
    for (let i = 0; i < 5; i++) this.board.append(h('div', { class: 'slot' }));
    this.ro = new ResizeObserver(() => this.layout());
    this.ro.observe(this.el);
  }

  destroy() { this.ro.disconnect(); }

  // ---- 布局 ----
  layout() {
    const g = this.game, r = this.el.getBoundingClientRect();
    if (!g || !g.seats.length || !r.width) return;
    const wide = r.width / r.height > 1.18, n = Math.max(2, g.seats.length);
    this.el.classList.toggle('wide', wide);
    this.narrow = !wide || r.width < 700;      // 名牌窄，动作只写两个字，数额看面前的注
    const pos = (wide ? WIDE : TALL)[n], bet = (wide ? WIDE_BET : TALL_BET)[n];
    const first = g.me >= 0 ? g.me : 0;
    for (const [i, s] of this.seats) {
      const k = (i - first + n) % n, [px, y, a] = pos[k] ?? [50, 50, 'm'];
      const half = ((s.el.offsetWidth / 2 + 4) / r.width) * 100, x = Math.min(100 - half, Math.max(half, px));   // 再窄也不出界
      s.at = { x, y, a, k };
      s.el.style.setProperty('--x', `${x}%`);
      s.el.style.setProperty('--y', `${y}%`);
      s.el.style.setProperty('--ty', a === 'b' ? '-100%' : a === 't' ? '0%' : '-50%');
      s.el.style.setProperty('--fx', `${((50 - x) / 100) * r.width}px`);
      s.el.style.setProperty('--fy', `${((45 - y) / 100) * r.height}px`);
      s.el.classList.toggle('top', a === 't');
      s.el.classList.toggle('left', x < 35);
      s.el.classList.toggle('right', x > 65);
    }
    this.#placeBets(r, bet);
    const R = (e) => e.getBoundingClientRect(), hit = (a, b) => a.left < b.right + 4 && b.left < a.right + 4 && a.top < b.bottom + 4 && b.top < a.bottom + 4;
    const blocks = [...this.seats.values()].flatMap((s) => [R(s.plate), ...(s.at.k === 0 ? [...s.cards.children].map(R) : [])]);
    for (const p of [this.printL, this.printR]) p.classList.toggle('hid', blocks.some((b) => hit(R(p), b)));   // 会被名牌或手牌压住就不印
  }

  // 下注的小牌子：先放在预设的位置，和名牌、公共牌、底池、底牌撞上了就往旁边找最近的空处
  #placeBets(r, bet) {
    const rel = (e) => { const b = e.getBoundingClientRect(); return [b.left - r.left, b.top - r.top, b.right - r.left, b.bottom - r.top]; };
    const card = this.board.firstElementChild.offsetWidth, busy = [...this.board.children].map(rel);
    const mid = r.width / 2, pot = rel(this.pot.parentElement), potHalf = Math.max((pot[2] - pot[0]) / 2, 108);
    busy.push([mid - potHalf, pot[1], mid + potHalf, pot[3]]);
    for (const s of this.seats.values()) {
      const p = rel(s.plate), cx = (p[0] + p[2]) / 2;
      busy.push(p);
      const w = s.at.k === 0 && this.game.me >= 0 ? card * 1.18 + 3 : card * 0.62 + 2, hgt = s.at.k === 0 && this.game.me >= 0 ? card * 1.66 - 10 : card * 0.87 - 12;
      busy.push(s.at.a === 't' ? [cx - w, p[3], cx + w, p[3] + hgt] : [cx - w, p[1] - hgt, cx + w, p[1]]);
    }
    const W = r.width <= 620 ? 30 : 42, H = 15;                // 半宽、半高，按四位数留
    const free = (x, y) => x - W > 2 && x + W < r.width - 2 && y - H > 2 && y + H < r.height - 2 &&
      busy.every((b) => x + W <= b[0] || x - W >= b[2] || y + H <= b[1] || y - H >= b[3]);
    for (const s of this.seats.values()) {
      const [px, py] = bet[s.at.k], bx = (px / 100) * r.width, by = (py / 100) * r.height;
      let at = [bx, by];
      find: for (let d = 0; d <= 170; d += 6)
        for (let a = 0; a < 16; a++) {
          const x = bx + d * Math.cos((a * Math.PI) / 8), y = by + d * Math.sin((a * Math.PI) / 8);
          if (free(x, y)) { at = [x, y]; break find; }
          if (!d) break;
        }
      busy.push([at[0] - W, at[1] - H, at[0] + W, at[1] + H]);
      s.bet.style.setProperty('--x', `${(at[0] / r.width) * 100}%`);
      s.bet.style.setProperty('--y', `${(at[1] / r.height) * 100}%`);
    }
  }

  // ---- 建座位 ----
  #build(g) {
    this.seats.clear();
    fill(this.layer);
    for (const x of g.seats) {
      const s = { cardKey: '', betWas: 0 };
      s.name = h('span', {});
      s.bot = h('span', { class: 'botmark', hidden: true, title: '机器人' }, icon('bot'));
      s.money = h('div', { class: 'money' });
      s.note = h('div', { class: 'note' });
      s.bar = h('i');
      s.cards = h('div', { class: 'seat-cards' });
      s.handname = h('div', { class: 'handname', hidden: true });
      s.marks = h('div', { class: 'marks' });
      s.off = h('div', { class: 'off', hidden: true, title: '心跳中断或已离线', role: 'img', 'aria-label': '心跳中断或已离线' }, icon('wifi'));
      s.plate = h('div', { class: 'plate' }, h('div', { class: 'name' }, s.bot, s.name, s.off, s.marks), s.money, s.note, h('div', { class: 'time' }, s.bar));
      s.el = h('div', { class: 'seat' }, s.cards, s.plate, s.handname);
      s.betText = h('span');
      s.bet = h('div', { class: 'bet', hidden: true }, chipIcon(), s.betText);
      this.seats.set(x.seat, s);
      this.layer.append(s.el, s.bet);
    }
  }

  // ---- 照着状态画 ----
  draw(g, still = false) {
    const quiet = still || calm();
    const fresh = this.game !== g || this.seats.size !== g.seats.length || g.seats.some((s) => !this.seats.has(s.seat));
    this.game = g;
    if (fresh) { this.#build(g); this.shownCards = []; this.boardKey = ''; }
    if (this.wmName !== g.name) { this.wmName = g.name; fill(this.wm, ring(), landmark(g.name)); }

    setText(this.pot, num(g.pot));
    setText(this.street, g.hand ? streetName(g) : '');
    this.street.hidden = !g.hand;
    const alive = g.aliveCount;
    fillIf(this.printL, `${g.room}|${g.hand}`, () => [h('div', {}, `房间号 ${roomText(g.room)}`), g.hand > 0 && h('div', {}, `批号 第 ${g.hand} 手`)]);
    fillIf(this.printR, `${g.sb}|${alive}`, () => [h('div', {}, `净含量 ${alive} 人`), g.sb > 0 && h('div', {}, `盲注 ${g.sb}/${g.bb}`)]);
    this.#drawBoard(g, quiet);
    this.#drawSaid(g);
    this.el.classList.toggle('has-actor', g.toAct >= 0);
    for (const x of g.seats) this.#drawSeat(g, x, this.seats.get(x.seat), quiet);
    const shape = `${g.seats.length}|${!!this.seats.get(g.me)?.cards.children.length}`;
    if (fresh || shape !== this.shape) { this.shape = shape; this.layout(); }
  }

  #drawBoard(g, quiet) {
    const win = g.shown ? this.#winningCards(g) : null;
    const key = g.board.join() + '|' + (win ? [...win].join() : '');
    if (key === this.boardKey) return;
    this.boardKey = key;
    const had = this.shownCards.length <= g.board.length && this.shownCards.every((c, i) => c === g.board[i]) ? this.shownCards.length : 0;
    let k = 0;
    const kids = Array.from({ length: 5 }, (_, i) => {
      const c = g.board[i];
      if (c === undefined) return h('div', { class: 'slot' });
      const isNew = i >= had && !quiet;
      const el = card(c, `${isNew ? 'flip' : ''} ${win ? (win.has(c) ? 'hit' : 'dim') : ''}`);
      if (isNew) el.style.setProperty('--d', `${k++ * 0.13}s`);
      return el;
    });
    fill(this.board, kids);
    this.shownCards = [...g.board];
  }

  #winningCards(g) {
    if (g.board.length < 5) return null;
    const out = new Set();
    for (const s of g.seats) if (s.won > 0 && s.cards) for (const c of bestFive([...s.cards, ...g.board])) out.add(c);
    return out.size ? out : null;
  }

  #drawSaid(g) {
    const wins = g.active ? [] : g.seats.filter((s) => s.won > 0);
    let text = '';
    if (wins.length) text = wins.map((s) => `${g.nameOf(s.seat)}赢得 ${num(s.won)}`).join('，');
    else if (!g.hand) text = '马上发牌';
    setText(this.said, text);
    this.said.className = `said ${wins.length ? 'win' : ''}`;
  }

  #drawSeat(g, x, s, quiet) {
    const alive = x.place <= 1 && !!(x.flags & SEAT.ALIVE), bot = !!(x.flags & SEAT.BOT);
    const acting = g.toAct === x.seat, mine = x.seat === g.me, out = !alive;
    const won = !g.active && x.won > 0;
    const gone = alive && (!(x.flags & SEAT.CONNECTED) || !!(x.flags & SEAT.HB_LOST));
    const open = !mine && !!x.cards;
    const cls = `seat ${mine ? 'mine' : ''} ${acting ? 'acting' : ''} ${x.folded && alive ? 'folded' : ''} ${out ? 'out' : ''} ${x.allin && !x.folded && alive && g.active ? 'allin' : ''} ${won ? 'winner' : ''} ${open ? 'open' : ''} ${x.shown ? 'shown' : ''}`;
    const keep = ['top', 'left', 'right', 'late'].filter((k) => s.el.classList.contains(k)).join(' ');
    s.el.className = `${cls} ${keep}`;

    setText(s.name, x.name);
    s.bot.hidden = !bot;
    setText(s.money, out ? '' : num(x.stack));
    let note = x.note, kind = x.noteKind;
    if (out) { note = x.place > 0 && x.place < 99 ? `第 ${x.place} 名` : '已出局'; kind = ''; }
    else if (won) { note = this.narrow ? '赢了' : `赢得 ${num(x.won)}`; kind = 'win'; }
    else if (acting && this.mode === 'watch') { note = '思考中'; kind = ''; }
    setText(s.note, this.narrow && x.noteKind && x.noteKind !== 'fold' && note === x.note ? note.split(/[ 到]/)[0] : note);
    s.note.className = `note ${kind}`;
    s.off.hidden = !gone;

    const marks = [];
    if (g.hand && x.seat === g.button) marks.push(['dealer', '庄']);
    if (g.hand && alive && g.street === 0 && x.seat === g.sbSeat) marks.push(['', '小']);
    if (g.hand && alive && g.street === 0 && x.seat === g.bbSeat) marks.push(['', '大']);
    const mk = marks.map((m) => m[1]).join('');
    if (s.mk !== mk) { s.mk = mk; fill(s.marks, marks.map(([c, t]) => h('span', { class: `mark ${c}` }, t))); }

    // 手里的牌
    const has = x.dealt && alive && !(x.folded && !mine);
    const key = !has && !x.cards ? '' : `${x.cards ? x.cards.join() : 'back'}|${x.folded && mine ? 'f' : ''}|${g.hand}`;
    if (key !== s.cardKey) {
      const reveal = s.cardKey.startsWith('back') && x.cards;
      s.cardKey = key;
      if (!key) fill(s.cards);
      else fill(s.cards, [0, 1].map((i) => {
        const el = card(x.cards ? x.cards[i] : 0xff, `${quiet ? '' : reveal || mine ? 'flip' : 'deal'} ${x.folded && mine ? 'dim' : ''}`);
        el.style.setProperty('--d', `${i * 0.12}s`);
        return el;
      }));
    }
    // 亮出来的牌说清是什么牌型；我自己没亮的，摊牌时也标给我自己看
    const showName = x.hand && (open || (mine && (x.shown || (g.shown && !x.folded))));
    s.handname.hidden = !showName;
    if (showName) setText(s.handname, x.hand);

    // 面前的注
    if (x.bet > 0) {
      if (s.betWas !== x.bet) {
        setText(s.betText, num(x.bet));
        s.bet.hidden = false;
        s.bet.classList.remove('collect', 'in');
        if (!quiet) { void s.bet.offsetWidth; s.bet.classList.add('in'); }
      }
    } else if (s.betWas > 0) {
      if (quiet) s.bet.hidden = true;
      else {
        const b = s.bet;
        b.classList.add('collect');
        setTimeout(() => { if (b.classList.contains('collect')) { b.hidden = true; b.classList.remove('collect'); } }, 420);
      }
    }
    s.betWas = x.bet;

    // 倒计时条
    if (acting && g.deadline) {
      const tk = `${g.deadline}`;
      if (s.tk !== tk) {
        s.tk = tk;
        const left = Math.max(0, g.deadline - Date.now());
        s.anim?.cancel();
        s.anim = s.bar.animate([{ transform: `scaleX(${Math.min(1, left / g.turnMs)})` }, { transform: 'scaleX(0)' }], { duration: left, fill: 'forwards' });
      }
    } else if (s.tk) { s.tk = ''; s.anim?.cancel(); }
    if (!acting) s.el.classList.remove('late');
  }

  // 赢的筹码从台面中央飞到赢家面前
  award(seat, amount) {
    const s = this.seats.get(seat);
    if (!s || calm()) return;
    const p = h('div', { class: 'bet fly', vars: { '--x': '50%', '--y': '33%' } }, chipIcon(), h('span', {}, num(amount)));
    this.layer.append(p);
    const x = s.el.style.getPropertyValue('--x'), y = s.el.style.getPropertyValue('--y');
    p.animate([{ left: '50%', top: '33%', opacity: 1 }, { left: x, top: y, opacity: 1, offset: 0.8 }, { left: x, top: y, opacity: 0 }], { duration: 800, easing: 'cubic-bezier(0.22, 1, 0.36, 1)' }).onfinish = () => p.remove();
  }

  tick(g) {
    if (!g || g.toAct < 0 || !g.deadline) return;
    this.seats.get(g.toAct)?.el.classList.toggle('late', g.deadline - Date.now() < 5500);
  }

  fly(from, text, me) {
    if (calm()) return;
    const lane = (this.lane = ((this.lane ?? -1) + 1) % 4);
    const p = h('p', { class: me ? 'me' : '', vars: { '--t': `${8 + Math.min(5, text.length / 12)}s` } }, `${from}：${text}`);
    p.style.top = `${6 + lane * 23}%`;
    this.danmaku.append(p);
    p.addEventListener('animationend', () => p.remove());
    while (this.danmaku.children.length > 24) this.danmaku.firstChild.remove();
  }
}
export { svg };
