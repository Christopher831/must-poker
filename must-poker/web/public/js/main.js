// main.js —— 搭外壳、装页面

import { h, fill, fillIf, setText, num } from './dom.js';
import { brandMark, icon, lid, chipIcon } from './art.js';
import { st, act, link, subscribe, on, toast } from './store.js';
import { route, startRouter, sync, go } from './router.js';
import { mountToasts, ask, closeAsk, withTransition, endTransition } from './ui.js';
import { togglePackets, suspendPackets } from './packets.js';
import { roomText } from './text.js';
import login from './views/login.js';
import lobby from './views/lobby.js';
import room from './views/room.js';
import table from './views/play.js';
import watch from './views/watch.js';
import result from './views/result.js';
import rank from './views/rank.js';
import me from './views/me.js';
import help from './views/help.js';

const VIEWS = { login, lobby, room, table, watch, result, rank, me, help };
const TITLES = { login: '登录', lobby: '大厅', room: '等待室', table: '比赛', watch: '直播', result: '名次', rank: '排行榜', me: '我的', help: '怎么玩' };
const FULL = new Set(['table', 'watch']);     // 整页都是牌桌，不要外壳

const app = document.getElementById('app');
let view = null;

// ---- 断线提示 ----
const strip = h('div', { class: 'strip', role: 'alert', hidden: true });
document.body.prepend(strip);
function drawStrip() {
  const bad = st.ready && link.state !== 'open';
  const down = st.ready && link.state === 'open' && !st.pulse.up;
  strip.hidden = !bad && !down && !link.outdated;
  if (strip.hidden) return;
  if (link.outdated) {
    if (strip.dataset.old) return;
    strip.dataset.old = '1';
    fill(strip, h('span', {}, '网站更新了，这个页面还是旧的。'), h('button', { class: 'btn small', onclick: () => location.reload() }, '刷新'));
    return;
  }
  const left = Math.max(0, Math.ceil((link.retryAt - Date.now()) / 1000));
  const text = down ? '游戏服务器没有回应，正在等它恢复。' : link.state === 'waiting' ? `连接断了，${left} 秒后重试。` : '正在重新连接……';
  if (strip.firstChild?.textContent !== text)
    fill(strip, h('span', {}, text), bad && h('button', { class: 'btn small', onclick: () => link.retryNow() }, '现在重试'));
}

// ---- 顶栏、底栏 ----
const NAV = [['lobby', '大厅', 'hall'], ['rank', '排行榜', 'trophy'], ['me', '我的', 'user'], ['help', '怎么玩', 'help']];

function shell(name) {
  const main = h('main', { id: 'view', class: name === 'login' ? 'login' : 'page' });
  const links = (cls) => NAV.map(([n, t, i]) => h('a', { href: `#/${n}`, 'aria-current': n === name || (n === 'lobby' && name === 'room') ? 'page' : null, class: cls }, icon(i), t));
  const logged = !!st.me;
  const bar = name === 'login' ? null : h('header', { class: 'bar' }, h('div', {},
    h('a', { class: 'brand', href: logged ? '#/lobby' : '#/login' }, brandMark(), 'MUST Poker'),
    logged && h('nav', { class: 'nav', 'aria-label': '主导航' }, links()),
    h('div', { class: 'bar-right' },
      logged ? h('div', { class: 'who' }, h('b', { id: 'bar-name' }, st.me.name), h('span', { class: 'n' }, chipIcon(), h('span', { id: 'bar-chips' }), h('span', { class: 'hide-s' }, 'MOP'))) : h('a', { class: 'btn small', href: '#/login' }, '登录'),
      h('button', { class: 'lat hide-s', id: 'bar-lat', title: '浏览器到网关的往返时间，点开看抓包', onclick: togglePackets }),
      h('button', { class: 'btn iconbtn', title: '抓包（`）', 'aria-label': '打开抓包面板', onclick: togglePackets }, icon('packet')),
      logged && h('button', { class: 'btn iconbtn', title: '退出登录', 'aria-label': '退出登录', onclick: logout }, icon('out')))));
  const tabs = name === 'login' || !logged ? null : h('nav', { class: 'tabs', 'aria-label': '主导航' }, links());
  const foot = h('footer', { class: 'foot' }, '仅虚拟筹码，负责任博彩。学生课程项目，非学校官方网站。 ',
    name === 'login' && h('a', { href: '#/help' }, '怎么玩'));
  fill(app, bar, main, foot, name === 'lobby' && tickerBar(), tabs);
  return main;
}

