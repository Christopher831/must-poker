// router.js —— 地址栏 ↔ 页面。
//
// 该在哪一页由服务器状态说了算：登录没有、在不在桌上、比赛打完没有。
// 地址栏只是请求；guard() 把请求改成此刻真正能去的地方。所以刷新、后退、手改地址都不会走到死路。

import { st, act, emit, toast } from './store.js';
import { WAITING, PLAYING } from './proto.js';
import { roomText } from './text.js';

const PAGES = new Set(['login', 'lobby', 'room', 'table', 'result', 'watch', 'rank', 'me', 'help', 'join']);
const KEEP = new Set(['rank', 'me']);         // 没登录时想去这两页，登录后接着去；别的（房间、比赛、直播）都先进大厅
// 地址里的参数：#/watch/桌号，#/join/房间号；#/login/房间号 是“登录之后进这个房间”，登录页刷新也不会忘
const ARG = { watch: /^([1-9]|1[0-6])$/, join: /^[1-9]\d{5}$/, login: /^[1-9]\d{5}$/ };

export function parse(hash = location.hash) {
  const [name = '', arg = ''] = hash.replace(/^#\/?/, '').split('/');
  return { name: PAGES.has(name) ? name : '', arg: ARG[name]?.test(arg) ? +arg : 0 };
}

export const href = (name, arg) => `#/${name}${arg ? '/' + arg : ''}`;

let afterLogin = null;                       // 没登录时想去的地方，登录后接着去

const wantsRoom = (want) => (want.name === 'join' || want.name === 'login') && want.arg ? want.arg : 0;

// 返回此刻该显示的页面。want 是地址栏里的
export function guard(want) {
  const playing = st.game?.state === PLAYING, waiting = st.game?.state === WAITING;

  if (!st.me) {
    if (want.name === 'help') return want;
    if (want.name === 'join' || want.name === 'login') return { name: 'login', arg: want.arg };
    if (KEEP.has(want.name)) afterLogin = want;
    return { name: 'login', arg: 0 };
  }
  if (playing) return { name: 'table', arg: 0 };
  if (st.result) return want.name === 'help' ? want : { name: 'result', arg: 0 };
  if (waiting) {
    if (['rank', 'me', 'help'].includes(want.name)) return want;
    return { name: 'room', arg: 0 };
  }
  if (afterLogin) {
    const go = afterLogin;
    afterLogin = null;
    return guard(go);
  }
  if (wantsRoom(want)) { act.joinRoom(want.arg); return { name: 'lobby', arg: 0 }; }
  if (want.name === 'watch' && want.arg) return want;
  if (['lobby', 'rank', 'me', 'help'].includes(want.name)) return want;
  return { name: 'lobby', arg: 0 };
}

let current = null, render = null;

export const route = () => current;

// 用户主动走的（点链接、后退、改地址）才会问“要离开吗”；服务器状态变了引起的跳转不问
export function sync(byUser = false) {
  if (!st.ready || st.replaying) return;     // 还不知道自己是谁、或正在重放：先别动
  const want = parse();
  const to = guard(want);
  const was = current;

  const room = wantsRoom(want), seated = to.name === 'room' || to.name === 'table';
  if (byUser && was && want.name !== to.name && !(room && room === st.game?.room)) {      // 点的是自己这一桌的邀请：已经在了
    if (was.name === 'table' && to.name === 'table') emit('askleave', { where: 'table' });
    else if (was.name === 'room' && to.name === 'room') emit('askleave', { where: 'room', room });
    else if (was.name === 'result' && to.name === 'result') { act.dismissResult(); return; }
  } else if (!byUser && room && seated && room !== st.game.room)
    toast(`你还在${st.game.name}（房间 ${roomText(st.game.room)}），离开了才能去房间 ${roomText(room)}`, 'warn');
  const same = was && was.name === to.name && was.arg === to.arg;
  if (want.name !== to.name || want.arg !== to.arg || !location.hash) {
    // 大多数改地址用替换，不留下没用的历史。两种情况要新加一条：
    //   刚坐下 / 刚开打——这样按后退还在站内，能问一句“要离开吗”，而不是直接退出网站；
    //   按了后退但不该走——补回刚退掉的那一条。
    const entering = !byUser && was && (to.name === 'room' || to.name === 'table') && !['room', 'table', 'result'].includes(was.name);
    history[entering || (byUser && same) ? 'pushState' : 'replaceState'](null, '', href(to.name, to.arg));
  }
  if (!same) {
    current = to;
    render(to, was);
  }
}

export function go(name, arg) {
  const h = href(name, arg);
  if (location.hash === h) sync();
  else location.hash = h;
}

export function startRouter(f) {
  render = f;
  addEventListener('hashchange', () => sync(true));
}
