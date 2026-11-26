// art.js —— 罐盖上的地标、图标、花色。全部是手写的 SVG，颜色取自样式表里的四色。

import { svg, h } from './dom.js';

// 画布 96×96，罐盖可见区域是圆心 (48,48)、半径 38 的圆。描边统一 1.8。
const I = 'var(--ink)', P = 'var(--paper)', Y = 'var(--yolk)', R = 'var(--red)', J = 'var(--jade)', M = 'var(--mint-2)', D = 'var(--jade-deep)';

const waves = (y, c) => [0, 1, 2].map((i) => `<path d="M4 ${y + i * 6}q5.5-5 11 0t11 0 11 0 11 0 11 0 11 0 11 0 11 0" fill="none" stroke="${c}" stroke-width="2"/>`).join('');

const ART = {
  大三巴: { sky: Y, body: `
    <path d="M6 88l10-14h64l10 14z" fill="${M}" stroke="none"/><path d="M15 76h66M11 81h74M6 87h84" fill="none"/>
    <path d="M24 54h48v20H24z" fill="${P}"/><path d="M28 40h40v14H28z" fill="${P}"/>
    <path d="M36 29h24v11H36z" fill="${P}"/><path d="M28 40c1-6 4-9 8-11v11zM68 40c-1-6-4-9-8-11v11z" fill="${P}"/>
    <path d="M34 29l14-12 14 12z" fill="${P}"/><path d="M48 17V9m-3.5 3.2h7" fill="none"/>
    <path d="M44 74V63a4 4 0 0 1 8 0v11zM30 74v-9a3 3 0 0 1 6 0v9zM60 74v-9a3 3 0 0 1 6 0v9z" fill="${I}" stroke="none"/>
    <path d="M45.5 52v-5a2.5 2.5 0 0 1 5 0v5zM33 52v-4a2 2 0 0 1 4 0v4zM59 52v-4a2 2 0 0 1 4 0v4z" fill="${I}" stroke="none"/>
    <path d="M46 38v-3a2 2 0 0 1 4 0v3z" fill="${R}" stroke="none"/><circle cx="48" cy="24.5" r="1.8" fill="${R}" stroke="none"/>
    <path d="M40 54v20M56 54v20M27 54v20M69 54v20M40 40v14M56 40v14M24 58h48M28 43.500h40" fill="none" stroke-width="1.3"/>` },
  氹仔: { sky: M, body: `
    <circle cx="66" cy="30" r="9" fill="${Y}"/><path d="M0 64h96v32H0z" fill="${J}" stroke="none"/>${waves(73, P)}
    <path d="M14 58v14M23 55v17M32 51v21M41 45v27M55 45v27M64 51v21M73 55v17M82 58v14" fill="none" stroke-width="2.4"/>
    <path d="M2 63l30-10 16-13 16 13 30 10v-5L65 48 48 34 31 48 2 58z" fill="${R}"/>` },
  路环: { sky: J, body: `
    <path d="M0 76h96v20H0z" fill="${M}" stroke="none"/><path d="M4 82q6-5 12 0t12 0 12 0 12 0 12 0 12 0 12 0M4 88q6-5 12 0t12 0 12 0 12 0 12 0 12 0 12 0" fill="none" stroke-width="2"/>
    <path d="M28 76V50q0-9 9-10 0-8 5-9 1-6 6-9 5 3 6 9 5 1 5 9 9 1 9 10v26z" fill="${Y}"/>
    <path d="M28 52h40M37 40h22" fill="none" stroke-width="1.3"/><path d="M48 22v-9m-3.500 3.500h7" fill="none"/>
    <path d="M43 76V64a5 5 0 0 1 10 0v12z" fill="${D}"/><ellipse cx="48" cy="46" rx="4.500" ry="3.200" fill="${P}"/>
    <ellipse cx="36" cy="59" rx="3" ry="4" fill="${P}"/><ellipse cx="60" cy="59" rx="3" ry="4" fill="${P}"/>
    <path d="M45.500 32a2.500 2.500 0 0 1 5 0v4h-5z" fill="${P}" stroke-width="1.4"/>` },
  妈阁: { sky: Y, body: `
    <path d="M0 78h96v18H0z" fill="${M}" stroke="none"/><path d="M10 78h76" fill="none"/>
    <path d="M30 60h36v18H30z" fill="${R}"/><circle cx="48" cy="70" r="7.500" fill="${P}"/><path d="M48 70v8" fill="none" stroke-width="1.3"/>
    <path d="M36 49h24v7H36z" fill="${P}"/><path d="M42 49v7M54 49v7" fill="none" stroke-width="1.3"/>
    <path d="M15 57c6 1 10-1 12-6h42c2 5 6 7 12 6-1 4-4 5-8 5H23c-4 0-7-1-8-5z" fill="${J}"/>
    <path d="M26 45c5 1 8-1 10-5h24c2 4 5 6 10 5-1 3-3 4-7 4H33c-4 0-6-1-7-4z" fill="${J}"/>
    <path d="M40 40q4-5 8-5t8 5z" fill="${R}"/><path d="M48 35v-4" fill="none"/>
    <path d="M32 78V64M64 78V64" fill="none"/>` },
  东望洋: { sky: M, body: `
    <path d="M44 31L6 20v20zM52 31l38-11v20z" fill="${Y}" stroke="none"/>
    <path d="M0 96V78q22-16 48-14t48 14v18z" fill="${D}"/>
    <path d="M39 72l4-34h10l4 34z" fill="${P}"/><path d="M42.200 46h11.600M41.200 55h13.600M40.100 64h15.800" fill="none" stroke="${Y}" stroke-width="3.500"/>
    <path d="M39 72l4-34h10l4 34z" fill="none"/><path d="M40 34.500h16V38H40z" fill="${I}"/><path d="M43 26h10v8.500H43z" fill="${Y}"/><path d="M48 26v8.500" fill="none" stroke-width="1.3"/>
    <path d="M42 26c1-6 11-6 12 0z" fill="${R}"/><path d="M48 21v-4" fill="none"/>` },
  官也街: { sky: J, body: `
    <path d="M0 76h96v20H0z" fill="${M}" stroke="none"/><path d="M6 76h84M30 84h36M38 90h20" fill="none"/>
    <path d="M14 36h22v40H14z" fill="${Y}"/><path d="M36 30h24v46H36z" fill="${P}"/><path d="M60 38h22v38H60z" fill="${R}"/>
    <path d="M12 33h26v4H12zM34 26h28v5H34zM58 35h26v4H58z" fill="${P}"/>
    <path d="M19 54v-8a2.500 2.500 0 0 1 5 0v8zM27 54v-8a2.500 2.500 0 0 1 5 0v8z" fill="${D}"/>
    <path d="M41 52V42a2.500 2.500 0 0 1 5 0v10zM50 52V42a2.500 2.500 0 0 1 5 0v10z" fill="${J}"/>
    <path d="M65 55v-8a2.500 2.500 0 0 1 5 0v8zM73 55v-8a2.500 2.500 0 0 1 5 0v8z" fill="${Y}"/>
    <path d="M14 60h22l3 5H11zM36 58h24l3 6H33zM60 61h22l3 5H57z" fill="${R}"/><path d="M19 60l-2 5M25 60v5M31 60l2 5M42 58l-1.500 6M48 58v6M54 58l1.500 6M65 61l-2 5M71 61v5M77 61l2 5" fill="none" stroke="${P}" stroke-width="2"/>
    <path d="M18 76V67h14v9zM42 76V66h12v10zM64 76v-8h14v8z" fill="${I}" stroke="none"/>` },
  黑沙: { sky: M, body: `
    <circle cx="64" cy="36" r="8" fill="${Y}"/>
    <path d="M30 30q3.500-4 7 0 3.500-4 7 0M44 40q3-3.500 6 0 3-3.500 6 0" fill="none"/>
    <path d="M0 54h96v42H0z" fill="${J}" stroke="none"/><path d="M0 54h96" fill="none"/>${waves(61, P)}
    <path d="M0 96V80q26-10 50-3t46-2v21z" fill="${I}"/><path d="M4 80.500q24-9 44-3.500t46-1.500" fill="none" stroke="${P}" stroke-width="2.600"/>
    <path d="M18 82V50" fill="none" stroke-width="3"/><path d="M18 28l9 14h-4l8 12h-5l6 9H4l6-9H5l8-12H9z" fill="${D}"/>` },
  议事亭: { sky: M, body: `
    <path d="M0 72h96v24H0z" fill="${P}" stroke="none"/>
    <path d="M4 75q6-5 12 0t12 0 12 0 12 0 12 0 12 0 12 0v4q-6 5-12 0t-12 0-12 0-12 0-12 0-12 0-12 0zM4 85q6-5 12 0t12 0 12 0 12 0 12 0 12 0 12 0v4q-6 5-12 0t-12 0-12 0-12 0-12 0-12 0-12 0z" fill="${I}" stroke="none"/>
    <path d="M18 42h60v30H18z" fill="${P}"/><path d="M34 42l14-11 14 11z" fill="${Y}"/><path d="M15 40h66v4H15z" fill="${P}"/>
    <path d="M48 31V18" fill="none"/><path d="M48 18h11l-3 3.500 3 3.500H48z" fill="${R}"/>
    <path d="M22 58v-8h7v8zM33 58v-8h7v8zM44.500 58v-8h7v8zM56 58v-8h7v8zM67 58v-8h7v8z" fill="${J}"/>
    <path d="M18 61h60" fill="none" stroke-width="1.3"/><path d="M43.500 72v-6a4.500 4.500 0 0 1 9 0v6z" fill="${I}" stroke="none"/>
    <path d="M24 72v-6h6v6zM66 72v-6h6v6z" fill="${I}" stroke="none"/>` },
  龙环葡韵: { sky: P, body: `
    <path d="M0 74h96v22H0z" fill="${J}" stroke="none"/>${waves(80, P)}
    <path d="M13 74V58m0-2a7 8 0 1 0 .1 0" fill="${D}"/><path d="M84 74V60m0-2a7 9 0 1 0 .1 0" fill="${D}"/>
    <path d="M22 48h52v26H22z" fill="${M}"/><path d="M17 48l10-15h42l10 15z" fill="${R}"/><path d="M44 33v-5h8v5" fill="${P}"/>
    <path d="M27 74V60a4.500 4.500 0 0 1 9 0v14zM43.500 74V60a4.500 4.500 0 0 1 9 0v14zM60 74V60a4.500 4.500 0 0 1 9 0v14z" fill="${P}"/>
    <path d="M22 52.500h52" fill="none" stroke="${P}" stroke-width="3"/><path d="M22 48h52v26H22z" fill="none"/>
    <path d="M31.500 74V62M48 74V62M64.500 74V62" fill="none" stroke-width="1.3"/>` },
  松山: { sky: J, body: `
    <circle cx="66" cy="32" r="9" fill="${Y}"/><path d="M0 96V66q20-18 44-10t52 8v32z" fill="${M}"/>
    <path d="M40 96q4-14-6-18t6-14" fill="none" stroke="${P}" stroke-width="5"/>
    <path d="M28 70V56M58 78V62M76 82V70" fill="none" stroke-width="3"/>
    <path d="M28 24l10 16h-5l8 13H15l8-13h-5zM58 38l8 12h-4l7 11H47l7-11h-4zM76 52l7 10h-3l5 9H67l5-9h-3z" fill="${D}"/>` },
};

