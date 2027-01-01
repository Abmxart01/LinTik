(() => {
'use strict';
const $ = id => document.getElementById(id);
const token = location.hash.slice(1) || sessionStorage.getItem('lintik-token') || '';
if (location.hash) { sessionStorage.setItem('lintik-token', token); history.replaceState(null, '', '/editor'); }
const TYPES = ['chat', 'gift', 'follow', 'likes', 'viewers', 'player', 'queue', 'nowplaying', 'donation', 'goal', 'leaderboard', 'greeting', 'ticker'];
// Marks a setting edited by uploading a picture.
const IMAGE = Symbol('image');
const IMAGE_SETTINGS = [['image', 'Gambar notifikasi (PNG, JPG, GIF, WEBP, maks 5 MB)', IMAGE], ['show_text', 'Tampilkan teks di bawah gambar', true]];
const SETTINGS = {
  chat: [['max_messages', 'Max messages', 12], ['ttl_sec', 'Hide after (s, 0 = never)', 0], ['show_gifts', 'Show gifts (true/false)', 'true'], ['show_avatar', 'Show avatar (true/false)', 'true']],
  gift: [...IMAGE_SETTINGS, ['duration_sec', 'Duration (s)', 5], ['min_coins', 'Minimum coins', 0]],
  follow: [...IMAGE_SETTINGS, ['duration_sec', 'Duration (s)', 5]],
  ticker: [['text', 'Running text', 'Selamat datang di LIVE! Ketik !play judul lagu untuk request'], ['speed', 'Speed (pixels per second)', 120]],
  greeting: [['text', 'Text ({name} = TikTok name)', 'Halo, {name}!'], ['delay_sec', 'Wait after join (s)', 3], ['duration_sec', 'Duration (s)', 4]],
  likes: [['label', 'Label', 'Likes']], viewers: [['label', 'Label', 'Viewers']],
  queue: [['max_items', 'Max items', 5], ['show_done', 'Tampilkan yang sudah selesai', false], ['max_done', 'Jumlah selesai ditampilkan', 3]], player: [], nowplaying: [],
  donation: [...IMAGE_SETTINGS, ['duration_sec', 'Duration (s)', 7], ['min_amount', 'Minimum amount (Rp)', 0], ['show_message', 'Show message (true/false)', 'true']],
  goal: [['kind', 'Count (donation/coins/follows/likes)', 'donation'], ['target', 'Target', 100000], ['label', 'Label', 'Target']],
  leaderboard: [['kind', 'Rank by (donation/coins/likes)', 'donation'], ['max_items', 'Max items', 5], ['label', 'Label', '']]
};
let cfg, name, selected, dirty = false, scale = 1;

const profile = () => cfg.profiles[name];
const widget = () => profile().widgets.find(w => w.id === selected);
function status(text, bad) { $('status').textContent = text; $('status').className = bad ? 'bad' : ''; }
function el(tag, props = {}) { return Object.assign(document.createElement(tag), props); }

function push() { $('preview').contentWindow.postMessage({ config: cfg, profile: name }, location.origin); }
function changed() { dirty = true; status('Unsaved changes'); push(); }

async function api(path, body) {
  const r = await fetch(path, { method: 'POST', headers: { 'X-LinTik-Token': token }, body: typeof body === 'string' ? body : JSON.stringify(body) });
  const j = await r.json();
  if (!r.ok) throw new Error(j.error || r.statusText);
  return j;
}

function fit() {
  const main = document.querySelector('main'), p = profile();
  scale = Math.min((main.clientWidth - 40) / p.width, (main.clientHeight - 40) / p.height);
  Object.assign($('canvas').style, { width: p.width + 'px', height: p.height + 'px', transform: `scale(${scale})`,
    left: (main.clientWidth - p.width * scale) / 2 + 'px', top: (main.clientHeight - p.height * scale) / 2 + 'px' });
}

function boxes() {
  $('boxes').replaceChildren(...profile().widgets.filter(w => w.visible).map(w => {
    const b = el('div', { className: 'box' + (w.id === selected ? ' sel' : ''), title: w.id });
    b.dataset.id = w.id;
    const grip = el('i');
    b.append(grip);
    const place = () => Object.assign(b.style, { left: w.x + 'px', top: w.y + 'px', width: w.w + 'px', height: w.h + 'px', zIndex: w.z });
    place();
    b.onpointerdown = e => {
      e.preventDefault();
      if (selected !== w.id) { selected = w.id; for (const o of $('boxes').children) o.classList.toggle('sel', o === b); layers(); inspector(); }
      b.setPointerCapture(e.pointerId);
      const start = { px: e.clientX, py: e.clientY, x: w.x, y: w.y, w: w.w, h: w.h }, sizing = e.target === grip;
      b.onpointermove = m => {
        const dx = Math.round((m.clientX - start.px) / scale), dy = Math.round((m.clientY - start.py) / scale);
        if (sizing) { w.w = Math.max(40, Math.min(7680, start.w + dx)); w.h = Math.max(40, Math.min(7680, start.h + dy)); }
        else { w.x = start.x + dx; w.y = start.y + dy; }
        place(); geometry(); changed();
      };
      b.onpointerup = () => { b.onpointermove = null; };
    };
    return b;
  }));
}

function layers() {
  const list = [...profile().widgets].sort((a, b) => b.z - a.z);
  $('layers').replaceChildren(...list.map(w => {
    const row = el('div', { className: 'layer' + (w.id === selected ? ' sel' : '') });
    const vis = el('input', { type: 'checkbox', checked: w.visible, title: 'Visible' });
    vis.onclick = e => e.stopPropagation();
    vis.onchange = () => { w.visible = vis.checked; changed(); boxes(); };
    const up = el('button', { textContent: '▲', title: 'Bring forward' }), down = el('button', { textContent: '▼', title: 'Send backward' }), del = el('button', { textContent: '×', title: 'Remove widget' });
    const move = d => e => { e.stopPropagation(); w.z += d; changed(); all(); };
    up.onclick = move(1); down.onclick = move(-1);
    del.onclick = e => { e.stopPropagation(); profile().widgets = profile().widgets.filter(x => x !== w); if (selected === w.id) selected = profile().widgets[0]?.id; changed(); all(); };
    row.append(vis, el('span', { textContent: w.id }), up, down, del);
    row.onclick = () => { selected = w.id; all(); };
    return row;
  }));
}

function geometry() {
  const w = widget();
  for (const i of $('geom').querySelectorAll('input')) if (w && document.activeElement !== i) i.value = w[i.dataset.k];
}

function inspector() {
  const w = widget();
  $('geom').replaceChildren(...(w ? ['x', 'y', 'w', 'h', 'z'] : []).map(k => {
    const input = el('input', { type: 'number', value: w[k] });
    input.dataset.k = k;
    input.onchange = () => { const v = Math.round(Number(input.value) || 0); w[k] = k === 'w' || k === 'h' ? Math.max(40, Math.min(7680, v)) : v; changed(); boxes(); geometry(); };
    const label = el('label', { textContent: k.toUpperCase() });
    label.append(input);
    return label;
  }));
  $('wsettings').replaceChildren(...(w ? SETTINGS[w.type] : []).map(([k, text, def]) => {
    if (def === IMAGE) return imageSetting(w, k, text);
    const check = typeof def === 'boolean';
    const input = el('input', check ? { type: 'checkbox', checked: String(w.settings[k] ?? def) === 'true' } : { value: w.settings[k] ?? def });
    input.onchange = () => { w.settings[k] = check ? input.checked : input.value; changed(); };
    const label = el('label', { textContent: text });
    label.append(input);
    return label;
  }));
  $('wurl').value = w ? `${location.origin}/overlay?profile=${encodeURIComponent(name)}&widget=${encodeURIComponent(w.id)}` : '';
  showCss();
}

function imageSetting(w, k, text) {
  const pick = el('input', { type: 'file', accept: 'image/png,image/jpeg,image/gif,image/webp' });
  pick.onchange = async () => {
    const file = pick.files[0];
    if (!file) return;
    try {
      const r = await fetch('/api/media', { method: 'POST', headers: { 'X-LinTik-Token': token }, body: file });
      const out = await r.json();
      if (!r.ok) throw new Error(out.error);
      w.settings[k] = out.url; changed(); all();
    } catch (e) { status(e.message, true); }
  };
  const label = el('label', { textContent: text });
  label.append(pick);
  if (w.settings[k]) {
    const remove = el('button', { textContent: 'Hapus gambar' });
    remove.onclick = () => { delete w.settings[k]; changed(); all(); };
    label.append(el('img', { src: w.settings[k], width: 80 }), remove);
  }
  return label;
}

// --- CSS editor ---
function cssTarget() { return $('scope').value === 'global' ? [profile(), 'global_css'] : [widget(), 'css']; }
function highlight() {
  const esc = s => s.replace(/&/g, '&amp;').replace(/</g, '&lt;');
  const re = /(\/\*[\s\S]*?(?:\*\/|$))|("(?:\\.|[^"\\\n])*"?|'(?:\\.|[^'\\\n])*'?)|([^{};\/"']+)(?=\{)|([-\w]+)(?=\s*:)|(#[0-9a-fA-F]{3,8}\b|\b\d+(?:\.\d+)?(?:px|em|rem|%|s|ms|vh|vw|deg)?)/g;
  const src = $('css').value;
  let out = '', last = 0;
  for (const m of src.matchAll(re)) {
    const cls = m[1] ? 'c' : m[2] ? 's' : m[3] ? 'sel-t' : m[4] ? 'p' : 'n';
    out += esc(src.slice(last, m.index)) + `<span class="${cls}">${esc(m[0])}</span>`;
    last = m.index + m[0].length;
  }
  $('hl').innerHTML = out + esc(src.slice(last)) + '\n';
  $('hl').scrollTop = $('css').scrollTop; $('hl').scrollLeft = $('css').scrollLeft;
}
let timer;
async function validate() {
  try {
    const { errors } = await api('/api/validate', { css: $('css').value });
    $('errors').textContent = errors.map(e => `Line ${e.line}: ${e.message}`).join('\n');
    return errors.length === 0;
  } catch (e) { $('errors').textContent = e.message; return false; }
}
function showCss() {
  const [obj, key] = cssTarget();
  $('css').disabled = !obj;
  $('css').value = obj ? obj[key] : '';
  $('errors').textContent = '';
  highlight();
}
function setCss(text) {
  const [obj, key] = cssTarget();
  if (!obj) return;
  obj[key] = text; $('css').value = text;
  highlight(); changed(); clearTimeout(timer); timer = setTimeout(validate, 300);
}
$('css').oninput = () => setCss($('css').value);
$('css').onscroll = () => { $('hl').scrollTop = $('css').scrollTop; $('hl').scrollLeft = $('css').scrollLeft; };
$('css').onkeydown = e => {
  if (e.key === 'Tab' && !e.shiftKey) { e.preventDefault(); $('css').setRangeText('  ', $('css').selectionStart, $('css').selectionEnd, 'end'); setCss($('css').value); }
};
$('scope').onchange = showCss;
$('css-reset').onclick = () => setCss('');
$('theme').onchange = () => { profile().theme = $('theme').value; changed(); };
$('theme-save').onclick = () => {
  const n = prompt('Theme name');
  if (!n || ['default', 'minimal', 'none'].includes(n)) return;
  cfg.themes[n] = $('css').value; profile().theme = n; changed(); all();
};

// --- files ---
function download(filename, text, type) {
  const a = el('a', { href: URL.createObjectURL(new Blob([text], { type })), download: filename });
  a.click(); setTimeout(() => URL.revokeObjectURL(a.href), 1000);
}
function pick(accept, done) {
  const f = $('file');
  f.accept = accept; f.value = '';
  f.onchange = async () => { const file = f.files[0]; if (file && file.size < 1e6) done(await file.text()); else status('File must be under 1 MB', true); };
  f.click();
}
$('css-export').onclick = () => download(`lintik-${$('scope').value === 'global' ? 'global' : selected}.css`, $('css').value, 'text/css');
$('css-import').onclick = () => pick('.css,text/css', setCss);
$('export').onclick = () => download('lintik-overlay.json', JSON.stringify(cfg, null, 2), 'application/json');
$('import').onclick = () => pick('.json,application/json', async text => {
  try {
    const next = JSON.parse(text);
    if (!next.profiles || !next.profiles[next.active_profile]) throw new Error('Not a LinTik overlay file');
    await api('/api/overlay', next);   // the server validates before accepting
    await load();
    status('Imported');
  } catch (e) { status(e.message, true); }
});

// --- profiles ---
function newProfile(copy) {
  const n = prompt('Profile name');
  if (!n || cfg.profiles[n]) return;
  cfg.profiles[n] = copy ? structuredClone(profile()) : { width: 1080, height: 1920, theme: 'default', global_css: '', widgets: [] };
  name = n; selected = profile().widgets[0]?.id; changed(); all();
}
$('p-new').onclick = () => newProfile(false);
$('p-dup').onclick = () => newProfile(true);
$('p-del').onclick = () => {
  if (name === cfg.active_profile) return status('The active profile cannot be deleted', true);
  delete cfg.profiles[name]; name = cfg.active_profile; selected = profile().widgets[0]?.id; changed(); all();
};
$('p-use').onclick = () => { cfg.active_profile = name; changed(); all(); };
$('profile').onchange = () => { name = $('profile').value; selected = profile().widgets[0]?.id; push(); all(); };
for (const id of ['cw', 'ch']) $(id).onchange = () => {
  profile()[id === 'cw' ? 'width' : 'height'] = Math.max(16, Math.min(7680, Math.round(Number($(id).value) || 16))); changed(); fit();
};
$('add-type').replaceChildren(...TYPES.map(t => el('option', { textContent: t })));
$('add').onclick = () => {
  const type = $('add-type').value;
  let id = type, n = 2;
  while (profile().widgets.some(w => w.id === id)) id = `${type}-${n++}`;
  profile().widgets.push({ id, type, x: 40, y: 40, w: 420, h: 200, z: 2, visible: true, css: '', settings: {} });
  selected = id; changed(); all();
};
for (const b of document.querySelectorAll('[data-test]')) b.onclick = () => {
  const kind = b.dataset.test;
  $('preview').contentWindow.postMessage({ event: { kind, user: 'Preview viewer', text: kind === 'gift' ? 'Rose' : 'This is a preview message', count: 5, value: kind === 'donation' ? 25000 : 5 } }, location.origin);
};

async function save() {
  try { await api('/api/overlay', cfg); dirty = false; status('Saved'); }
  catch (e) { status(e.message, true); }
}
$('save').onclick = save;
addEventListener('keydown', e => { if ((e.ctrlKey || e.metaKey) && e.key === 's') { e.preventDefault(); save(); } });
addEventListener('beforeunload', e => { if (dirty) e.preventDefault(); });
addEventListener('resize', () => cfg && fit());
addEventListener('message', m => { if (m.origin === location.origin && m.data?.ready && cfg) push(); });

function all() {
  $('profile').replaceChildren(...Object.keys(cfg.profiles).map(n => el('option', { value: n, textContent: n + (n === cfg.active_profile ? ' (active)' : ''), selected: n === name })));
  $('theme').replaceChildren(...['default', 'minimal', 'none', ...Object.keys(cfg.themes)].map(t => el('option', { value: t, textContent: `Theme: ${t}`, selected: t === profile().theme })));
  $('cw').value = profile().width; $('ch').value = profile().height;
  fit(); boxes(); layers(); inspector(); push();
}
async function load() {
  const s = await (await fetch('/api/state', { cache: 'no-store' })).json();
  cfg = s.overlay; name = cfg.active_profile; selected = profile().widgets[0]?.id; dirty = false;
  $('url').value = `${location.origin}/overlay`;
  all();
  status(token ? '' : 'Read only: open this editor from LinTik to save', !token);
}
load();
})();
