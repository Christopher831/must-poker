// browser.mjs —— 用 Chrome 的调试协议（CDP）开真浏览器。只用 Node 自带的东西，不装任何包。
import { spawn } from 'node:child_process';
import { existsSync, mkdtempSync, rmSync, readdirSync } from 'node:fs';
import { tmpdir, homedir } from 'node:os';
import { join } from 'node:path';

function findChrome() {
  const list = [process.env.CHROME, '/Applications/Google Chrome.app/Contents/MacOS/Google Chrome', '/usr/bin/google-chrome', '/usr/bin/chromium', '/usr/bin/chromium-browser',
    'C:/Program Files/Google/Chrome/Application/chrome.exe'];
  const pw = join(homedir(), 'Library/Caches/ms-playwright');
  if (existsSync(pw)) for (const d of readdirSync(pw)) list.push(join(pw, d, 'chrome-mac/Chromium.app/Contents/MacOS/Chromium'));
  const hit = list.find((p) => p && existsSync(p));
  if (!hit) throw new Error('找不到 Chrome，用环境变量 CHROME 指定路径');
  return hit;
}

export const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

export class Browser {
  #id = 0;
  #wait = new Map();
  #pages = new Map();

  static async launch() {
    const b = new Browser();
    b.dir = mkdtempSync(join(tmpdir(), 'mustpoker-chrome-'));
    b.p = spawn(findChrome(), ['--headless=new', '--remote-debugging-port=0', `--user-data-dir=${b.dir}`, '--no-first-run', '--no-default-browser-check',
      '--disable-background-timer-throttling', '--disable-renderer-backgrounding', '--disable-backgrounding-occluded-windows', '--mute-audio', '--hide-scrollbars', 'about:blank'], { stdio: ['ignore', 'ignore', 'pipe'] });
    const url = await new Promise((ok, bad) => {
      let s = '';
      b.p.stderr.on('data', (d) => { s += d; const m = s.match(/ws:\/\/\S+/); if (m) ok(m[0]); });
      b.p.on('exit', () => bad(new Error('Chrome 没起来：' + s.slice(-300))));
      setTimeout(() => bad(new Error('Chrome 启动超时')), 20000);
    });
    b.ws = new WebSocket(url);
    await new Promise((r) => { b.ws.onopen = r; });
    b.ws.onmessage = (e) => b.#onMessage(JSON.parse(e.data));
    return b;
  }

  send(method, params = {}, sessionId) {
    const id = ++this.#id;
    this.ws.send(JSON.stringify({ id, method, params, sessionId }));
    return new Promise((ok, bad) => this.#wait.set(id, { ok, bad, method }));
  }

  #onMessage(m) {
    if (m.id) {
      const w = this.#wait.get(m.id);
      this.#wait.delete(m.id);
      if (m.error) w?.bad(new Error(`${w.method}: ${m.error.message}`));
      else w?.ok(m.result);
    } else if (m.sessionId) this.#pages.get(m.sessionId)?.onEvent(m.method, m.params);
  }

  // 一个 context 就是一个互不相干的用户（存储分开）
  async context() { return (await this.send('Target.createBrowserContext')).browserContextId; }

  async page(ctx, { width = 1280, height = 800, mobile = false } = {}) {
    const { targetId } = await this.send('Target.createTarget', { url: 'about:blank', browserContextId: ctx });
    const { sessionId } = await this.send('Target.attachToTarget', { targetId, flatten: true });
    const p = new Page(this, targetId, sessionId);
    this.#pages.set(sessionId, p);
    for (const d of ['Page', 'Runtime', 'Log', 'Network']) await p.send(`${d}.enable`);
    await p.size(width, height, mobile);
    return p;
  }

  async close() {
    try { await Promise.race([this.send('Browser.close'), sleep(2000)]); } catch { /* 已经关了 */ }
    this.p.kill();
    await sleep(200);
    try { rmSync(this.dir, { recursive: true, force: true, maxRetries: 5 }); } catch { /* 系统会清 */ }
  }
}

// 找可见、没禁用的按钮 / 链接，按文字或选择器
export const find = (what) => `(() => { const vis = (e) => e.getClientRects().length && getComputedStyle(e).visibility !== 'hidden' && !e.disabled;
  const w = ${JSON.stringify(what)};
  const scope = document.querySelector('dialog[open]') ?? document;
  if (/^[.#\\[]|^(button|a|input|label|select)\\b/.test(w)) return [...scope.querySelectorAll(w)].find(vis);
  const all = [...scope.querySelectorAll('button, a, label, summary')].filter(vis);
  const t = (e) => (e.innerText + ' ' + (e.getAttribute('aria-label') ?? '')).replace(/\\s+/g, ' ').trim();
  return all.find((e) => t(e) === w) ?? all.find((e) => t(e).includes(w)); })()`;