// 自己起名的桌子：杏仁饼模样，中间盖第一个字
function generic(name) {
  const petals = Array.from({ length: 12 }, (_, i) => `<circle cx="${48 + 29 * Math.cos((i * Math.PI) / 6)}" cy="${48 + 29 * Math.sin((i * Math.PI) / 6)}" r="8.500" fill="${Y}"/>`).join('');
  const ch = [...name][0] ?? '桌';
  const safe = ch.replace(/[<>&"']/g, '');
  return { sky: M, body: `${petals}<circle cx="48" cy="48" r="27" fill="${Y}"/><circle cx="48" cy="48" r="22" fill="none" stroke-width="1.3"/><text x="48" y="49" text-anchor="middle" dominant-baseline="central" font-family="var(--display)" font-size="30" fill="${I}" stroke="none">${safe}</text>` };
}

let uid = 0;
const frame = (a, id) => `
  <circle cx="48" cy="48" r="47" fill="${I}"/><circle cx="48" cy="48" r="44.500" fill="${Y}"/>
  <circle cx="48" cy="48" r="41" fill="${I}"/><circle cx="48" cy="48" r="39.500" fill="${a.sky}"/>
  <clipPath id="${id}"><circle cx="48" cy="48" r="39.500"/></clipPath>
  <g clip-path="url(#${id})" stroke="${I}" stroke-width="1.8" stroke-linejoin="round" stroke-linecap="round">${a.body}</g>`;

const esc = (t) => t.replace(/[&<>"']/g, (c) => `&#${c.charCodeAt(0)};`);

// 大号罐盖：边圈上印字，上半圈桌名，下半圈牌子和端口号
export function bigLid(name, { top = name, bottom = 'MUST POKER 6878' } = {}) {
  const id = `big${++uid}`, a = ART[name] ?? generic(name);
  const text = (arc, t) => `<text font-family="var(--display)" font-size="7.200" letter-spacing="1.100" fill="${I}" stroke="none"><textPath href="#${id}${arc}" startOffset="50%" text-anchor="middle">${esc(t)}</textPath></text>`;
  return svg(`
    <circle cx="48" cy="48" r="47.500" fill="${I}"/><circle cx="48" cy="48" r="46" fill="${Y}"/>
    <circle cx="48" cy="48" r="44" fill="none" stroke="${I}" stroke-width=".8"/>
    <circle cx="48" cy="48" r="34.800" fill="${I}"/><circle cx="48" cy="48" r="33.400" fill="${a.sky}"/>
    <path id="${id}a" d="M10.800 48a37.200 37.200 0 0 1 74.400 0" fill="none"/><path id="${id}b" d="M5.800 48a42.200 42.200 0 0 0 84.400 0" fill="none"/>
    ${text('a', top)}${text('b', bottom)}
    <path d="M6.600 48l2.800-3.600 2.800 3.600-2.800 3.600zM83.800 48l2.800-3.600 2.800 3.600-2.800 3.600z" fill="${R}" stroke="none"/>
    <clipPath id="${id}"><circle cx="48" cy="48" r="39.500"/></clipPath>
    <g transform="translate(48 48) scale(.8456) translate(-48 -48)"><g clip-path="url(#${id})" stroke="${I}" stroke-width="1.8" stroke-linejoin="round" stroke-linecap="round">${a.body}</g></g>`, '0 0 96 96', 'lid big');
}

export function lid(name, cls = '') {
  const id = `lid${++uid}`;
  return svg(frame(ART[name] ?? generic(name), id), '0 0 96 96', `lid ${cls}`);
}

// 台面中央的印花：一圈双线边圈 + 一枚地标线稿，都只用台面的深色
export const ring = () => svg('<circle cx="48" cy="48" r="47" fill="none" stroke-width="1"/><circle cx="48" cy="48" r="44.600" fill="none" stroke-width=".6"/>', '0 0 96 96', 'watermark');
export function landmark(name) {
  const a = ART[name] ?? generic(name), id = `lm${++uid}`;
  const body = a.body.replace(/fill="(?!none)[^"]*"/g, 'fill="none"').replace(/stroke="[^"]*"/g, '').replace(/stroke-width="[^"]*"/g, '');
  return svg(`<clipPath id="${id}"><circle cx="48" cy="48" r="39.500"/></clipPath><g clip-path="url(#${id})" stroke-width="1.700" stroke-linejoin="round" stroke-linecap="round" fill="none">${body}</g>`, '8 8 80 80', 'landmark');
}

export const PLACES = Object.keys(ART);

// ---- 花色 ----
const SUIT = [
  '<path d="M12 2.600a4.700 4.700 0 0 1 3.900 7.300 4.700 4.700 0 1 1-2.900 8.100c.2 1.700.8 2.900 1.900 3.900H9.100c1.100-1 1.700-2.200 1.900-3.900a4.700 4.700 0 1 1-2.900-8.100A4.700 4.700 0 0 1 12 2.600z"/>',
  '<path d="M12 1.800l7.600 10.200L12 22.200 4.400 12z"/>',
  '<path d="M12 21.400C5.600 15.900 2.200 12.300 2.200 8.300A5 5 0 0 1 7.200 3.200c2 0 3.800 1.100 4.800 2.900 1-1.800 2.800-2.900 4.800-2.900a5 5 0 0 1 5 5.100c0 4-3.400 7.600-9.800 13.100z"/>',
  '<path d="M12 2c5 4.700 9 8.400 9 12.300a4.600 4.600 0 0 1-8 3.200c.2 2 .9 3.300 2.200 4.400H8.800c1.300-1.100 2-2.400 2.200-4.400a4.600 4.600 0 0 1-8-3.200C3 10.400 7 6.700 12 2z"/>',
];
export const suitSvg = (s, cls = '') => svg(SUIT[s], '0 0 24 24', `suit ${cls}`);

// ---- 牌背 ----
const DIAMONDS = Array.from({ length: 7 }, (_, r) => Array.from({ length: r % 2 ? 4 : 5 }, (_, c) => {
  const x = 9 + c * 8 + (r % 2 ? 4 : 0), y = 11 + r * 8;
  return `M${x} ${y - 3}l2.600 3-2.600 3-2.600-3z`;
}).join('')).join('');
export const backArt = () => svg(`<rect x="4" y="4" width="42" height="62" rx="4" fill="none" stroke="${M}" stroke-width="1.800"/><path d="${DIAMONDS}" fill="${M}" opacity=".55"/><circle cx="25" cy="35" r="11" fill="${I}" stroke="${M}" stroke-width="1.800"/><g transform="translate(16.600 26.400) scale(.7)" fill="${M}">${SUIT[3]}</g>`, '0 0 50 70');

// ---- 图标：24 格，2 px 描边，圆头 ----
const ICON = {
  bot: '<rect x="4" y="8" width="16" height="11" rx="3"/><path d="M12 8V4M9 4h6M8.500 13v1.500M15.500 13v1.500M2 12v4M22 12v4"/>',
  eye: '<path d="M2 12s3.600-6.500 10-6.500S22 12 22 12s-3.600 6.500-10 6.500S2 12 2 12z"/><circle cx="12" cy="12" r="2.800"/>',
  eyeoff: '<path d="M3 3l18 18M9.500 5.900A9.700 9.700 0 0 1 12 5.500C18.400 5.500 22 12 22 12a17 17 0 0 1-3.200 3.900M6.200 7.600A17.400 17.400 0 0 0 2 12s3.600 6.500 10 6.500c1.600 0 3-.4 4.300-1"/>',
  plus: '<path d="M12 5v14M5 12h14"/>',
  close: '<path d="M6 6l12 12M18 6L6 18"/>',
  out: '<path d="M14 4H6a2 2 0 0 0-2 2v12a2 2 0 0 0 2 2h8M10 12h11M17 8l4 4-4 4"/>',
  sound: '<path d="M4 9.500v5h3.500L12 18.500v-13L7.500 9.500zM15.500 9a4 4 0 0 1 0 6M18 6.500a8 8 0 0 1 0 11"/>',
  mute: '<path d="M4 9.500v5h3.500L12 18.500v-13L7.500 9.500zM16 9.500l5 5M21 9.500l-5 5"/>',
  packet: '<path d="M3.500 7.500L12 3l8.500 4.500v9L12 21l-8.500-4.500zM3.500 7.500L12 12l8.500-4.500M12 12v9M7.700 5.300l8.500 4.500"/>',
  chat: '<path d="M4 5h16v11H11l-5 4v-4H4z"/>',
  trophy: '<path d="M7 4h10v5a5 5 0 0 1-10 0zM7 5H3.500v1.500A3.500 3.500 0 0 0 7 10M17 5h3.500v1.500A3.500 3.500 0 0 1 17 10M12 14v4M8 20h8"/>',
  hall: '<path d="M4 10l8-6 8 6v10H4zM10 20v-6h4v6"/>',
  user: '<circle cx="12" cy="8" r="4"/><path d="M4 20.500c1-4 4-6 8-6s7 2 8 6"/>',
  help: '<circle cx="12" cy="12" r="9"/><path d="M9.500 9.500a2.600 2.600 0 1 1 3.700 2.400c-.9.500-1.200 1-1.200 2M12 17v.2"/>',
  link: '<path d="M10 14a4 4 0 0 0 5.700 0l3-3a4 4 0 0 0-5.700-5.700l-1 1M14 10a4 4 0 0 0-5.700 0l-3 3a4 4 0 0 0 5.700 5.700l1-1"/>',
  pause: '<path d="M8 5v14M16 5v14"/>', play: '<path d="M7 5l12 7-12 7z"/>',
  trash: '<path d="M4 7h16M9 7V4h6v3M6.500 7l1 13h9l1-13"/>',
  wifi: '<path d="M2.500 9a14 14 0 0 1 19 0M6 12.700a9 9 0 0 1 12 0M9.300 16.200a4.200 4.200 0 0 1 5.400 0M12 19.500v.1"/>',
  check: '<path d="M5 12.500l4.500 4.500L19 7.500"/>',
  copy: '<rect x="9" y="9" width="11" height="11" rx="2"/><path d="M15 9V6a2 2 0 0 0-2-2H6a2 2 0 0 0-2 2v7a2 2 0 0 0 2 2h3"/>',
  down: '<path d="M6 9l6 6 6-6"/>',
  save: '<path d="M12 4v11M7 10.500l5 5 5-5M4 20h16"/>',
  swap: '<path d="M4 8.500h14M14.500 5l3.500 3.500L14.500 12M20 15.500H6M9.500 12L6 15.500 9.500 19"/>',
  danmu: '<path d="M3 6h11M18 6h3M3 12h4M11 12h10M3 18h9M16 18h5"/>',
  danmuoff: '<path d="M3 6h11M18 6h3M3 12h4M15 12h6M3 18h7M16 18h5M4 3l16 18"/>',
  full: '<path d="M4 9V4h5M20 9V4h-5M4 15v5h5M20 15v5h-5"/>',
};
export const icon = (name, cls = '') => svg(ICON[name], '0 0 24 24', `icon ${cls}`);

export function chipIcon() {
  return svg(`<circle cx="12" cy="12" r="10.500" fill="${R}" stroke="${I}" stroke-width="1.600"/><circle cx="12" cy="12" r="6" fill="${P}" stroke="${I}" stroke-width="1.300"/><path d="M12 1.500v4.300M12 18.200v4.300M1.500 12h4.300M18.200 12h4.300M4.600 4.600l3 3M16.400 16.400l3 3M19.400 4.600l-3 3M7.600 16.400l-3 3" stroke="${P}" stroke-width="2.600"/>`, '0 0 24 24', 'chip');
}

export const brandMark = () => svg(`<rect x="2" y="2" width="44" height="44" rx="11" fill="${Y}" stroke="${I}" stroke-width="3"/><rect x="6.500" y="6.500" width="35" height="35" rx="7.500" fill="none" stroke="${I}" stroke-width="1.500"/><path d="M11 33V16.500l7.600 9.600 7.600-9.600V33" fill="none" stroke="${I}" stroke-width="5" stroke-linejoin="round" stroke-linecap="round"/><path d="M36 17.500c2.800 2.700 4.600 4.500 4.600 6.600a2.500 2.500 0 0 1-3.700 2.200c.1 1 .5 1.700 1.100 2.300h-4c.6-.6 1-1.300 1.100-2.300a2.500 2.500 0 0 1-3.700-2.200c0-2.100 1.800-3.900 4.600-6.600z" fill="${R}" transform="translate(-.6 2)"/>`, '0 0 48 48', 'brandmark');

export const empty = () => h('div', { class: 'empty-art' }, lid('大三巴'));
