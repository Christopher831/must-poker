// dom.js —— 建元素的小工具。所有文字都走 textContent，别人的昵称、聊天不可能变成标签。

const SVGNS = 'http://www.w3.org/2000/svg';

export function h(tag, props, ...kids) {
  const el = document.createElement(tag);
  for (const [k, v] of Object.entries(props ?? {})) {
    if (v === undefined || v === null || v === false) continue;
    if (k === 'class') el.className = v;
    else if (k.startsWith('on')) el.addEventListener(k.slice(2), v);
    else if (k === 'data') Object.assign(el.dataset, v);
    else if (k === 'vars') for (const [n, x] of Object.entries(v)) el.style.setProperty(n, x);
    else if (k in el && !k.startsWith('aria') && k !== 'list' && k !== 'role') el[k] = v;
    else el.setAttribute(k, v === true ? '' : v);
  }
  add(el, kids);
  return el;
}

export function add(el, kids) {
  for (const k of kids.flat(Infinity)) {
    if (k === undefined || k === null || k === false || k === true) continue;
    el.append(k instanceof Node ? k : document.createTextNode(String(k)));
  }
  return el;
}

// 只用来放我们自己写死的 SVG，不接受外来内容
export function svg(markup, viewBox, cls, label) {
  const el = document.createElementNS(SVGNS, 'svg');
  el.setAttribute('viewBox', viewBox);
  if (cls) el.setAttribute('class', cls);
  if (label) { el.setAttribute('role', 'img'); el.setAttribute('aria-label', label); }
  else el.setAttribute('aria-hidden', 'true');
  el.innerHTML = markup;
  return el;
}

export function fill(el, ...kids) {
  el.replaceChildren();
  return add(el, kids);
}

// 内容没变就不动 DOM：不打断悬停、焦点和正在播的动画
export function fillIf(el, key, make) {
  if (el.__key === key) return false;
  el.__key = key;
  fill(el, make());
  return true;
}

export function setText(el, s) {
  s = String(s);
  if (el.textContent !== s) el.textContent = s;
}

export const num = (n) => n.toLocaleString('en-US');
export const calm = () => matchMedia('(prefers-reduced-motion: reduce)').matches;
