// game.js —— 一张牌桌此刻的样子。玩家从 TCP 消息一步步推出来，观众直接用多播快照。

import { T, ACT, ACT_NAME, SEAT, PLAYING, CARD_NONE } from './proto.js';
import { cardText, describe } from './poker.js';
import { num } from './dom.js';
import { tidy } from './text.js';

export const STREET = ['翻牌前', '翻牌', '转牌', '河牌', '摊牌'];
export const streetName = (g) => (g.street === 4 && !g.shown ? '本手结束' : STREET[g.street] ?? '');

const blankSeat = (i) => ({
  seat: i, name: '', pid: 0, flags: 0, place: 0, stack: 0, bet: 0, dealt: false, folded: false, allin: false,
  cards: null, hand: '', note: '', noteKind: '', won: 0, shown: false,      // shown：底牌已经亮给全桌
});

export class Game {
  constructor() {
    this.id = 0; this.room = 0; this.name = ''; this.max = 0; this.owner = 0; this.state = 0;
    this.seats = [];
    this.me = -1;                          // 我的座位；观众是 -1
    this.hole = null;
    this.hand = 0; this.sb = 0; this.bb = 0; this.level = 0;
    this.button = -1; this.sbSeat = -1; this.bbSeat = -1;
    this.street = 0; this.board = []; this.pot = 0;
    this.toAct = -1; this.turn = null; this.deadline = 0; this.turnMs = 0;
    this.active = false;                   // 这一手还在打
    this.shown = false;                    // 这一手摊过牌
    this.ended = null;                     // 一手打完、下一手还没开：{ until, pause, canShow, over }
    this.chose = '';                       // 这一手我选了 'show' 还是 'hide'
    this.handsPerLevel = 8;
    this.logs = [];
    this.epoch = 0;
    this.last = '';
  }

  seat(i) { return this.seats.find((s) => s.seat === i); }
  nameOf(i) { return i === this.me ? '你' : this.seat(i)?.name ?? '?'; }
  get mine() { return this.seat(this.me); }
  // 桌上有机器人，而我是最后一个还在的真人：我走了这一桌就关闭
  get lastHuman() {
    const bot = (s) => !!(s.flags & SEAT.BOT);
    return this.seats.some(bot) && !this.seats.some((s) => !bot(s) && s.seat !== this.me && s.flags & SEAT.CONNECTED);
  }
  get aliveCount() { return this.seats.filter((s) => s.place <= 1).length; }      // 冠军是第 1 名，也算
  get myTurn() { return this.me >= 0 && this.toAct === this.me && !!this.turn; }
  // 现在能不能选亮牌：拿过牌、还没亮、没选过，而且来得及
  get canChoose() {
    const e = this.ended;
    return !!e && this.me >= 0 && !!(e.canShow >> this.me & 1) && !this.chose && !this.mine?.shown && e.until - Date.now() > 250;
  }

  log(kind, text) {
    this.logs.push({ kind, text, hand: this.hand, n: (this.logs.at(-1)?.n ?? 0) + 1 });
    if (this.logs.length > 240) this.logs.splice(0, 60);
  }

  // 一条 TCP 消息。at 是收到它的时刻，倒计时从那时算起
  apply(type, m, at, myId) {
    switch (type) {
      case T.TABLE_STATE: return this.#state(m, myId);
      case T.HAND_START: return this.#handStart(m);
      case T.HOLE_CARDS: this.hole = m.cards; if (this.mine) this.mine.cards = m.cards; return;
      case T.PLAYER_ACTION: return this.#action(m);
      case T.COMMUNITY_CARDS: return this.#board(m);
      case T.YOUR_TURN: return this.#turn(m, at);
      case T.SHOWDOWN: return this.#showdown(m);
      case T.POT_AWARD: return this.#pot(m);
      case T.HAND_END: return this.#handEnd(m, at);
      case T.SHOW_CARDS: return this.#showCards(m);
    }
  }