// 和浏览器内核无关的部分；webkit.mjs 里的页面也用它
export class PageBase {
  errors = [];
  hash() { return this.eval('location.hash'); }
  text(sel = 'body') { return this.eval(`document.querySelector(${JSON.stringify(sel)})?.innerText ?? ''`); }
  has(sel) { return this.eval(`!!document.querySelector(${JSON.stringify(sel)})`); }
  async until(js, what, timeout = 8000) {
    const end = Date.now() + timeout;
    let last;
    for (;;) {
      try { if (await this.eval(`!!(${js})`)) return; } catch (e) { last = e; }
      if (Date.now() > end) throw new Error(`等不到：${what ?? js}（现在在 ${await this.hash().catch(() => '?')}${last ? '，' + last.message.slice(0, 120) : ''}）`);
      await sleep(60);
    }
  }
  at(hash, timeout) { return this.until(`location.hash === ${JSON.stringify(hash)}`, `走到 ${hash}`, timeout); }
  sees(text, timeout, sel = 'body') { return this.until(`(document.querySelector(${JSON.stringify(sel)})?.innerText ?? '').includes(${JSON.stringify(text)})`, `看到“${text}”`, timeout); }
  // 要点的地方在哪；中心点上盖着别的东西的话，点到的就是别的东西，和真人一样
  async spot(what, timeout = 8000) {
    await this.until(find(what), `能点的“${what}”`, timeout);
    return this.eval(`(() => { const e = ${find(what)}; e.scrollIntoView({ block: 'nearest' }); const r = e.getBoundingClientRect(); return { x: r.x + r.width / 2, y: r.y + r.height / 2 }; })()`);
  }
}

const KEYS = { Enter: 13, Escape: 27, ArrowUp: 38, ArrowDown: 40, Tab: 9, Backspace: 8 };

export class Page extends PageBase {
  constructor(b, targetId, sessionId) { super(); Object.assign(this, { b, targetId, sessionId }); }
  send(m, p) { return this.b.send(m, p, this.sessionId); }

  onEvent(m, p) {
    if (m === 'Runtime.exceptionThrown') this.errors.push(p.exceptionDetails.exception?.description ?? p.exceptionDetails.text);
    else if (m === 'Log.entryAdded' && p.entry.level === 'error' && !/WebSocket connection|favicon|ERR_INTERNET_DISCONNECTED|ERR_CONNECTION_REFUSED/.test(p.entry.text + (p.entry.url ?? '')))
      this.errors.push(p.entry.text + ' ' + (p.entry.url ?? ''));
    else if (m === 'Page.javascriptDialogOpening') { this.dialogs = (this.dialogs ?? 0) + 1; this.send('Page.handleJavaScriptDialog', { accept: true }); }
  }

  size(width, height, mobile = false) {
    return this.send('Emulation.setDeviceMetricsOverride', { width, height, deviceScaleFactor: mobile ? 2 : 1, mobile });
  }
  reduced(on) { return this.send('Emulation.setEmulatedMedia', { features: [{ name: 'prefers-reduced-motion', value: on ? 'reduce' : '' }] }); }
  offline(on) { return this.send('Network.emulateNetworkConditions', { offline: on, latency: 0, downloadThroughput: -1, uploadThroughput: -1 }); }

  async eval(js) {
    const r = await this.send('Runtime.evaluate', { expression: js, awaitPromise: true, returnByValue: true });
    if (r.exceptionDetails) throw new Error(`${js.slice(0, 120)} → ${r.exceptionDetails.exception?.description ?? r.exceptionDetails.text}`);
    return r.result.value;
  }
  async goto(url) { await this.send('Page.navigate', { url }); await this.until(`document.readyState === 'complete'`, '页面加载'); }
  async reload() { await this.send('Page.reload'); await sleep(120); await this.until(`document.readyState === 'complete'`, '刷新'); }
  async back() { await this.eval('history.back()'); await sleep(150); }
  async forward() { await this.eval('history.forward()'); await sleep(150); }
  close() { return this.b.send('Target.closeTarget', { targetId: this.targetId }); }
  async click(what, timeout) {
    const r = await this.spot(what, timeout);
    for (const type of ['mousePressed', 'mouseReleased']) await this.send('Input.dispatchMouseEvent', { type, x: r.x, y: r.y, button: 'left', clickCount: 1 });
    await sleep(40);
  }
  async fill(sel, text) {
    await this.until(`document.querySelector(${JSON.stringify(sel)})`, sel);
    await this.eval(`(() => { const e = document.querySelector(${JSON.stringify(sel)}); e.focus(); e.value = ''; })()`);
    await this.send('Input.insertText', { text });
  }
  async key(key) {
    const code = KEYS[key] ?? key.toUpperCase().charCodeAt(0), text = key === 'Enter' ? '\r' : key.length === 1 ? key : undefined;
    await this.send('Input.dispatchKeyEvent', { type: 'keyDown', key, windowsVirtualKeyCode: code, text });
    await this.send('Input.dispatchKeyEvent', { type: 'keyUp', key, windowsVirtualKeyCode: code });
    await sleep(40);
  }
  async shot(path, full = false) {
    const { writeFileSync } = await import('node:fs');
    const { data } = await this.send('Page.captureScreenshot', { format: 'png', captureBeyondViewport: full });
    writeFileSync(path, Buffer.from(data, 'base64'));
  }
}
