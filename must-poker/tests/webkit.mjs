// webkit.mjs —— 和 browser.mjs 接口一样，底下换成 macOS 自带的 WebKit（Safari、iPhone 用的内核）。
// 用法：WEBKIT=1 node tests/e2e.mjs 。只能在 macOS 上跑，要有 swiftc（Xcode 命令行工具自带）。
import { spawn, execFileSync } from 'node:child_process';
import { existsSync, mkdirSync, statSync } from 'node:fs';
import { createInterface } from 'node:readline';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { PageBase, sleep } from './browser.mjs';

export { sleep };
const IPHONE = 'Mozilla/5.0 (iPhone; CPU iPhone OS 18_5 like Mac OS X) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/18.5 Mobile/15E148 Safari/604.1';

function build() {
  const here = dirname(fileURLToPath(import.meta.url)), src = join(here, 'webkit.swift'), out = join(here, '../build/webkit');
  if (!existsSync(out) || statSync(out).mtimeMs < statSync(src).mtimeMs) {
    mkdirSync(dirname(out), { recursive: true });
    execFileSync('swiftc', ['-O', '-swift-version', '5', src, '-o', out, '-framework', 'AppKit', '-framework', 'WebKit']);
  }
  return out;
}

export class Browser {
  #id = 0;
  #wait = new Map();
  #pages = new Map();
  // 这两个用例要造真的按键、模拟系统设置，WKWebView 没有公开的办法
  skips = ['键盘：', '减少动态效果：'];

  static async launch() {
    const b = new Browser();
    b.p = spawn(build(), { stdio: ['pipe', 'pipe', 'inherit'] });
    await new Promise((ok) => createInterface({ input: b.p.stdout }).on('line', (l) => {
      const m = JSON.parse(l);
      if (m.event === 'ready') return ok();
      if (m.event) return b.#pages.get(m.page)?.onEvent(m);
      const w = b.#wait.get(m.id);
      b.#wait.delete(m.id);
      if (m.error) w?.bad(new Error(m.error));
      else w?.ok(m.result);
    }));
    return b;
  }
  cmd(cmd, o = {}) {
    const id = ++this.#id;
    this.p.stdin.write(JSON.stringify({ id, cmd, ...o }) + '\n');
    return new Promise((ok, bad) => {
      const t = setTimeout(() => { this.#wait.delete(id); bad(new Error(cmd + ' 没有回应')); }, 15000);
      const end = (f) => (v) => { clearTimeout(t); f(v); };
      this.#wait.set(id, { ok: end(ok), bad: end(bad) });
    });
  }
  context() { return this.cmd('context'); }
  async page(ctx, { width = 1280, height = 800, mobile = false } = {}) {
    const p = new Page(this, await this.cmd('page', { ctx, width, height, ua: mobile ? IPHONE : undefined }));
    this.#pages.set(p.id, p);
    return p;
  }
  async close() { try { await Promise.race([this.cmd('quit'), sleep(500)]); } catch { /* 已经关了 */ } this.p.kill(); }
}

class Page extends PageBase {
  constructor(b, id) { super(); Object.assign(this, { b, id }); }
  onEvent(m) { if (m.event === 'error' && !/WebSocket connection|favicon|\[object Event\]/.test(m.text)) this.errors.push(m.text); }
  cmd(c, o) { return this.b.cmd(c, { page: this.id, ...o }); }
  size(width, height) { return this.cmd('size', { width, height }); }
  shot(path) { return this.cmd('shot', { path }); }
  close() { return this.cmd('close'); }
  async eval(js) {
    try { return JSON.parse(await this.cmd('eval', { js: js.trim().replace(/;$/, '') })); } catch (e) { throw new Error(`${js.slice(0, 120)} → ${e.message}`); }
  }
  // 光看加载时刻不够：刚建的页面停在 about:blank，时刻也很新，所以还要看地址
  #loaded(t, what) { return this.until(`location.protocol !== 'about:' && document.readyState === 'complete' && performance.timeOrigin > ${t - 50}`, what, 15000); }
  async goto(url) {                        // 只换 # 后面的话不会重新加载
    const t = Date.now(), same = (await this.eval('location.href').catch(() => '')).split('#')[0] === url.split('#')[0] && url.includes('#');
    await this.cmd('goto', { url });
    await (same ? this.until(`location.href === ${JSON.stringify(url)}`, url) : this.#loaded(t, '页面加载 ' + url));
  }
  async reload() { const t = Date.now(); await this.cmd('reload'); await this.#loaded(t, '刷新'); }
  async back() { await this.eval('history.back()').catch(() => {}); await sleep(250); }
  async forward() { await this.eval('history.forward()').catch(() => {}); await sleep(250); }
  async click(what, timeout) { await this.cmd('click', await this.spot(what, timeout)); await sleep(60); }
  async fill(sel, text) {
    await this.until(`document.querySelector(${JSON.stringify(sel)})`, sel);
    await this.eval(`(() => { const e = document.querySelector(${JSON.stringify(sel)}); e.focus(); e.value = ''; e.dispatchEvent(new Event('input', { bubbles: true })); document.execCommand('insertText', false, ${JSON.stringify(text)}); })()`);
  }
  // 按键是脚本造的，回车提交表单这类默认动作要自己补
  async key(key) {
    await this.eval(`(() => { const e = document.activeElement ?? document.body, o = { key: ${JSON.stringify(key)}, bubbles: true, cancelable: true, composed: true };
      if (e.dispatchEvent(new KeyboardEvent('keydown', o)) && o.key === 'Enter') { if (e.form) e.form.requestSubmit(); else if (e.matches('button, a')) e.click(); }
      e.dispatchEvent(new KeyboardEvent('keyup', o)); })()`);
    await sleep(60);
  }
}