  #state(m, myId) {
    const started = this.state !== PLAYING && m.state === PLAYING;
    this.id = m.id; this.room = m.room; this.name = m.name; this.max = m.max; this.owner = m.owner; this.state = m.state;
    const old = new Map(this.seats.map((s) => [s.seat, s]));
    this.seats = m.seats.map((x) => {
      const s = m.state === PLAYING && !started ? old.get(x.seat) ?? blankSeat(x.seat) : blankSeat(x.seat);
      if (m.state === PLAYING && !started) this.#notice(s, x);
      Object.assign(s, { name: x.name, pid: x.pid, flags: x.flags, place: x.place, stack: x.stack });
      return s;
    });
    this.me = m.seats.find((x) => x.pid === myId)?.seat ?? -1;
    if (this.hole && this.mine) this.mine.cards = this.hole;
    if (started) { this.hole = null; this.logs = []; this.active = false; this.board = []; this.pot = 0; this.ended = null; }
  }

  #notice(s, x) {                          // 和上次比，值得说一声的变化
    const who = this.nameOf(s.seat);
    if (x.place > 1 && s.place === 0) this.log('out', `${who}出局，第 ${x.place} 名`);
    if ((s.flags & SEAT.CONNECTED) && !(x.flags & SEAT.CONNECTED)) this.log('net', `${who}离开了`);
    if (!(s.flags & SEAT.HB_LOST) && (x.flags & SEAT.HB_LOST)) this.log('net', `${who}的心跳中断，可能掉线`);
    if ((s.flags & SEAT.HB_LOST) && !(x.flags & SEAT.HB_LOST)) this.log('net', `${who}的心跳恢复`);
  }

  #handStart(m) {
    Object.assign(this, {
      hand: m.hand, sb: m.sb, bb: m.bb, level: m.level, button: m.button, sbSeat: m.sbSeat, bbSeat: m.bbSeat,
      street: 0, board: [], pot: 0, toAct: -1, turn: null, active: true, shown: false, hole: null, ended: null, chose: '',
    });
    for (const s of this.seats) {
      const alive = s.place === 0 && !!(s.flags & SEAT.ALIVE);
      Object.assign(s, { bet: 0, dealt: alive, folded: false, allin: false, cards: null, hand: '', note: '', noteKind: '', won: 0, shown: false });
    }
    this.log('hand', `第 ${m.hand} 手　盲注 ${m.sb}/${m.bb}`);
  }

  #action(m) {
    const s = this.seat(m.seat);
    if (!s) return;
    s.stack = m.stack; s.bet = m.bet;
    this.pot = m.pot;
    if (m.seat === this.toAct) { this.toAct = -1; this.turn = null; }
    const a = m.action;
    if (a === ACT.FOLD) s.folded = true;
    if (m.stack === 0 && a !== ACT.FOLD) s.allin = true;
    const to = a === ACT.BET || a === ACT.RAISE || a === ACT.ALLIN ? `到 ${num(m.bet)}` : m.amount > 0 ? ` ${num(m.amount)}` : '';
    s.note = ACT_NAME[a] + (a === ACT.CHECK || a === ACT.FOLD ? '' : to);
    s.noteKind = a === ACT.ALLIN || (s.allin && a !== ACT.FOLD) ? 'allin' : a === ACT.FOLD ? 'fold' : a === ACT.BET || a === ACT.RAISE ? 'raise' : 'calm';
    this.log(s.noteKind === 'allin' ? 'allin' : 'act', `${this.nameOf(m.seat)} ${s.note}${m.auto ? '（自动）' : ''}`);
  }

  #collect() {                             // 一轮结束，桌上的注收进底池
    for (const s of this.seats) {
      s.bet = 0;
      if (!s.folded && !s.allin) { s.note = ''; s.noteKind = ''; }
    }
  }

  #board(m) {
    this.#collect();
    this.street = m.street;
    this.board = m.cards;
    this.toAct = -1; this.turn = null;
    this.log('board', `${STREET[m.street] ?? ''}　${m.cards.map(cardText).join(' ')}`);
  }

  #turn(m, at) {
    this.toAct = m.seat;
    this.turn = m;
    this.turnMs = m.timeout * 1000;
    this.deadline = at + this.turnMs;
    this.pot = m.pot;
  }

  #showdown(m) {
    this.#collect();
    this.street = 4; this.toAct = -1; this.turn = null; this.shown = true;
    for (const x of m.shows) {
      const s = this.seat(x.seat), what = describe(x.cards, this.board) || x.hand;   // 服务器只说“一对”，这里说清是一对几
      if (s) { s.cards = x.cards; s.hand = what; s.shown = true; }
      this.log('show', `${this.nameOf(x.seat)} 摊牌 ${x.cards.map(cardText).join(' ')}　${what}`);
    }
    const me = this.mine;                  // 没赢就不用亮，但自己是什么牌自己要知道
    if (me && !me.shown && !me.folded && this.hole) me.hand = describe(this.hole, this.board);
  }

  // 有人自己亮了牌：没摊牌的、输了的、弃了的都可以
  #showCards(m) {
    const s = this.seat(m.seat), what = describe(m.cards, this.board) || m.hand;
    if (s) Object.assign(s, { cards: m.cards, hand: what, shown: true, note: '亮牌', noteKind: 'show' });
    if (m.seat === this.me) this.chose = 'show';
    this.log('show', `${this.nameOf(m.seat)} 亮牌 ${m.cards.map(cardText).join(' ')}　${what}`);
  }

  #handEnd(m, at) {
    this.street = 4; this.toAct = -1; this.turn = null; this.active = false;
    this.ended = { until: at + m.pause, pause: m.pause, canShow: m.canShow, over: !!m.over };
  }

  #pot(m) {
    const s = this.seat(m.seat);
    this.toAct = -1; this.turn = null; this.active = false;
    if (!s) return;
    s.stack += m.amount;
    if (m.kind === 1) {
      s.bet = Math.max(0, s.bet - m.amount);
      this.pot = Math.max(0, this.pot - m.amount);
      this.log('calm', `退还${this.nameOf(m.seat)}没人跟的 ${num(m.amount)}`);
      return;
    }
    this.#collect();
    s.won += m.amount;
    this.log('win', `${this.nameOf(m.seat)}赢得${m.index ? '边池' : '底池'} ${num(m.amount)}`);
  }

  // 一份多播快照：整桌的样子，丢了哪份都没关系
  snapshot(m, at) {
    const newHand = m.hand !== this.hand || m.epoch !== this.epoch;
    if (m.epoch !== this.epoch) { this.logs = []; this.seats = []; }
    const old = new Map(this.seats.map((s) => [s.seat, s]));
    const oldBoard = newHand ? 0 : this.board.length;
    if (newHand) this.logs.length && this.log('hand', `第 ${m.hand} 手　盲注 ${m.sb}/${m.bb}`);
    Object.assign(this, {
      epoch: m.epoch, id: m.id, room: m.room, name: m.name, hand: m.hand, sb: m.sb, bb: m.bb, pot: m.pot, street: m.street,
      button: m.button, board: m.board, state: PLAYING, active: m.street < 4, shown: !!m.shown,
    });
    if (m.toAct === 0xff) this.toAct = -1;
    else if (m.toAct !== this.toAct || newHand) { this.toAct = m.toAct; this.deadline = 0; this.turnAt = at; }
    this.seats = m.seats.map((x) => {
      const s = old.get(x.seat) ?? blankSeat(x.seat);
      const alive = !!(x.flags & SEAT.ALIVE), open = x.cards[0] !== CARD_NONE;
      const won = m.street === 4 && !newHand && x.stack > s.stack ? x.stack - s.stack : newHand ? 0 : s.won;
      Object.assign(s, {
        name: x.name, flags: x.flags, stack: x.stack, bet: x.bet, dealt: alive && m.hand > 0,
        folded: alive && m.hand > 0 && !(x.flags & SEAT.IN_HAND), allin: !!(x.flags & SEAT.ALLIN),
        cards: open ? x.cards : null, shown: open, hand: open ? describe(x.cards, m.board) : '', place: alive ? 0 : s.place || 99, won,
      });
      const self = open && !m.shown;       // 没摊牌却看得到牌：他自己亮的
      s.note = self ? '亮牌' : s.folded ? '弃牌' : s.allin && alive ? '全下' : '';
      s.noteKind = self ? 'show' : s.folded ? 'fold' : s.allin ? 'allin' : '';
      return s;
    });
    if (m.last && m.last !== this.last) {
      this.last = m.last;
      this.log(/赢得|夺冠/.test(m.last) ? 'win' : /全下/.test(m.last) ? 'allin' : /出局/.test(m.last) ? 'out' : m.board.length > oldBoard ? 'board' : 'act', tidy(m.last));
    }
  }
}
