import { h, fill, fillIf } from '../dom.js';
import { icon, brandMark } from '../art.js';
import { st, act, link } from '../store.js';
import { pref, sound } from '../ui.js';
import { ERR } from '../proto.js';
import { roomText } from '../text.js';

const bytes = (s) => new TextEncoder().encode(s).length;

// room：从邀请链接来的，登录之后接着进这个房间；0 = 没有
export default function login(root, room) {
  const name = h('input', { class: 'input', id: 'nick', name: 'username', autocomplete: 'username', maxLength: 24, required: true, value: pref.get('name', ''), autocapitalize: 'off', spellcheck: false });
  const pass = h('input', { class: 'input', id: 'pass', name: 'password', type: 'password', autocomplete: 'current-password', maxLength: 64, required: true, 'aria-describedby': 'pass-tip' });
  const eye = h('button', { class: 'btn iconbtn', type: 'button', 'aria-label': '显示密码', 'aria-pressed': 'false', onclick: () => {
    const show = pass.type === 'password';
    pass.type = show ? 'text' : 'password';
    eye.setAttribute('aria-pressed', String(show));
    eye.setAttribute('aria-label', show ? '隐藏密码' : '显示密码');
    fill(eye, icon(show ? 'eyeoff' : 'eye'));
  } }, icon('eye'));
  const err = h('p', { class: 'err', role: 'alert' });
  const enter = room ? '登录并进入房间' : '进入大厅';
  const btn = h('button', { class: 'btn main wide', type: 'submit' }, enter);
  const notice = h('div');

  const problem = () => {
    const n = name.value.trim();
    if (!n) return [name, '填一个昵称'];
    if (/\s/.test(n)) return [name, '昵称里不能有空格'];
    if (bytes(n) > 24) return [name, '昵称太长了，最多 8 个汉字或 24 个字母'];
    if (bytes(pass.value) < 4) return [pass, '密码至少 4 个字符'];
    return null;
  };
  const show = (el, text) => {
    err.textContent = text ?? '';
    name.setAttribute('aria-invalid', String(el === name));
    pass.setAttribute('aria-invalid', String(el === pass));
    if (el) el.focus();
  };

  const form = h('form', { class: 'login-form', noValidate: true, onsubmit: (e) => {
    e.preventDefault();
    sound.wake();
    const bad = problem();
    if (bad) return show(...bad);
    show(null, '');
    const n = name.value.trim();
    pref.set('name', n);
    act.login(n, pass.value);
  } },
    h('h2', {}, '登录'),
    h('label', { class: 'field' }, h('span', {}, '昵称'), name),
    h('label', { class: 'field' }, h('span', {}, '密码'), h('div', { class: 'pw' }, pass, eye), h('small', { class: 'muted', id: 'pass-tip' }, '第一次用新昵称登录，自动创建账户并使用该密码')),
    err, btn);

  fill(root,
    h('section', { class: 'login-art' },
      h('div', { class: 'login-hero' }, brandMark(), h('h1', {}, 'MUST', h('br'), 'Poker'))),
    h('section', { class: 'login-side' }, notice,
      room > 0 && h('p', { class: 'notice' }, icon('link'), h('span', {}, '登录后就进房间 ', h('b', {}, roomText(room)))),
      form));

  let shownErr = null;
  function update() {
    const busy = st.busy === 'login', off = link.state !== 'open';
    btn.disabled = busy || off;
    btn.textContent = busy ? '正在登录……' : off ? '正在连接服务器……' : enter;
    fillIf(notice, st.notice?.text ?? '', () => (st.notice ? h('div', { class: 'notice', role: 'status' }, st.notice.text,
      st.notice.resume && h('button', { class: 'btn small', onclick: () => act.resumeHere() }, '在这里继续')) : []));
    if (st.loginError !== shownErr) {
      shownErr = st.loginError;
      if (shownErr) show(shownErr.code === ERR.PASSWORD ? pass : name, shownErr.text);
    }
  }
  update();
  if (matchMedia('(hover: hover)').matches) (name.value ? pass : name).focus();
  return { update };
}
