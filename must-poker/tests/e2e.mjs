// 集成测试：真浏览器 + 真服务器 + 真网关，走一遍所有页面和跳转。
// 用法：先 make，再 node tests/e2e.mjs [bin 目录，默认 bin] [用例名……]
// 默认用 Chrome；WEBKIT=1 换成 WebKit（Safari、iPhone 用的内核，只能在 macOS 上跑）
import { spawn } from 'node:child_process';
import { mkdtempSync, rmSync, readFileSync, openSync } from 'node:fs';
import { createConnection, createServer } from 'node:net';
import { tmpdir } from 'node:os';
import { join, dirname } from 'node:path';
import { fileURLToPath } from 'node:url';
const { Browser, sleep } = await import(process.env.WEBKIT ? './webkit.mjs' : './browser.mjs');

const ROOT = dirname(dirname(fileURLToPath(import.meta.url)));
const BIN = join(ROOT, process.argv[2] ?? 'bin');
const only = process.argv.slice(3);
let port = 31000;

class Site {
  constructor(opt = {}) {
    port += 40;
    this.gport = port; this.wport = port + 20;
    this.dir = mkdtempSync(join(tmpdir(), 'mustpoker-e2e-'));
    this.sargs = ['-p', this.gport, '-d', join(this.dir, 'data'), '-i', '127.0.0.1', '-b', '127.0.0.1', '-t', opt.turn ?? 60, '-w', opt.pause ?? 600].map(String);
    this.gargs = ['-l', this.wport, '-p', this.gport, '-w', join(ROOT, 'web/public'), '-i', '127.0.0.1', '-H', opt.hold ?? 60, '-A', opt.auto ?? 15].map(String);
    this.twist = false;                                        // 转发器把网关发来的协议版本号改掉
    this.pport = port + 21;                                    // 浏览器连的是转发器，它可以假装断线
    this.url = `http://127.0.0.1:${this.pport}`;
    this.lines = new Set();
    this.down = false;
    this.log = openSync(join(this.dir, 'log'), 'a');
  }
  async server() { this.s = await this.#up('server', this.sargs, '已启动：TCP'); }
  async gateway() { this.g = await this.#up('gateway', this.gargs, '网页在 http://'); }
  // 等它自己的日志里出现 sign；只看端口通不通的话，连上的可能是上次残留的旧进程
  async #up(name, args, sign) {
    const log = () => readFileSync(join(this.dir, 'log'), 'utf8'), seen = log().length;
    const p = spawn(join(BIN, name), args, { stdio: ['ignore', 'ignore', this.log] });
    for (let i = 0; i < 250 && p.exitCode === null && !p.signalCode; i++) { if (log().slice(seen).includes(sign)) return p; await sleep(20); }
    p.kill('SIGKILL');
    throw new Error('没起来（端口被占了？）：' + log());
  }
  async start() {
    await this.server(); await this.gateway();
    this.proxy = createServer((a) => {
      if (this.down) return a.destroy();
      const b = createConnection(this.wport, '127.0.0.1');
      for (const [x, y] of [[a, b], [b, a]]) {
        x.on('data', (d) => y.write(x === b && this.twist ? this.#twisted(d) : d));
        x.on('end', () => y.end());
        x.on('error', () => y.destroy());
        x.on('close', () => { y.destroy(); this.lines.delete(x); });
        this.lines.add(x);
      }
    });
    await new Promise((r) => this.proxy.listen(this.pport, '127.0.0.1', r));
    return this;
  }
  #twisted(d) {
    const c = Buffer.from(d), sign = Buffer.from('MUST\x02');
    for (let i = c.indexOf(sign); i >= 0; i = c.indexOf(sign, i + 5)) c[i + 4] = 3;
    return c;
  }
  // 换一组参数重新起（后写的盖住先写的）
  async retune({ server = [], gateway = [] }) {
    await this.stopProc(this.g); await this.stopProc(this.s);
    this.sargs.push(...server.map(String)); this.gargs.push(...gateway.map(String));
    await this.server(); await this.gateway();
  }
  cut() { this.down = true; for (const l of this.lines) l.destroy(); }
  mend() { this.down = false; }
  stopProc(p, sig = 'SIGTERM') { return new Promise((ok) => { if (!p || p.exitCode !== null || p.signalCode) return ok(); p.on('exit', ok); p.kill(sig); }); }
  async stop() { this.cut(); this.proxy.close(); await this.stopProc(this.g); await this.stopProc(this.s); rmSync(this.dir, { recursive: true, force: true }); }
}

let browser;
const PW = 'test-pass';

async function user(site, name, { ctx, size, login = true, hash = '' } = {}) {
  ctx ??= await browser.context();
  const p = await browser.page(ctx, size);
  p.ctx = ctx; p.name = name; p.site = site;
  (site.pages ??= []).push(p);
  await p.goto(`${site.url}/healthz`);                     // 从别的页面来的，后退才有地方去
  await p.goto(`${site.url}/${hash}`);
  if (login) await signIn(p, name);
  return p;
}
async function signIn(p, name, pw = PW) {
  await p.until(`location.hash.startsWith('#/login')`, '走到登录页');
  await p.fill('#nick', name);
  await p.fill('#pass', pw);
  await p.click('.login-form .btn.main');
}
const inLobby = async (site, name, o) => { const p = await user(site, name, o); await p.at('#/lobby'); return p; };
const ok = (c, what) => { if (!c) throw new Error('不成立：' + what); };
const roomId = (p) => p.eval(`+document.querySelector('.roomno').innerText.replace(/\\D/g, '')`);
const openCards = (p) => p.eval(`document.querySelectorAll('.seat:not(.mine) .card:not(.back)').length`);
const spy = (p) => p.eval(`Object.defineProperty(navigator, 'clipboard', { configurable: true, value: { writeText: async (t) => { window.copied = t; } } }) && 1`);
// 两个人里轮到的那个
async function actor(...people) {
  for (let i = 0; i < 300; i++) { for (const p of people) if (await p.has('.acts.on')) return p; await sleep(60); }
  throw new Error('一直没人轮到');
}

// 让几个人打下去，直到 done() 为真。style: 'call' 过牌 / 跟注；'allin' 全下
async function play(people, done, style = 'call', timeout = 60000) {
  const end = Date.now() + timeout;
  while (Date.now() < end) {
    if (await done()) return;
    for (const p of people) {
      if (!(await p.eval(`location.hash === '#/table' && !!document.querySelector('.acts.on')`))) continue;
      if (style === 'allin' && (await p.has('.presets'))) { await p.click('全下'); await p.key('r'); }
      else await p.key('c');
      await sleep(80);
    }
    await sleep(60);
  }
  throw new Error('打太久了');
}
async function duel(site, a = '甲', b = '乙', o = {}) {
  const p = await inLobby(site, a, o), q = await inLobby(site, b, o);
  await p.click('开一桌');
  await p.at('#/room');
  await q.eval(`location.hash = '#/join/${await roomId(p)}'`);
  await q.at('#/room');
  await p.sees(b);
  await p.click('开始比赛');
  for (const x of [p, q]) { await x.at('#/table'); await x.until(`!('vt' in document.documentElement.dataset) && !!document.querySelector('.stage')`, '开盖动画放完'); }
  return [p, q];
}

const tests = {
  async '登录：填错有提示，填对进大厅，密码错不让进'(site) {
    const p = await user(site, '', { login: false });
    await p.at('#/login');
    await p.click('进入大厅');
    await p.sees('填一个昵称');
    await p.fill('#nick', '有 空格'); await p.click('进入大厅'); await p.sees('不能有空格');
    await p.fill('#nick', '这个昵称实在是太长了吧'); await p.click('进入大厅'); await p.sees('太长');
    await p.fill('#nick', '小明'); await p.fill('#pass', 'abc'); await p.click('进入大厅'); await p.sees('至少 4 个字符');
    await p.fill('#pass', PW); await p.click('进入大厅'); await p.at('#/lobby');
    await p.sees('10,000');
    const q = await user(site, '', { login: false });
    await signIn(q, '小明', 'wrong-pass');
    await q.sees('密码不对');
    ok((await q.hash()) === '#/login', '还在登录页');
    ok(await q.eval(`document.activeElement.id === 'pass'`), '光标回到密码框');
    await q.fill('#nick', '小红'); await q.fill('#pass', PW); await q.key('Enter'); await q.at('#/lobby');
  },

  async '登录页：左边只有网站图标和名字，右边只有登录'(site) {
    await duel(site);                                        // 就算有比赛在打，登录页也不列出来
    const p = await user(site, '', { login: false });
    await p.at('#/login'); await sleep(2600);
    ok((await p.text('.login-art')).replace(/\s+/g, ' ').trim() === 'MUST Poker', '只有名字：' + (await p.text('.login-art')));
    ok(await p.eval(`document.querySelectorAll('.login-art svg').length === 1 && !!document.querySelector('.login-art .brandmark')`), '只有一个图标，是网站的图标');
    ok(!(await p.text()).includes('UDP'), '没有那两句介绍');
    const side = (await p.text('.login-side')).replace(/\s+/g, ' ').trim();
    ok(side === '登录 昵称 密码 第一次用新昵称登录，自动创建账户并使用该密码 进入大厅', '右边只有这些：' + side);
    ok(!(await p.has('.login a')), '没有看直播的链接');
  },

  async '没登录时手改地址：该拦的拦，登录后接着去'(site) {
    for (const [hash, after] of [['#/rank', '#/rank'], ['#/me', '#/me'], ['#/lobby', '#/lobby'], ['#/table', '#/lobby'], ['#/room', '#/lobby'], ['#/result', '#/lobby'], ['#/nonsense', '#/lobby'], ['#/watch/99', '#/lobby'], ['#/watch/1', '#/lobby']]) {
      const p = await user(site, 'u' + hash.length + hash.slice(2, 5), { hash });
      await p.at(after);
      await p.close();
    }
    const p = await user(site, '', { login: false, hash: '#/help' });
    await p.sees('一场比赛');
    await p.click('登录'); await p.at('#/login');
  },

  async '前进、后退、刷新：每一页都回得来，不会回到登录页'(site) {
    const p = await inLobby(site, '小明');
    for (const [t, h] of [['排行榜', '#/rank'], ['我的', '#/me'], ['怎么玩', '#/help'], ['大厅', '#/lobby']]) { await p.click(t); await p.at(h); }
    await p.back(); await p.at('#/help');
    await p.back(); await p.at('#/me');
    await p.reload(); await p.at('#/me'); await p.sees('参赛');
    await p.forward(); await p.at('#/help');
    for (const h of ['#/me', '#/rank', '#/lobby']) { await p.back(); await p.at(h); }
    await p.eval(`location.hash = '#/login'`); await p.at('#/lobby');
    await p.eval(`location.hash = '#/table'`); await p.at('#/lobby');
    await p.eval(`location.hash = '#/xyz/<b>'`); await p.at('#/lobby');
    await p.eval(`location.hash = '#/rank'`); await p.sees('小明', 8000, '.table');
  },

  async '等待室：刷新还在；后退会先问；逛别的页面能回来；开打时自动进牌桌'(site) {
    const p = await inLobby(site, '房主'), q = await inLobby(site, '客人');
    await p.click('开一桌'); await p.at('#/room');
    const no = await roomId(p);
    await p.reload(); await p.at('#/room'); await p.sees('1 / 6 人');
    ok((await roomId(p)) === no, '刷新后房间号不变');
    await q.sees('等人'); await q.click('加入'); await q.at('#/room');
    await p.sees('客人');
    await p.back(); await p.sees('离开这张桌子'); await p.click('继续等'); await p.at('#/room');
    await p.back(); await p.sees('离开这张桌子'); await p.key('Escape'); await sleep(200); await p.at('#/room');
    await q.click('排行榜'); await q.at('#/rank');
    await q.click('大厅'); await q.at('#/room');
    ok(!(await q.has('dialog[open]')), '从别的页面回来不该问要不要离开');
    await q.click('排行榜'); await q.at('#/rank');
    await p.click('开始比赛'); await p.at('#/table');
    await q.at('#/table');                                   // 在排行榜上也被带进牌桌
  },

  async '等待室：确认离开后回大厅，座位空出来；房主走了换人'(site) {
    const p = await inLobby(site, '房主'), q = await inLobby(site, '客人');
    await p.click('开一桌'); await p.at('#/room');
    await q.sees('等人'); await q.click('加入'); await q.at('#/room');
    await q.sees('等房主');
    await p.back(); await p.click('离开'); await p.at('#/lobby');
    await q.sees('房主，你');
    ok(await q.eval(`[...document.querySelectorAll('button')].some((b) => b.innerText === '开始比赛' && b.disabled)`), '一个人不能开始');
    await q.click('离开'); await q.click('离开'); await q.at('#/lobby');
    await p.sees('还没有人开桌');
  },

  async '邀请链接：没登录的人登录后直接坐下；桌子满了、没了有提示'(site) {
    const p = await inLobby(site, '房主');
    await p.click('2');
    await p.click('开一桌'); await p.at('#/room');
    const id = await roomId(p);
    const q = await user(site, '客人', { hash: `#/join/${id}` });
    await q.at('#/room');
    await p.sees('客人');
    const r = await user(site, '来晚了', { hash: `#/join/${id}` });
    await r.at('#/lobby'); await r.sees('坐满了');
    const s = await user(site, '走错了', { hash: `#/join/${id ^ 1}` });
    await s.at('#/lobby'); await s.sees('没有这个房间');
    for (const bad of ['9', '012345', '1234567', 'abc', '']) {       // 不像房间号的：当没有
      const t = await user(site, 'x' + bad, { hash: `#/join/${bad}` });
      await t.at('#/lobby'); await t.close();
    }
  },

  async '邀请链接：登录页说明要去哪，刷新也不忘；已经坐在别桌先问一句；点自己这桌的不问'(site) {
    const p = await inLobby(site, '房主'), q = await inLobby(site, '另一桌');
    await p.click('开一桌'); await p.at('#/room');
    await q.click('开一桌'); await q.at('#/room');
    const a = await roomId(p), b = await roomId(q);
    ok(a !== b && a >= 100000 && a <= 999999 && b >= 100000 && b <= 999999, `两个不同的六位数 ${a} ${b}`);
    const r = await user(site, '', { login: false, hash: `#/join/${a}` });
    await r.at(`#/login/${a}`); await r.sees('登录后就进房间');
    await r.reload(); await r.at(`#/login/${a}`); await r.sees('登录并进入房间');
    await signIn(r, '客人'); await r.at('#/room');
    ok((await roomId(r)) === a, '进的是房主那桌');
    await r.eval(`location.hash = '#/join/${a}'`); await sleep(250);
    await r.at('#/room'); ok(!(await r.has('dialog[open]')), '自己这桌的链接不问');
    await r.eval(`location.hash = '#/join/${b}'`); await r.sees('去房间');
    await r.click('继续等'); await r.at('#/room'); ok((await roomId(r)) === a, '没走');
    await r.eval(`location.hash = '#/join/${b}'`); await r.click('离开并加入');
    await r.until(`document.querySelector('.roomno')?.innerText.replace(/\\D/g, '') === '${b}'`, '换到另一桌');
    await q.sees('客人'); await p.sees('1 / 6 人');
    const s = await user(site, '', { login: false, hash: `#/join/${a}` });      // 同一个账号在新标签页点了别桌的邀请
    await signIn(s, '客人'); await s.at('#/room'); await s.sees('离开了才能去');
    ok((await roomId(s)) === b, '还在原来那桌');
  },

  async '房间号：等待室里有，能复制；大厅里填号坐下，抄错有说明，整段邀请也能粘贴'(site) {
    const p = await inLobby(site, '房主'), q = await inLobby(site, '客人');
    await p.click('2');
    await p.click('开一桌'); await p.at('#/room');
    const a = await roomId(p);
    await spy(p);
    await p.click('复制房间号'); await p.sees('房间号已复制');
    ok((await p.eval('window.copied')) === String(a), '复制出来是六位数字');
    await p.click('复制邀请'); await p.sees('邀请已复制');
    const text = await p.eval('window.copied');
    ok(text.includes(`#/join/${a}`) && text.includes('房间号'), '邀请：' + text);
    await q.sees(String(a).slice(0, 3), 6000, '.rows');                        // 列表里也写着
    await q.fill('#roomno', '12345'); await q.key('Enter');
    await q.sees('6 位数字', 3000, '.roomjoin .err');
    ok(await q.eval(`document.activeElement.id === 'roomno' && document.activeElement.ariaInvalid === 'true'`), '光标回到输入框');
    await q.fill('#roomno', String(a ^ 1)); await q.click('.roomjoin .btn');
    await q.sees('没有这个房间', 4000, '.roomjoin .err');
    ok(!(await q.text('.toasts')).includes('没有这个房间'), '不用再弹提示条');
    await q.eval(`(() => { const d = new DataTransfer(); d.setData('text/plain', ${JSON.stringify(text)}); document.getElementById('roomno').dispatchEvent(new ClipboardEvent('paste', { clipboardData: d, bubbles: true, cancelable: true })); })()`);
    ok((await q.eval(`document.getElementById('roomno').value.replace(/\\D/g, '')`)) === String(a), '从邀请里找出号码');
    await q.click('.roomjoin .btn'); await q.at('#/room');
    await p.sees('客人');
    const r = await inLobby(site, '第三人');
    await r.fill('#roomno', String(a)); await r.key('Enter'); await r.sees('坐满了', 4000, '.roomjoin .err');
    ok(p.errors.length + q.errors.length + r.errors.length === 0, '没有脚本错误');
  },

  async '房间号：已经开打的进不去，带去看直播；散桌之后就没有了'(site) {
    const [p, q] = await duel(site);
    const room = await p.eval(`import('/js/store.js').then(({ st }) => st.game.room)`);
    await p.sees(String(room).slice(3), 4000, '.print.l');                      // 台面上印着
    const r = await inLobby(site, '来晚了');
    await r.fill('#roomno', String(room)); await r.key('Enter');
    await r.until(`location.hash.startsWith('#/watch/')`, '去看直播'); await r.sees('已经开打');
    await r.until(`document.querySelectorAll('.seat').length === 2`, '看到两个座位');
    await r.sees(String(room).slice(3), 4000, '.print.l');
    const s = await user(site, '也晚了', { hash: `#/join/${room}` });
    await s.until(`location.hash.startsWith('#/watch/')`, '去看直播');
    await p.click('离开比赛'); await p.click('认输离开'); await p.at('#/lobby', 10000);
    await q.at('#/result', 15000);
    await p.fill('#roomno', String(room)); await p.key('Enter'); await p.sees('没有这个房间', 5000, '.roomjoin .err');
  },

  async '一键和机器人打：自动叫人、自动开打，能打完'(site) {
    const p = await inLobby(site, '小明');
    await p.click('马上和机器人打一局');
    await p.at('#/table', 15000);
    await p.until(`document.querySelectorAll('.seat').length === 4`, '四个座位');
    await p.until(`document.querySelectorAll('.seat.mine .card:not(.back)').length === 2`, '看到自己的两张牌');
    ok((await p.eval(`document.querySelectorAll('.seat:not(.mine) .card:not(.back)').length`)) === 0, '别人的牌是扣着的');
    await play([p], async () => (await p.text('.loglist')).includes('第 2 手') || (await p.hash()) !== '#/table' || (await p.has('.outbox')), 'allin', 90000);
  },

  async '机器人：房主能加能移，别人看不到这些按钮'(site) {
    const p = await inLobby(site, '房主'), q = await inLobby(site, '客人');
    await p.click('开一桌'); await p.at('#/room');
    await q.sees('等人'); await q.click('加入'); await q.at('#/room');
    ok(!(await q.text()).includes('稳健的'), '客人没有加机器人的按钮');
    await p.click('稳健的');
    await p.until(`document.querySelectorAll('.seatcell:not(.empty)').length === 3`, '三个人');
    await p.click('移走机器人');
    await p.until(`document.querySelectorAll('.seatcell:not(.empty)').length === 2`, '两个人');
  },

  async '打牌：按钮、快捷键、滑杆、记录都对'(site) {
    const [p, q] = await duel(site);
    await p.until(`!!document.querySelector('.acts.on') || ${'true'}`, '');
    const act = async () => ((await p.has('.acts.on')) ? p : (await q.has('.acts.on')) ? q : null);
    let who = null;
    for (let i = 0; i < 60 && !(who = await act()); i++) await sleep(100);
    ok(who, '有人轮到');
    const other = who === p ? q : p;
    ok(!(await other.has('.acts.on')), '没轮到的人没有按钮');
    ok((await who.eval('document.title')).startsWith('轮到你了'), '标题提醒');
    await who.click('满池');                                  // 底池 30，跟 10，再加 40：到 60
    const half = +(await who.eval(`document.querySelector('.sliderow .input').value`));
    ok(half === 60, '满池数额 ' + half);
    await who.key('ArrowUp');
    ok(+(await who.eval(`document.querySelector('.sliderow .input').value`)) === half + 20, '方向键加一个大盲');
    await who.eval(`(() => { const e = document.querySelector('.sliderow .input'); e.value = 99999; e.dispatchEvent(new Event('input', { bubbles: true })); })()`);
    await who.sees('全下', 3000, '.btn.go');
    await who.eval(`(() => { const e = document.querySelector('.sliderow .input'); e.value = 1; e.dispatchEvent(new Event('input', { bubbles: true })); })()`);
    ok(+(await who.eval(`document.querySelector('.btn.go small').innerText.replace(',', '')`)) === 40, '填太小自动抬到最小');
    await who.click('最小');
    await who.key('r');
    await other.sees('加注到 40', 5000, '.loglist');
    ok(!(await who.has('.acts.on')), '出手之后按钮收起');
    await other.until(`!!document.querySelector('.acts.on')`, '换人');
    await other.click('跟注');
    await who.until(`document.querySelectorAll('.board .card').length === 3`, '翻牌三张');
    const [a, b] = [await p.eval(`[...document.querySelectorAll('.board .card')].map((c) => c.ariaLabel).join()`), await q.eval(`[...document.querySelectorAll('.board .card')].map((c) => c.ariaLabel).join()`)];
    ok(a === b, '两个人看到的公共牌一样');
    for (let i = 0; i < 40 && !(who = await act()); i++) await sleep(100);
    await who.key('f');
    await who.sees('可以免费过牌');
    ok(await who.has('.acts.on'), '能过牌时按 F 不会弃');
    await who.key('c');
    await sleep(200);
    ok((await p.errors).length + q.errors.length === 0, '没有脚本错误');
  },

  async '比赛中刷新：牌、注、按钮原样回来，对手没受影响'(site) {
    const [p, q] = await duel(site);
    for (let i = 0; i < 60 && !(await p.has('.acts.on')) && !(await q.has('.acts.on')); i++) await sleep(100);
    const who = (await p.has('.acts.on')) ? p : q, other = who === p ? q : p;
    const snap = `JSON.stringify([[...document.querySelectorAll('.seat.mine .card')].map((c) => c.ariaLabel), [...document.querySelectorAll('.plate .money')].map((x) => x.innerText), document.querySelector('.potline .n').innerText, [...document.querySelectorAll('.bet:not([hidden])')].map((x) => x.innerText)])`;
    const before = await who.eval(snap), sec = +(await who.text('.sec'));
    await sleep(1500);
    await who.reload();
    await who.until(`!!document.querySelector('.acts.on')`, '按钮回来');
    await sleep(300);
    ok((await who.eval(snap)) === before, '刷新前后一样');
    const now = +(await who.text('.sec'));
    ok(now < sec && now > sec - 8, `倒计时接着走（${sec} → ${now}）`);
    ok(!(await other.text('.loglist')).includes('心跳'), '对手没看到异常');
    for (let i = 0; i < 5; i++) await who.reload();
    await who.until(`!!document.querySelector('.acts.on')`, '连刷五次也行');
    await who.key('c');
    await other.until(`!!document.querySelector('.acts.on')`, '接着打');
  },

  async '比赛中后退、改地址：先问，不答应就不走；逛不到别的页'(site) {
    const [p] = await duel(site);
    for (const h of ['#/lobby', '#/rank', '#/help', '#/watch/1', '#/login', '']) {
      await p.eval(`location.hash = '${h}'`);
      await p.at('#/table');
      await p.sees('离开比赛');
      await p.click('继续打');
      await sleep(80);
    }
    await p.back(); await sleep(200); await p.at('#/table');
    if (await p.has('dialog[open]')) await p.click('继续打');
    ok(await p.has('.stage'), '牌桌还在');
  },

  async '比赛中认输离开：几秒内回大厅，扣了报名费，能马上再开一桌；对手夺冠'(site) {
    const [p, q] = await duel(site);
    await p.click('离开比赛');
    await p.click('认输离开');
    await p.at('#/lobby', 10000);
    await p.sees('9,000'); await p.sees('第 2 名', 5000, '.chatlog');      // 那桌打完了，大厅里说一声
    await p.click('开一桌'); await p.at('#/room', 8000);
    await q.at('#/result', 15000); await q.sees('你夺冠了'); await q.sees('2,000');
    await p.reload(); await p.at('#/room');
  },

  async '打完：名次页刷新还在，回大厅之后后退不会再回来'(site) {
    const [p, q] = await duel(site);
    await play([p, q], async () => (await p.hash()) === '#/result' && (await q.hash()) === '#/result', 'allin');
    const champ = (await p.text()).includes('你夺冠了') ? p : q, loser = champ === p ? q : p;
    await loser.sees('你是第 2 名');
    const table = await champ.eval(`document.querySelector('.result .lid textPath').textContent`);
    for (let i = 0; i < 2; i++) { await champ.reload(); await champ.at('#/result'); await champ.sees('你夺冠了'); await sleep(300); }
    ok((await champ.eval(`document.querySelector('.result .lid textPath').textContent`)) === table && table.includes('大三巴'), '刷新后还知道是哪一桌：' + table);
    await champ.click('回大厅'); await champ.at('#/lobby'); await champ.sees('11,000');
    await champ.back(); await sleep(250);
    ok((await champ.hash()) !== '#/result', '后退不会回到名次页：' + (await champ.hash()));
    await champ.reload(); await sleep(400);
    ok((await champ.hash()) !== '#/result' && (await champ.hash()) !== '#/login', '刷新也不会');
    await loser.back(); await loser.at('#/lobby');            // 在名次页按后退 = 回大厅
    await loser.sees('9,000');
    await loser.click('我的'); await loser.sees('1 场'); await loser.sees('最近一场的牌谱');
    await loser.eval(`document.querySelector('.hands summary').click()`); await loser.sees('盲注', 3000, '.hands');
  },

  async '亮牌：默认谁都看不到；点了才亮给对手和观众；都选好了就开下一手，重新回到默认'(site) {
    await site.retune({ server: ['-w', 9000] });
    const [p, q] = await duel(site);
    const w = await inLobby(site, '观众');
    await w.eval(`location.hash = '#/watch/1'`);
    await w.until(`document.querySelectorAll('.seat').length === 2`, '观众看到两个座位');
    const who = await actor(p, q), other = who === p ? q : p;
    const mine = await who.eval(`[...document.querySelectorAll('.seat.mine .card')].map((c) => c.ariaLabel).join()`);
    await who.key('f');
    await who.sees('弃掉的牌，要亮吗', 5000, '.acts'); await other.sees('没人跟，要亮牌吗', 5000, '.acts');
    ok((await who.eval(`[...document.querySelectorAll('.seat.mine .card')].map((c) => c.ariaLabel).join()`)) === mine, '弃了的牌自己还看得到');
    for (const x of [who, other]) ok((await openCards(x)) === 0, '默认谁都看不到');
    ok((await w.eval(`document.querySelectorAll('.seat .card:not(.back)').length`)) === 0, '观众也看不到');
    await who.click('亮牌');
    await other.until(`document.querySelectorAll('.seat:not(.mine) .card:not(.back)').length === 2`, '对手看到了');
    ok((await other.eval(`[...document.querySelectorAll('.seat:not(.mine) .card')].map((c) => c.ariaLabel).join()`)) === mine, '亮的就是那两张');
    ok(await other.eval(`getComputedStyle(document.querySelector('.seat:not(.mine) .seat-cards')).opacity === '1'`), '弃了牌的人亮出来也看得见');
    await w.until(`document.querySelectorAll('.seat .card:not(.back)').length === 2`, '观众也看到了');
    await other.sees('亮牌', 3000, '.loglist');
    ok((await openCards(who)) === 0, '没亮的还是看不到');
    await who.sees('底牌亮给全桌看了', 3000, '.acts');
    const t0 = Date.now();
    await other.click('不亮'); await other.sees('没有亮牌', 3000, '.acts');
    await other.sees('第 2 手', 9000, '.loglist');
    ok(Date.now() - t0 < 7500, '都选好了就不用等满：' + (Date.now() - t0));
    await other.until(`document.querySelectorAll('.seat:not(.mine) .card.back').length === 2`, '下一手又扣着');
    ok(p.errors.length + q.errors.length + w.errors.length === 0, '没有脚本错误');
  },

  async '亮牌：摊牌只有赢家亮；输的人自己选，刷新之后还能选，到点不选就是不亮'(site) {
    await site.retune({ server: ['-w', 8000] });
    const [p, q] = await duel(site);
    for (let hand = 1, seen = 0; seen < 2 && hand < 8; hand++) {
      for (;;) {                                             // 一路过牌跟注到摊牌
        for (const x of [p, q]) if (await x.has('.acts.on')) { await x.key('c'); await sleep(80); }
        if ((await p.text('.loglist')).split('摊牌 ').length > hand) break;
        await sleep(60);
      }
      await sleep(2600);                                     // 摊牌、分池放完
      const lose = (await p.has('.showbox')) ? p : (await q.has('.showbox')) ? q : null;
      if (!lose) { await p.sees(`第 ${hand + 1} 手`, 20000, '.loglist'); continue; }      // 平分，两人都亮了
      const win = lose === p ? q : p;
      await lose.sees('这手没赢', 3000, '.acts'); await win.sees('按规则亮了底牌', 3000, '.acts');
      ok((await openCards(lose)) === 2 && (await openCards(win)) === 0, '赢家的牌亮着，输家的扣着');
      if (!seen++) {
        const sec = +(await lose.text('.showask .sec'));
        await sleep(1100);
        await lose.reload(); await lose.until(`!!document.querySelector('.showbox')`, '刷新后还能选');
        ok(+(await lose.text('.showask .sec')) < sec, '倒计时接着走');
        await lose.key('s');
        await win.until(`document.querySelectorAll('.seat:not(.mine) .card:not(.back)').length === 2`, '亮了');
      } else {
        await lose.until(`!document.querySelector('.showbox')`, '到点收起来', 20000);
        ok((await openCards(win)) === 0, '不选就是不亮');
      }
      await p.sees(`第 ${hand + 1} 手`, 20000, '.loglist');
    }
    ok(!(await p.text('.toasts')).includes('不能'), '没有报错');
  },

  async '亮牌：最后一手也能亮，亮完才出名次'(site) {
    await site.retune({ server: ['-w', 6000] });
    const [p, q] = await duel(site);
    const over = (x) => x.eval(`import('/js/store.js').then(({ st }) => !!st.game?.ended?.over)`);
    await play([p, q], async () => { for (const x of [p, q]) if ((await x.has('.showbox')) && !(await over(x))) await x.key('n'); return (await over(p)) && (await over(q)); }, 'allin', 120000);
    const lose = (await p.text('.acts')).includes('出局') ? p : q, win = lose === p ? q : p;
    await win.sees('你夺冠了', 3000, '.acts'); await win.sees('马上出名次', 3000, '.acts');
    ok((await win.text('.play-head')).includes('还剩 1 人'), '还剩一人');
    await lose.click('亮牌');
    await win.until(`document.querySelectorAll('.seat:not(.mine) .card:not(.back)').length === 2`, '赢家看到输家的牌');
    await win.at('#/result', 9000); await win.sees('你夺冠了'); await lose.at('#/result'); await lose.sees('你是第 2 名');
  },

  async '亮牌的按钮在各种屏幕上都露着、点得到'(site) {
    await site.retune({ server: ['-w', 60000, '-t', 200] });
    const p = await inLobby(site, '甲'), q = await inLobby(site, '乙');
    await p.click('开一桌'); await p.at('#/room');
    await q.eval(`location.hash = '#/join/' + ${await roomId(p)}`); await q.at('#/room');
    await p.sees('乙'); await p.click('开始比赛'); await p.at('#/table'); await q.at('#/table');
    const who = await actor(p, q);
    await who.key('f'); await who.sees('要亮吗', 8000, '.acts');
    for (const s of [[360, 640, true], [390, 844, true], [768, 1024, true], [844, 390, true], [667, 375, true], [1024, 768], [1440, 900]]) {
      await who.size(...s); await sleep(280);
      const bad = await who.eval(`(() => { const out = []; if (document.documentElement.scrollWidth > innerWidth + 1) out.push('横向滚动');
        for (const e of document.querySelectorAll('.showbox button')) { const r = e.getBoundingClientRect(), t = document.elementFromPoint(r.x + r.width / 2, r.y + r.height / 2); if (r.left < 0 || r.right > innerWidth || r.top < 0 || r.bottom > innerHeight || !(t === e || e.contains(t))) out.push(e.innerText); }
        return out.join(); })()`);
      ok(bad === '', `${s}：${bad}`);
    }
    await who.size(390, 844, true); await sleep(250); await who.click('亮牌'); await who.sees('底牌亮给全桌看了', 4000, '.acts');
    const other = who === p ? q : p;                         // 时间到了：下一手还没开，按钮也要收起来
    await other.eval(`import('/js/store.js').then(({ st }) => { st.game.ended.until = Date.now(); })`);
    await other.until(`!document.querySelector('.showbox')`, '到点收起来', 2000);
    ok(await other.eval(`import('/js/store.js').then(({ st }) => !!st.game.ended)`), '下一手还没开');
  },

  async '机器人桌：真人点了离开就当场关；刷新、断网一会儿不关；关掉页面久了才关，回来有说明'(site) {
    await site.retune({ gateway: ['-L', 4] });
    const p = await inLobby(site, '小明'), w = await inLobby(site, '路人');
    await p.click('马上和机器人打一局'); await p.at('#/table', 15000);
    await w.sees('比赛中', 6000, '.rows');
    for (let i = 0; i < 3; i++) { await p.reload(); await p.at('#/table'); }
    site.cut(); await sleep(1200); site.mend();
    await p.until(`document.querySelector('.strip').hidden`, '连回来', 15000); await p.at('#/table');
    await w.at('#/lobby'); await w.sees('比赛中', 6000, '.rows');
    await p.click('离开比赛'); await p.click('认输离开'); await p.at('#/lobby', 10000);
    await w.sees('还没有人开桌', 6000); await p.sees('还没有人开桌', 6000);
    ok(!(await w.text('.ticker')).includes('夺得'), '没有人夺冠');
    await p.click('马上和机器人打一局'); await p.at('#/table', 15000);
    await w.sees('比赛中', 6000, '.rows');
    await p.goto(`${site.url}/healthz`);                      // 去了别的网页
    await w.sees('还没有人开桌', 15000); await w.sees('真人都离开了', 5000, '.ticker');
    await p.goto(site.url + '/'); await p.at('#/result', 8000); await p.sees('牌局已关闭'); await p.sees('按离开时的名次');
    await p.click('回大厅'); await p.at('#/lobby');
  },

  async '机器人桌：还有一个真人在就接着打'(site) {
    await site.retune({ gateway: ['-L', 1] });
    const p = await inLobby(site, '甲'), q = await inLobby(site, '乙');
    await p.click('开一桌'); await p.at('#/room');
    await q.eval(`location.hash = '#/join/' + ${await roomId(p)}`); await q.at('#/room'); await p.sees('乙');
    await p.click('稳健的'); await p.until(`document.querySelectorAll('.seatcell:not(.empty)').length === 3`, '三个人');
    await p.click('开始比赛'); await p.at('#/table'); await q.at('#/table');
    await p.goto(`${site.url}/healthz`); await sleep(2500);
    await q.at('#/table'); ok(await q.has('.stage'), '乙还在打');
    await p.goto(site.url + '/'); await p.at('#/table', 8000);       // 甲回来了
    await q.click('离开比赛'); await q.click('认输离开'); await q.at('#/lobby', 10000);
    await sleep(800); await p.at('#/table'); await q.sees('比赛中', 5000, '.rows');
    await p.sees('乙离开了', 8000, '.loglist');
    await p.click('离开比赛'); await p.sees('这一桌会关闭', 3000, 'dialog'); await p.click('认输离开'); await p.at('#/lobby', 10000); await p.sees('还没有人开桌', 6000);
  },

  async '网站更新了（协议版本变了）：旧页面自己刷新一次，不会刷个没完'(site) {
    const p = await inLobby(site, '小明');
    const born = () => p.eval('performance.timeOrigin');
    const first = await born();
    site.twist = true; site.cut(); site.mend();
    await p.until(`performance.timeOrigin > ${first}`, '自己刷新了', 15000);
    await p.sees('网站更新了', 9000, '.strip');
    const second = await born();
    await sleep(3000);
    ok((await born()) === second, '没有接着刷');
    site.twist = false;
    await p.click('刷新'); await p.until(`performance.timeOrigin > ${second}`, '手动刷新'); await p.at('#/lobby', 10000);
  },

  async '出局之后：能留下看完，也能先回大厅'(site) {
    const a = await inLobby(site, '甲'), b = await inLobby(site, '乙'), c = await inLobby(site, '丙');
    await a.click('开一桌'); await a.at('#/room');
    for (const x of [b, c]) { await x.sees('等人'); await x.click('加入'); await x.at('#/room'); }
    await a.sees('丙'); await a.click('开始比赛');
    for (const x of [a, b, c]) await x.at('#/table');
    // 甲、乙全下，丙弃牌：至少一人出局（平分就再来）
    let out = null;
    const end = Date.now() + 60000;
    while (!out && Date.now() < end) {
      for (const x of [a, b, c]) if (await x.has('.acts.on')) {
        if (x === c) { if (await x.has('.btn.fold')) await x.key('f'); else await x.key('c'); }
        else if (await x.has('.presets')) { await x.click('全下'); await x.key('r'); } else await x.key('c');
        await sleep(80);
      }
      for (const x of [a, b]) if (await x.has('.outbox')) out = x;
      await sleep(60);
    }
    ok(out, '有人出局');
    await out.sees('你出局了，第 3 名');
    await out.reload(); await out.sees('你出局了，第 3 名');
    await out.back(); await out.sees('名次已定'); await out.click('继续看');
    await out.click('回大厅'); await out.at('#/lobby', 10000);
    await out.sees('比赛中');
  },

  async '看直播：没登录的地址进不去，登录后先到大厅；从大厅进去能看、能发弹幕；打完有提示'(site) {
    const [p, q] = await duel(site);
    const w = await user(site, '', { login: false, hash: '#/watch/1' });
    await w.at('#/login'); await sleep(1500);
    ok(!(await w.has('.seat')) && !(await w.text()).includes('直播'), '登录页上看不到比赛');
    await signIn(w, '观众'); await w.at('#/lobby');
    await w.sees('比赛中', 6000); await w.click('观看');
    await w.until(`document.querySelectorAll('.seat').length === 2`, '看到两个座位');
    ok((await w.eval(`document.querySelectorAll('.seat .card:not(.back)').length`)) === 0, '看不到底牌');
    await w.fill('.chatform .input', '加油<b>！'); await w.key('Enter');
    await w.sees('观众：加油<b>！', 4000, '.danmaku');
    await p.sees('观众：加油<b>！', 4000, '.danmaku');
    await w.reload(); await w.until(`document.querySelectorAll('.seat').length === 2`, '刷新还在看');
    await w.back(); await w.at('#/lobby'); await w.forward(); await w.until(`document.querySelectorAll('.seat').length === 2`, '前进又回来');
    site.cut(); await sleep(1500); site.mend();              // 断线重连：接回会话之后接着看
    const at = `import('/js/store.js').then(({ st }) => st.watchAt)`, was = await w.eval(at);
    for (let i = 0; i < 150 && (await w.eval(at)) <= was; i++) await sleep(100);
    ok((await w.eval(at)) > was, '重连后还有新画面'); ok(!(await w.text('.toasts')).includes('登录之后'), '没有弹出要登录');
    for (const x of [p, q]) { await x.until(`document.querySelector('.strip').hidden`, '打牌的也连回来了', 15000); await x.at('#/table'); }
    await play([p, q], async () => (await p.hash()) === '#/result', 'allin');
    await w.sees('比赛结束了', 12000);
    await w.click('回大厅'); await w.at('#/lobby');
    await w.eval(`location.hash = '#/watch/7'`);
    await w.sees('第 7 桌现在没有直播', 9000);
  },

  async '登录的人看直播：从大厅进，回大厅；看的时候被邀请开打不受影响'(site) {
    await duel(site);
    const w = await inLobby(site, '观众');
    await w.sees('比赛中');
    await w.click('观看');
    await w.until(`document.querySelectorAll('.seat').length === 2`, '两个座位');
    await w.fill('.chatform .input', '前排'); await w.key('Enter');
    await w.sees('观众：前排', 4000, '.danmaku');
    await w.click('回大厅'); await w.at('#/lobby');
    await w.back(); await sleep(200); ok((await w.hash()).startsWith('#/watch/'), '后退又能看');
  },

  async '退出登录：要确认；之后后退、刷新都进不去'(site) {
    const p = await inLobby(site, '小明');
    await p.click('排行榜'); await p.at('#/rank'); await p.click('大厅'); await p.at('#/lobby');
    await p.click('退出登录'); await p.click('取消'); await p.at('#/lobby');
    await p.click('退出登录'); await p.eval(`[...document.querySelectorAll('dialog[open] button')].at(-1).click()`);
    await p.at('#/login');
    await p.back(); await sleep(250); await p.at('#/login');
    await p.reload(); await p.at('#/login');
    ok(!(await p.text()).includes('登录已过期'), '主动退出不该提示过期');
    ok((await p.eval(`document.getElementById('nick').value`)) === '小明', '昵称记得');
    await p.fill('#pass', PW); await p.key('Enter'); await p.at('#/lobby');
  },

  async '同一个浏览器开两个标签页：各登各的；关掉标签页重新打开能接回去'(site) {
    const ctx = await browser.context();
    const a = await inLobby(site, '甲', { ctx });
    const b = await user(site, '', { ctx, login: false });
    await b.at('#/login');
    ok(!(await b.text()).includes('过期'), '不该有过期提示');
    await signIn(b, '乙'); await b.at('#/lobby');
    await a.reload(); await a.at('#/lobby'); await a.sees('甲', 3000, '.who');
    await b.click('开一桌'); await b.at('#/room');
    await b.close();
    await sleep(500);
    const c = await user(site, '', { ctx, login: false });
    await c.at('#/room');                                     // 接回乙的等待室
    await c.sees('乙');
  },

  async '换设备登录：新的接管牌局，旧的有说明；想抢回来要重新登录'(site) {
    const [p] = await duel(site);
    const q = await user(site, '甲');
    await q.at('#/table');
    await p.at('#/login'); await p.sees('另一个页面打开了这个账号');
    await p.click('在这里继续'); await p.sees('登录已过期');
    await signIn(p, '甲'); await p.at('#/table');
    await q.at('#/login');
  },

  async '复制标签页：同一个会话只在一个页面活着，另一个能点一下接回来'(site) {
    const ctx = await browser.context();
    const a = await inLobby(site, '甲', { ctx });
    const token = await a.eval(`sessionStorage.getItem('mustpoker.session')`);
    const b = await user(site, '', { ctx, login: false });
    await b.eval(`sessionStorage.setItem('mustpoker.session', ${JSON.stringify(token)})`);
    await b.reload(); await b.at('#/lobby');
    await a.at('#/login'); await a.sees('已断开');
    await a.click('在这里继续'); await a.at('#/lobby');
    await b.at('#/login');
  },

  async '断网几秒：有提示，恢复后回到原来的牌局，不用刷新'(site) {
    const p = await inLobby(site, '甲'), q = await inLobby(site, '乙');
    await p.click('开一桌'); await p.at('#/room');
    await q.sees('等人'); await q.click('加入'); await q.at('#/room');
    await p.sees('乙'); await p.click('开始比赛'); await p.at('#/table'); await q.at('#/table');
    for (let i = 0; i < 60 && !(await p.has('.acts.on')) && !(await q.has('.acts.on')); i++) await sleep(100);
    const cards = await p.eval(`[...document.querySelectorAll('.seat.mine .card')].map((c) => c.ariaLabel).join()`);
    await site.cut();                                          // 中间的线断了
    await p.sees('重试', 8000, '.strip');
    ok((await p.hash()) === '#/table', '断着的时候还停在牌桌');
    await sleep(1500);
    await site.mend();
    await p.until(`document.querySelector('.strip').hidden`, '提示收起', 15000);
    await p.at('#/table');
    ok((await p.eval(`[...document.querySelectorAll('.seat.mine .card')].map((c) => c.ariaLabel).join()`)) === cards, '底牌没变');
    await play([p, q], async () => (await p.eval(`document.querySelectorAll('.board .card').length`)) >= 3);
    ok(!(await q.text('.loglist')).includes('离开了'), '对手那边没有判离场');
  },

  async '网关重启：页面自己重连，回到登录页并说明；登录后正常'(site) {
    const p = await inLobby(site, '小明');
    await site.stopProc(site.g);
    await p.sees('重试', 6000, '.strip');
    await site.gateway();
    await p.at('#/login', 15000);
    await p.until(`document.querySelector('.strip').hidden`, '提示收起');
    await signIn(p, '小明'); await p.at('#/lobby');
  },

  async '游戏服务器重启：说明原因，恢复后能登录'(site) {
    const p = await inLobby(site, '小明');
    await site.stopProc(site.s, 'SIGKILL');
    await p.at('#/login', 8000); await p.sees('断开了连接');
    await signIn(p, '小明'); await p.sees('连不上游戏服务器', 9000);
    await p.sees('正在等它恢复', 12000, '.strip');
    await site.server();
    await p.fill('#pass', PW); await p.click('进入大厅'); await p.at('#/lobby', 10000);
  },

  async '牌桌进程崩溃：退回大厅并说明，报名费退了'(site) {
    const [p, q] = await duel(site);
    const { execSync } = await import('node:child_process');
    const kid = execSync(`ps -axo pid=,ppid=`).toString().split('\n').map((l) => l.trim().split(/\s+/)).find(([, pp]) => +pp === site.s.pid);
    process.kill(+kid[0], 'SIGKILL');
    await p.at('#/result', 8000); await p.sees('比赛中止'); await p.sees('已退还');
    await p.click('回大厅'); await p.at('#/lobby'); await p.sees('10,000');
    await q.back(); await q.at('#/lobby');
  },

  async '昵称、桌名、聊天里带标签：原样显示，不会执行'(site) {
    const p = await inLobby(site, '<b>x</b>'), q = await inLobby(site, '"><i>');
    ok((await p.text('.who')).includes('<b>x</b>'), '昵称原样');
    await p.fill('.newtable label .input', '<u>桌'); await p.click('开一桌'); await p.at('#/room');
    ok((await p.text('h1')) === '<u>桌', '桌名原样');
    await q.sees('<u>桌'); await q.click('加入'); await q.at('#/room');
    await p.fill('.chatform .input', '<img src=x onerror="window.hacked=1">'); await p.key('Enter');
    await q.sees('<img src=x', 4000, '.chatlog');
    await p.click('开始比赛'); await q.at('#/table');
    ok(!(await q.eval('window.hacked')) && !(await q.has('.stage b, .stage i.x, img')), '没有变成元素');
    ok(p.errors.length + q.errors.length === 0, '没有错误：' + p.errors + q.errors);
  },

  async '抓包面板：看得到每一帧，筛选、展开、关闭都好使，不露密码和会话号'(site) {
    const p = await inLobby(site, '小明');
    await p.click('打开抓包面板');
    await p.sees('魔数', 4000, '.parcel');
    await p.sees('问候', 4000, '.pk-list');
    await p.click('问候');
    await p.sees('HELLO', 3000, '.parcel'); await p.sees('4D 55 53 54', 3000, '.parcel');
    const all = async () => p.eval(`(async () => { let t = ''; const n = document.querySelectorAll('.pk-list > button').length; for (let i = 0; i < n; i++) { const b = document.querySelectorAll('.pk-list > button')[i]; if (b.ariaPressed !== 'true') b.click(); await new Promise((r) => setTimeout(r, 5)); const d = document.querySelector('.parcel details'); if (d) d.open = true; t += document.querySelector('.parcel').innerText; } return t; })()`);
    const text = await all();
    ok(text.includes('登录成功') && text.includes('净含量'), '标签内容');
    ok(!text.includes(PW), '不显示密码');
    ok(!text.includes(await p.eval(`sessionStorage.getItem('mustpoker.session')`)), '不显示会话号');
    const hexPw = [...PW].map((c) => c.charCodeAt(0).toString(16).toUpperCase()).join(' ');
    ok(!text.replace(/\s+/g, ' ').includes(hexPw), '原始字节里也没有');
    await p.click('UDP'); await sleep(200);
    ok((await p.eval(`[...document.querySelectorAll('.pk-list .t')].every((x) => x.innerText === 'UDP')`)), '只剩 UDP');
    await p.click('成分表'); await p.sees('UDP 多播来的', 3000, '.pk');
    ok(!(await p.text()).includes('服务器端口') && !(await p.text()).includes('九宫格'), '成分表里没有端口那一行');
    await p.click('排行榜'); await p.at('#/rank'); ok(await p.has('.pk'), '换页后面板还开着');
    await p.key('Escape'); await sleep(100); ok(!(await p.has('.pk')), 'Esc 关闭');
    await p.eval(`document.activeElement.blur()`);
    await p.key('`'); await p.until(`!!document.querySelector('.pk')`, '按 ` 打开'); await p.key('`'); await sleep(100); ok(!(await p.has('.pk')), '再按关闭');
  },

  async '比赛中开着抓包：出牌按钮和自己的牌一个都没被挡住'(site) {
    const [p, q] = await duel(site);
    for (let i = 0; i < 60 && !(await p.has('.acts.on')) && !(await q.has('.acts.on')); i++) await sleep(100);
    const who = (await p.has('.acts.on')) ? p : q;
    await who.click('打开抓包面板');
    for (const s of [[1440, 900], [1180, 720], [1024, 768], [390, 844, true], [360, 640, true], [844, 390, true]]) {
      await who.size(...s); await sleep(300);
      const bad = await who.eval(`[...document.querySelectorAll('.actbtns button, .turninfo .sec, .sliderow input')].filter((e) => { const r = e.getBoundingClientRect(); const t = document.elementFromPoint(r.x + r.width / 2, r.y + r.height / 2); return !(t === e || e.contains(t)); }).map((e) => e.innerText || e.className).join()`);
      ok(bad === '', `${s} 被挡住：${bad}`);
    }
    await who.size(1280, 800);
    await who.key('c'); await sleep(200);
    ok(!(await who.has('.acts.on')), '开着面板照样能出牌');
  },

  async '彩蛋：聊天里输入 /must'(site) {
    const p = await inLobby(site, '小明');
    await p.fill('.chatform .input', '/must'); await p.key('Enter');
    await p.sees('意诚格物');
    ok(!(await p.text('.chatlog')).includes('/must'), '不会发出去');
  },

  async '各种屏幕：没有横向滚动，按钮都在屏幕里，名牌不压公共牌'(site) {
    const SIZES = [[360, 640, true], [390, 844, true], [430, 932, true], [768, 1024, true], [844, 390, true], [667, 375, true], [1024, 768], [1280, 720], [1440, 900], [1920, 1080]];
    const wide = `document.documentElement.scrollWidth <= innerWidth + 1`;
    const p = await inLobby(site, '测量');
    for (const s of SIZES) {
      await p.size(...s);
      for (const h of ['lobby', 'rank', 'me', 'help']) { await p.eval(`location.hash = '#/${h}'`); await sleep(120); ok(await p.eval(wide), `${h} 在 ${s} 没有横向滚动`); }
    }
    await p.size(1280, 800);
    await p.eval(`location.hash = '#/lobby'`); await p.at('#/lobby');
    await p.click('开一桌'); await p.at('#/room');
    for (let n = 2; n <= 6; n++) {
      if (n > 2) { /* 每轮多一个机器人，重新开一桌 */ await p.click('开一桌'); await p.at('#/room'); }
      for (let i = 1; i < n; i++) { await p.click('稳健的'); await p.until(`document.querySelectorAll('.seatcell:not(.empty)').length === ${i + 1}`, `${i + 1} 人`); }
      for (const s of SIZES) { await p.size(...s); await sleep(80); ok(await p.eval(wide), `等待室在 ${s} 没有横向滚动`); }
      await p.click('开始比赛'); await p.at('#/table');
      await p.until(`!!document.querySelector('.acts.on') && document.querySelectorAll('.seat.mine .card').length === 2`, '轮到我', 60000);
      for (const s of SIZES) {
        await p.size(...s); await sleep(260);
        const bad = await p.eval(`(() => {
          const R = (e) => e.getBoundingClientRect(), hit = (a, b, m = 0) => a.left < b.right - m && b.left < a.right - m && a.top < b.bottom - m && b.top < a.bottom - m;
          const out = [], W = innerWidth, H = innerHeight, st = R(document.querySelector('.stage'));
          if (document.documentElement.scrollWidth > W + 1) out.push('横向滚动');
          for (const e of document.querySelectorAll('.acts button, .acts input')) { const r = R(e); if (r.width && (r.left < -1 || r.right > W + 1 || r.top < -1 || r.bottom > H + 1)) out.push('按钮出界 ' + e.innerText + ' ' + [r.left, r.right, r.top, r.bottom].map(Math.round)); }
          const slots = [...document.querySelectorAll('.board > *')].map(R), plates = [...document.querySelectorAll('.plate')].map(R), mine = [...document.querySelectorAll('.seat.mine .card')].map(R);
          for (const a of plates) { if (a.left < st.left - 1 || a.right > st.right + 1 || a.top < st.top - 1 || a.bottom > st.bottom + 1) out.push('名牌出界'); for (const b of slots) if (hit(a, b)) out.push('名牌压公共牌'); }
          for (const a of mine) for (const b of slots) if (hit(a, b)) out.push('底牌压公共牌');
          for (let i = 0; i < plates.length; i++) for (let j = 0; j < i; j++) if (hit(plates[i], plates[j])) out.push('名牌互相压');
          for (const e of document.querySelectorAll('.bet:not([hidden]):not(.fly)')) { const a = R(e); for (const b of plates) if (hit(a, b, 2)) out.push('下注压名牌'); for (const b of slots) if (hit(a, b, 2)) out.push('下注压公共牌'); for (const b of mine) if (hit(a, b, 2)) out.push('下注压底牌'); if (hit(a, R(document.querySelector('.potline')), 2)) out.push('下注压底池'); }
          const pot = R(document.querySelector('.potline')); for (const b of plates) if (hit(pot, b)) out.push('底池压名牌');
          return out; })()`);
        ok(bad.length === 0, `${n} 人桌在 ${s}：${[...new Set(bad)].join('、')}`);
      }
      await p.size(1280, 800);
      await p.click('离开比赛'); await p.click('认输离开'); await p.at('#/lobby', 10000);
    }
    ok(p.errors.length === 0, '没有脚本错误：' + p.errors);
  },

  async '键盘：只用 Tab 和回车能登录、开桌；焦点看得见'(site) {
    const p = await user(site, '', { login: false });
    await p.at('#/login');
    await p.eval(`document.getElementById('nick').focus()`);
    await p.send('Input.insertText', { text: '键盘' });
    await p.key('Tab'); await p.send('Input.insertText', { text: PW });
    await p.key('Enter'); await p.at('#/lobby');
    for (let i = 0; i < 40; i++) { await p.key('Tab'); if ((await p.eval(`document.activeElement.innerText ?? ''`)) === '开一桌') break; }
    ok((await p.eval(`document.activeElement.innerText`)) === '开一桌', '能用 Tab 走到“开一桌”');
    ok((await p.eval(`getComputedStyle(document.activeElement).outlineStyle`)) !== 'none', '焦点有轮廓');
    await p.key('Enter'); await p.at('#/room');
  },

  async '减少动态效果：照样能玩，没有弹幕飞来飞去'(site) {
    const p = await inLobby(site, '小明');
    await p.reduced(true);
    await p.click('马上和机器人打一局'); await p.at('#/table', 15000);
    await p.until(`document.querySelectorAll('.seat.mine .card').length === 2`, '看到牌');
    ok((await p.eval(`getComputedStyle(document.querySelector('.danmaku')).display`)) === 'none', '弹幕关掉');
  },
};

browser = await Browser.launch();
let bad = 0;
for (const [name, fn] of Object.entries(tests)) {
  if (only.length && !only.some((x) => name.includes(x))) continue;
  if (browser.skips?.some((x) => name.startsWith(x))) { console.log(`  跳过 ${name}`); continue; }
  const site = await new Site().start(), t0 = Date.now();
  try {
    await fn(site);
    console.log(`  通过 ${name}  (${((Date.now() - t0) / 1000).toFixed(1)}s)`);
  } catch (e) {
    bad++;
    if (process.env.SHOTS) for (const [i, q] of (site.pages ?? []).entries()) { try { await q.shot(`${process.env.SHOTS}/fail${bad}-${i}.png`); console.log('      ', q.name, await q.hash(), q.errors.join(' | ').slice(0, 300)); } catch { /* 页面已经关了 */ } }
    console.log(`  失败 ${name}\n       ${e.message}\n       ${e.stack.split('\n').find((l) => l.includes('e2e.mjs'))?.trim() ?? ''}`);
  }
  await site.stop();
}
console.log(bad ? `${bad} 个失败` : '全部通过');
await browser.close();
process.exit(bad ? 1 : 0);
