// poker.js —— 牌面文字和牌型判断（只用来给自己看的提示，胜负以服务器为准）

const RANKS = ['2', '3', '4', '5', '6', '7', '8', '9', '10', 'J', 'Q', 'K', 'A'];
export const SUIT_KEY = ['c', 'd', 'h', 's'];
export const SUIT_NAME = ['梅花', '方块', '红心', '黑桃'];
export const SUIT_CHAR = ['♣', '♦', '♥', '♠'];

export const rankOf = (c) => c % 13;
export const suitOf = (c) => Math.floor(c / 13);
export const rankText = (c) => RANKS[rankOf(c)];
export const isRed = (c) => suitOf(c) === 1 || suitOf(c) === 2;
export const valid = (c) => c < 52;
export const cardText = (c) => (valid(c) ? rankText(c) + SUIT_CHAR[suitOf(c)] : '??');
export const cardLabel = (c) => (valid(c) ? SUIT_NAME[suitOf(c)] + rankText(c) : '没翻开的牌');

export const HAND_NAME = ['高牌', '一对', '两对', '三条', '顺子', '同花', '葫芦', '四条', '同花顺'];

function straightHigh(mask) {              // mask 的第 r 位表示有点数 r；A 也当 1 用
  const m = (mask << 1) | ((mask >> 12) & 1);
  for (let hi = 13; hi >= 4; hi--) if (((m >> (hi - 4)) & 31) === 31) return hi - 1;
  return -1;
}

// 5～7 张牌能凑出的最大牌型：{ cat, ranks }，ranks 从大到小，比大小时逐个比
export function best(cards) {
  const n = new Array(13).fill(0), suits = [[], [], [], []];
  for (const c of cards) { n[rankOf(c)]++; suits[suitOf(c)].push(rankOf(c)); }
  const mask = n.reduce((m, k, r) => (k ? m | (1 << r) : m), 0);
  const flush = suits.find((s) => s.length >= 5);
  const by = (k) => n.map((x, r) => (x === k ? r : -1)).filter((r) => r >= 0).reverse();
  const four = by(4), three = by(3), two = by(2), all = n.map((x, r) => (x ? r : -1)).filter((r) => r >= 0).reverse();
  const rest = (skip, k) => all.filter((r) => !skip.includes(r)).slice(0, k);

  if (flush) {
    const hi = straightHigh(flush.reduce((m, r) => m | (1 << r), 0));
    if (hi >= 0) return { cat: 8, ranks: [hi] };
  }
  if (four.length) return { cat: 7, ranks: [four[0], ...rest([four[0]], 1)] };
  if (three.length && (three.length > 1 || two.length))
    return { cat: 6, ranks: [three[0], Math.max(three[1] ?? -1, two[0] ?? -1)] };
  if (flush) return { cat: 5, ranks: flush.sort((a, b) => b - a).slice(0, 5) };
  const st = straightHigh(mask);
  if (st >= 0) return { cat: 4, ranks: [st] };
  if (three.length) return { cat: 3, ranks: [three[0], ...rest([three[0]], 2)] };
  if (two.length > 1) return { cat: 2, ranks: [two[0], two[1], ...rest([two[0], two[1]], 1)] };
  if (two.length) return { cat: 1, ranks: [two[0], ...rest([two[0]], 3)] };
  return { cat: 0, ranks: all.slice(0, 5) };
}

// 给新手看的一句话：“两对 K 和 7”
export function describe(hole, board) {
  const cards = [...hole, ...board].filter(valid);
  if (cards.length < 2) return '';
  if (board.length < 3) return rankOf(hole[0]) === rankOf(hole[1]) ? `一对 ${rankText(hole[0])}` : '';
  const { cat, ranks: r } = best(cards);
  const t = (i) => RANKS[r[i]];
  switch (cat) {
    case 8: return r[0] === 12 ? '皇家同花顺' : `同花顺 到 ${t(0)}`;
    case 7: return `四条 ${t(0)}`;
    case 6: return `葫芦 ${t(0)} 带 ${t(1)}`;
    case 5: return `同花 ${t(0)} 大`;
    case 4: return `顺子 到 ${t(0)}`;
    case 3: return `三条 ${t(0)}`;
    case 2: return `两对 ${t(0)} 和 ${t(1)}`;
    case 1: return `一对 ${t(0)}`;
    default: return `高牌 ${t(0)}`;
  }
}

const cmp = (a, b) => {
  if (a.cat !== b.cat) return a.cat - b.cat;
  for (let i = 0; i < a.ranks.length; i++) if (a.ranks[i] !== b.ranks[i]) return a.ranks[i] - b.ranks[i];
  return 0;
};

// 是哪五张牌赢的（摊牌时描出来，新手一眼看懂）
export function bestFive(cards) {
  if (cards.length < 5) return [];
  let top = null, pick = [];
  const n = cards.length;
  for (let m = 0; m < 1 << n; m++) {
    const five = cards.filter((_, i) => (m >> i) & 1);
    if (five.length !== 5) continue;
    const v = best(five);
    if (!top || cmp(v, top) > 0) { top = v; pick = five; }
  }
  return pick;
}
