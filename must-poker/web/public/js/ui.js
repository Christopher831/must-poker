// ui.js —— 提示条、确认框、声音、小偏好

import { h, calm } from './dom.js';
import { on } from './store.js';

const box = h('div', { class: 'toasts', role: 'status', 'aria-live': 'polite' });

export function mountToasts() {
  document.body.append(box);
  on('toast', ({ text, kind }) => {
    if ([...box.children].some((x) => x.textContent === text)) return;
    const t = h('div', { class: `toast ${kind}` }, text);
    box.append(t);
    while (box.children.length > 3) box.firstChild.remove();
    setTimeout(() => t.remove(), kind === 'warn' ? 4200 : 3000);
  });
}

// 确认框。点确定 resolve(true)，点取消、按 Esc、点外面 resolve(false)
let asking = null;
export function ask({ title, text, yes, no = '取消', danger = false }) {
  asking?.close('no');
  return new Promise((done) => {
    const d = h('dialog', { class: 'ask', 'aria-labelledby': 'ask-title' },
      h('h2', { id: 'ask-title' }, title),
      text && h('p', {}, text),
      h('div', { class: 'row' },
        h('button', { class: 'btn', type: 'button', onclick: () => d.close('no') }, no),
        h('button', { class: `btn ${danger ? 'danger' : 'main'}`, type: 'button', onclick: () => d.close('yes') }, yes)));
    d.addEventListener('click', (e) => { if (e.target === d) d.close('no'); });
    d.addEventListener('close', () => { d.remove(); if (asking === d) asking = null; done(d.returnValue === 'yes'); });
    asking = d;
    document.body.append(d);
    d.showModal();
  });
}
export const closeAsk = () => asking?.close('no');

// ---- 偏好：只存在这台设备上 ----
export const pref = {
  get(k, d) { try { return JSON.parse(localStorage.getItem('mustpoker.' + k)) ?? d; } catch { return d; } },
  set(k, v) { try { localStorage.setItem('mustpoker.' + k, JSON.stringify(v)); } catch { /* 存不了就算了 */ } },
};

// ---- 声音：现场合成，不用音频文件 ----
let ac = null;
export const sound = {
  on: pref.get('sound', true),
  toggle() { this.on = !this.on; pref.set('sound', this.on); if (this.on) this.play('turn'); },
  wake() { try { ac ??= new AudioContext(); if (ac.state === 'suspended') ac.resume(); } catch { /* 没有声音也能玩 */ } },
  play(kind) {
    if (!this.on || !ac || ac.state !== 'running' || document.hidden && kind !== 'turn') return;
    const t = ac.currentTime;
    const tone = (f, at, len, vol, type = 'sine') => {
      const o = ac.createOscillator(), g = ac.createGain();
      o.type = type; o.frequency.setValueAtTime(f, t + at);
      g.gain.setValueAtTime(0.0001, t + at);
      g.gain.exponentialRampToValueAtTime(vol, t + at + 0.012);
      g.gain.exponentialRampToValueAtTime(0.0001, t + at + len);
      o.connect(g).connect(ac.destination);
      o.start(t + at); o.stop(t + at + len + 0.02);
    };
    if (kind === 'turn') { tone(659, 0, 0.22, 0.12); tone(988, 0.12, 0.35, 0.12); }
    else if (kind === 'card') tone(320, 0, 0.05, 0.05, 'triangle');
    else if (kind === 'chip') { tone(1900, 0, 0.04, 0.03, 'square'); tone(2500, 0.05, 0.05, 0.025, 'square'); }
    else if (kind === 'win') [523, 659, 784, 1047].forEach((f, i) => tone(f, i * 0.09, 0.3, 0.08));
    else if (kind === 'tick') tone(1200, 0, 0.04, 0.05, 'square');
  },
};
addEventListener('pointerdown', () => sound.wake(), { capture: true });
addEventListener('keydown', () => sound.wake(), { capture: true });

let moving = null;
export const endTransition = () => moving?.skipTransition();

export function withTransition(f, done) {
  if (!document.startViewTransition || calm() || document.hidden) { f(); return done?.(); }
  document.documentElement.dataset.vt = '';
  const t = moving = document.startViewTransition(f);
  t.finished.finally(() => { delete document.documentElement.dataset.vt; if (moving === t) moving = null; done?.(); });
  t.ready.catch(() => {});
  t.updateCallbackDone.catch(() => {});
}