function tickerBar() {
  const line = h('span', { 'aria-live': 'polite' });
  const t = h('aside', { class: 'ticker', 'aria-label': '跑马灯' }, h('div', {}, h('b', {}, '直播'), line));
  t.draw = () => {
    const last = st.ticker.at(-1);
    const text = last ? last.text : st.pulse.live.length ? `正在打的有 ${st.pulse.live.length} 桌，大厅里点“观看”就能看` : '现在没有比赛在打';
    if (line.textContent === text) return;
    line.textContent = text;
    line.className = 'in';
    void line.offsetWidth;
  };
  t.draw();
  return t;
}

async function logout() {
  const inRoom = !!st.game;
  if (await ask({ title: '退出登录？', text: inRoom ? '会同时离开你现在的桌子。' : '筹码和战绩都留在账号里，下次用同样的昵称和密码登录。', yes: '退出登录' })) act.logout();
}

function drawBar() {
  const c = document.getElementById('bar-chips');
  if (c && st.me) setText(c, num(st.me.chips));
  const l = document.getElementById('bar-lat');
  if (l) fillIf(l, link.state === 'open' ? `${link.rtt}` : 'off', () => [icon('wifi'), link.state !== 'open' ? '断开' : link.rtt === null ? '…' : `${link.rtt} ms`]);
  app.querySelector('.ticker')?.draw?.();
}

// ---- 换页 ----
startRouter((to, was) => {
  const opening = was?.name === 'room' && to.name === 'table';
  const swap = () => {
    const packets = suspendPackets();      // 抓包面板开着的话，换页后接着开
    view?.unmount?.();
    closeAsk();
    const root = FULL.has(to.name) ? fill(app, h('main', { id: 'view', class: `play ${opening ? 'opening' : ''}` })).firstChild : shell(to.name);
    view = VIEWS[to.name](root, to.arg);
    packets();
    drawBar();
    document.title = `${TITLES[to.name]} · MUST Poker`;
    scrollTo(0, 0);
    const h1 = root.querySelector('h1');
    if (was && h1) { h1.tabIndex = -1; h1.focus({ preventScroll: true }); }   // 读屏软件知道换页了
  };
  if (opening) withTransition(swap, () => document.querySelector('.play.opening')?.classList.remove('opening'));   // 开盖：罐盖变成台面的印花
  else { endTransition(); swap(); }
});

// ---- 离开比赛 / 离桌：按了后退、改了地址，或点了离开 ----
on('askleave', async ({ where, room }) => {
  if (where === 'room') {
    if (!(await ask({ title: room ? `离开这桌，去房间 ${roomText(room)}？` : '离开这张桌子？', text: '座位会空出来，别人可以坐。', yes: room ? '离开并加入' : '离开', no: '继续等' }))) return;
    act.leaveRoom();
    if (room) act.joinRoom(room);
    return;
  }
  const g = st.game;
  const out = g?.mine?.place > 0;
  const close = g?.lastHuman ? '桌上没有别的真人了，这一桌会关闭。' : '';
  if (await ask(out
    ? { title: '回大厅？', text: `你已经出局，名次已定，奖金在比赛结束后入账。${close}`, yes: '回大厅', no: '继续看' }
    : { title: '离开比赛？', text: `离开算认输：剩下的筹码作废，按现在的名次结算，不能再回来。${close}`, yes: '认输离开', no: '继续打', danger: true })) act.exitMatch();
});

// 凭房间号进一桌已经开打的：进不去，带他去看直播
on('watchroom', (id) => go('watch', id));

subscribe(() => {
  drawStrip();
  sync();
  drawBar();
  view?.update?.();
});
setInterval(drawStrip, 500);
on('net', drawBar);

addEventListener('keydown', (e) => {
  if (e.key === '`' && !e.target.closest('input, textarea') && !e.metaKey && !e.ctrlKey) { e.preventDefault(); togglePackets(); }
});

const oops = () => toast('页面出了点错，刷新一下试试', 'warn');
addEventListener('error', (e) => { if (e.error) oops(); });
addEventListener('unhandledrejection', oops);

fill(app, h('div', { class: 'splash' }, lid('大三巴'), h('p', {}, '正在连接服务器……')));
mountToasts();
link.start();
setTimeout(() => { if (!st.ready) { st.ready = true; sync(); drawStrip(); } }, 4000);   // 连不上也要让人看到登录页和原因
export { route, go };
