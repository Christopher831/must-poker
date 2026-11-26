// text.js —— 把一行记录变成能放进页面的节点：红心方块染红，T 写成 10，大数加千分位
import { h, num } from './dom.js';

// 服务器写好的句子（牌谱、跑马灯、快照里的最近动作）：只动紧跟在这些词后面的数，不碰昵称里的数字
export const tidy = (s) => s.replace(/(到|跟注|赢得|小盲|大盲|跟的|奖池|奖金) (\d{4,})/g, (_, w, n) => `${w} ${num(+n)}`).replace(/T([♠♥♦♣])/g, '10$1');

// 房间号三位一组，中间是不换行的空格，念起来不容易错
export const roomText = (n) => String(n).replace(/(\d{3})(\d{3})/, '$1\u00a0$2');
// 从一段话里找房间号：邀请链接里的、单独的六位数、中间带空格的都认
export const findRoom = (t, s = t.normalize('NFKC')) => +(s.match(/join\/(\d{6})(?!\d)/) ?? s.match(/(?:^|\D)(\d{3}[ \u00a0]?\d{3})(?!\d)/) ?? [])[1]?.replace(/\D/g, '') || 0;

export function rich(s) {
  return s.split(/((?:10|[2-9JQKA])[♥♦])/).map((x, i) => (i % 2 ? h('span', { class: 'rs' }, x) : x)).filter((x) => x !== '');
}
