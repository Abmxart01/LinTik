// LinTik public overlay. All viewer-supplied text goes in through textContent.
(() => {
'use strict';
const q = new URLSearchParams(location.search);
const only = q.get('widget');
const editing = q.has('editor');
let profileName = q.get('profile');
const stage = document.getElementById('stage');

const BASE = ':host{display:block;width:100%;height:100%;overflow:hidden}*{box-sizing:border-box}';
const THEMES = {
  default: `
:host{font:28px/1.3 system-ui,sans-serif;color:#fff}
.chat-container{display:flex;flex-direction:column;justify-content:flex-end;height:100%;gap:8px}
.chat-message{display:flex;gap:10px;align-items:flex-start;background:rgba(14,16,20,.72);border-radius:6px;padding:8px 12px}
.chat-avatar{width:36px;height:36px;border-radius:50%;flex:none;background:#3a404c;display:flex;align-items:center;justify-content:center;font-size:18px;object-fit:cover}
.chat-username{font-weight:700;color:#7fd4c1;margin-right:8px}
.chat-text{overflow-wrap:anywhere}
.gift-notification,.follow-notification,.greeting{background:rgba(14,16,20,.85);border-left:6px solid #f2b84b;border-radius:6px;padding:14px 18px}
.follow-notification,.greeting{border-left-color:#7fd4c1}
.viewer-counter,.like-counter{display:inline-block;background:rgba(14,16,20,.72);border-radius:6px;padding:10px 16px;font-weight:700}
.now-playing,.music-player,.music-queue{background:rgba(14,16,20,.78);border-radius:6px;padding:12px 16px}
.alert-box{display:flex;flex-direction:column;height:100%}
.alert-image{flex:1;min-height:0;width:100%;object-fit:contain}
.ticker{overflow:hidden;white-space:nowrap;background:rgba(14,16,20,.78);border-radius:6px;padding:8px 0}
.ticker-text{display:inline-block;padding-left:100%;animation:ticker linear infinite}
@keyframes ticker{to{transform:translateX(-100%)}}
.music-cover{float:left;width:96px;height:54px;object-fit:cover;border-radius:4px;margin-right:12px}
.now-playing,.music-player{padding-top:8px;padding-bottom:8px}
.now-playing .music-lyric{white-space:nowrap;overflow:hidden;text-overflow:ellipsis;font-size:.75em;line-height:1.2;padding-top:0}
.music-lyric{clear:both;padding-top:2px;text-align:center;font-size:.75em;line-height:1.2}
.music-queue ol{margin:6px 0 0;padding-left:1.4em}
.queue-tag{display:inline-block;font-size:.7em;padding:0 .5em;border:1px solid currentColor;border-radius:4px;opacity:.85}
.queue-tag.playing{color:#9fd6a8}.queue-tag.waiting{color:#d9cfa8}.queue-tag.done{color:#a9b4bd}.queue-tag.cooldown{color:#9cc4e4}
.queue-done{opacity:.65}
.donation-notification{background:rgba(14,16,20,.9);border-left:6px solid #f2b84b;border-radius:6px;padding:14px 18px}
.donation-amount{font-weight:700;color:#f2b84b}
.donation-message{overflow-wrap:anywhere}
.goal-bar,.leaderboard{background:rgba(14,16,20,.78);border-radius:6px;padding:10px 16px}
.goal-track{height:16px;background:#2a2e37;border-radius:8px;overflow:hidden;margin-top:6px}
.goal-fill{height:100%;background:#4fb8a3}
.leaderboard ol{margin:6px 0 0;padding-left:1.4em}
.muted{opacity:.65;font-size:.75em}`,
  minimal: `
:host{font:28px/1.3 system-ui,sans-serif;color:#fff;text-shadow:0 1px 3px #000,0 0 2px #000}
.chat-container{display:flex;flex-direction:column;justify-content:flex-end;height:100%;gap:4px}
.chat-avatar{display:none}
.chat-username{font-weight:700;margin-right:8px}
.chat-message{display:flex}
.chat-message>div{min-width:0;overflow-wrap:anywhere}
.music-queue ol,.leaderboard ol{margin:0;padding-left:1.4em}
.goal-track{height:12px;background:#0008}
.goal-fill{height:100%;background:#fff}
.muted{opacity:.7;font-size:.75em}`,
  none: ''
};

let config, profile, music = { queue: [], now: null }, stats = { viewers: 0, likes: 0 };
let session = { rupiah: 0, coins: 0, follows: 0, top_rupiah: [], top_coins: [], top_likes: [] };
let lyric = ''; // the line being sung
const widgets = new Map();

function el(tag, cls, text) {
  const e = document.createElement(tag);
  if (cls) e.className = cls;
  if (text !== undefined) e.textContent = text;
  return e;
}
const rupiah = n => 'Rp' + Number(n).toLocaleString('id-ID');
const amount = (kind, n) => kind === 'donation' ? rupiah(n) : Number(n).toLocaleString('id-ID') + (kind === 'coins' ? ' coins' : '');
const opt = (w, k, d) => (w.settings && w.settings[k] !== undefined && w.settings[k] !== '' ? w.settings[k] : d);

function themeCss(name) {
  if (Object.hasOwn(THEMES, name)) return THEMES[name];
  return Object.hasOwn(config.themes || {}, name) ? config.themes[name] : THEMES.default;
}

function build() {
  const name = profileName && config.profiles[profileName] ? profileName : config.active_profile;
  profile = config.profiles[name];
  const list = profile.widgets.filter(w => (only ? w.id === only : true) && (w.visible || (only && w.id === only)));
  stage.style.width = (only ? (list[0]?.w ?? 0) : profile.width) + 'px';
  stage.style.height = (only ? (list[0]?.h ?? 0) : profile.height) + 'px';
  const keep = new Set(list.map(w => w.id));
  for (const [id, item] of widgets) if (!keep.has(id) || item.type !== list.find(w => w.id === id).type) { item.host.remove(); widgets.delete(id); }
  for (const w of list) {
    let item = widgets.get(w.id);
    if (!item) {
      const host = el('div');
      host.dataset.widget = w.id;
      const root = host.attachShadow({ mode: 'open' });
      const style = el('style'), body = el('div');
      body.style.height = '100%';
      root.append(style, body);
      stage.append(host);
      item = { host, style, body, type: w.type, pending: [], timer: 0 };
      widgets.set(w.id, item);
    }
    item.w = w;
    Object.assign(item.host.style, { position: 'absolute', left: (only ? 0 : w.x) + 'px', top: (only ? 0 : w.y) + 'px',
      width: w.w + 'px', height: w.h + 'px', zIndex: w.z });
    item.style.textContent = [BASE, themeCss(profile.theme), profile.global_css, w.css].join('\n');
    render(item);
  }
}

// Widgets that show current state rather than a stream of events.
function render(item) {
  const { type, body, w } = item;
  if (type === 'chat') {
    if (!body.querySelector('.chat-container')) body.replaceChildren(el('div', 'chat-container'));
  } else if (type === 'viewers' || type === 'likes') {
    const n = type === 'viewers' ? stats.viewers : stats.likes;
    body.replaceChildren(el('div', type === 'viewers' ? 'viewer-counter' : 'like-counter',
      `${opt(w, 'label', type === 'viewers' ? 'Viewers' : 'Likes')} ${Number(n).toLocaleString('en-US')}`));
  } else if (type === 'nowplaying' || type === 'player') {
    if (!music.now && !editing && type !== 'player') return body.replaceChildren();
    const box = el('div', type === 'player' ? 'music-player' : 'now-playing');
    const idle = !music.now && !editing;
    box.append(el('div', 'muted', idle ? 'Music' : music.paused ? 'Paused' : 'Now playing'),
      el('div', 'music-title', music.now?.title ?? (idle ? 'No song playing' : 'Song title')));
    if (type === 'player') box.append(el('div', 'muted', music.now && music.now.user !== 'Aeri' ? `Requested by ${music.now.user}` : ''));
    const video = !idle && music.now?.video;
    if (video && /^[\w-]{6,20}$/.test(video)) {
      // Kept between redraws so the picture does not flash on every lyric line.
      if (item.cover?.dataset.video !== video) {
        item.cover = el('img', 'music-cover');
        item.cover.dataset.video = video;
        item.cover.src = `https://i.ytimg.com/vi/${video}/mqdefault.jpg`;
      }
      box.prepend(item.cover);
      if (lyric) box.append(el('div', 'music-lyric', lyric));
    }
    body.replaceChildren(box);
  } else if (type === 'ticker') {
    const box = el('div', 'ticker'), text = el('span', 'ticker-text', String(opt(w, 'text', 'Selamat datang di LIVE! Ketik !play judul lagu untuk request')));
    box.append(text);
    body.replaceChildren(box);
    // The same speed whatever the length of the text.
    const speed = Math.max(20, Number(opt(w, 'speed', 120)) || 120);
    text.style.animationDuration = Math.max(1, text.offsetWidth / speed) + 's';
  } else if (type === 'goal') {
    const kind = opt(w, 'kind', 'donation');
    const have = kind === 'likes' ? stats.likes : session[kind === 'donation' ? 'rupiah' : kind] ?? 0;
    const target = Math.max(1, Number(opt(w, 'target', kind === 'donation' ? 100000 : 100)) || 1);
    const box = el('div', 'goal-bar'), track = el('div', 'goal-track'), fill = el('div', 'goal-fill');
    fill.style.width = Math.min(100, 100 * have / target) + '%';
    track.append(fill);
    box.append(el('div', 'goal-label', `${opt(w, 'label', 'Target')}: ${amount(kind, have)} / ${amount(kind, target)}`), track);
    body.replaceChildren(box);
  } else if (type === 'leaderboard') {
    const kind = opt(w, 'kind', 'donation');
    const list = (kind === 'likes' ? session.top_likes : kind === 'coins' ? session.top_coins : session.top_rupiah).slice(0, Number(opt(w, 'max_items', 5)) || 5);
    const box = el('div', 'leaderboard'), ol = el('ol');
    for (const s of list) ol.append(el('li', '', `${s.name} ${amount(kind, s.amount)}`));
    box.append(el('div', 'muted', opt(w, 'label', kind === 'likes' ? 'Top likes' : kind === 'coins' ? 'Top gifters' : 'Top donators')), ol);
    if (!list.length) box.append(el('div', 'muted', 'No one yet'));
    body.replaceChildren(box);
  } else if (type === 'queue') {
    const box = el('div', 'music-queue'), ol = el('ol');
    const max = Number(opt(w, 'max_items', 5)) || 5;
    const done = String(opt(w, 'show_done', false)) === 'true' ? (music.done || []).slice(0, Number(opt(w, 'max_done', 3)) || 3) : [];
    const add = (s, state, label) => {
      const li = el('li', `queue-${state}`, `${s.title} (${s.user}) `);
      li.append(el('span', `queue-tag ${state}`, label));
      if (s.cooldown_until * 1000 > Date.now()) {
        const tag = el('span', 'queue-tag cooldown');
        tag.dataset.until = s.cooldown_until;
        li.append(' ', tag);
        tick(tag);
      }
      ol.append(li);
    };
    if (music.now) add(music.now, 'playing', 'Proses');
    for (const s of music.queue.slice(0, max)) add(s, 'waiting', 'Menunggu');
    for (const s of done) add(s, 'done', 'Selesai');
    box.append(el('div', 'muted', 'Song requests'), ol);
    if (!ol.children.length) box.append(el('div', 'muted', 'No requests yet'));
    body.replaceChildren(box);
  }
}

function chatLine(item, ev) {
  const box = item.body.querySelector('.chat-container');
  if (!box) return;
  const line = el('div', 'chat-message');
  line.dataset.kind = ev.kind;
  if (String(opt(item.w, 'show_avatar', true)) !== 'false') {
    let av;
    if (/^https:\/\//.test(ev.avatar || '')) {
      av = el('img', 'chat-avatar'); av.src = ev.avatar; av.alt = '';
    } else av = el('span', 'chat-avatar', (ev.user || '?').slice(0, 1).toUpperCase());
    line.append(av);
  }
  const text = el('div');
  text.append(el('span', 'chat-username', ev.user),
    el('span', 'chat-text', ev.kind === 'gift' ? `sent ${ev.text} x${ev.count}` : ev.text));
  line.append(text);
  box.append(line);
  while (box.children.length > Math.max(1, Number(opt(item.w, 'max_messages', 12)))) box.firstChild.remove();
  const ttl = Number(opt(item.w, 'ttl_sec', 0));
  if (ttl > 0) setTimeout(() => line.remove(), ttl * 1000);
}

// Alerts play one at a time; the backlog is bounded so a gift flood cannot pile up.
// A backlog plays faster, so a gift shows up close to when it was sent.
function alertNext(item) {
  if (item.timer || !item.pending.length) return;
  item.body.replaceChildren(item.pending.shift());
  const seconds = Math.max(1, Number(opt(item.w, 'duration_sec', 5)));
  item.timer = setTimeout(() => { item.timer = 0; item.body.replaceChildren(); alertNext(item); },
    (item.pending.length ? Math.min(seconds, 2) : seconds) * 1000);
}
// Puts the streamer's own picture above the alert text, or shows it alone.
function withImage(item, node) {
  const url = String(opt(item.w, 'image', ''));
  if (!/^\/media\/[0-9a-f]+\.(png|jpg|gif|webp)$/.test(url)) return node;
  const box = el('div', 'alert-box'), img = el('img', 'alert-image');
  img.src = url;
  box.append(img);
  if (String(opt(item.w, 'show_text', true)) !== 'false') box.append(node);
  return box;
}

function alert(item, node) {
  if (item.pending.length >= 20) item.pending.shift();
  item.pending.push(node);
  alertNext(item);
}

// Greets a viewer a moment after they join. A busy room keeps only the newest few
// waiting, so nobody is greeted long after arriving.
function greet(item, name) {
  const delay = Math.max(0, Number(opt(item.w, 'delay_sec', 3)) || 0) * 1000;
  setTimeout(() => {
    if (widgets.get(item.w.id) !== item) return;
    while (item.pending.length >= 3) item.pending.shift();
    alert(item, el('div', 'greeting', String(opt(item.w, 'text', 'Halo, {name}!')).split('{name}').join(name)));
  }, delay);
}

function live(ev) {
  for (const item of widgets.values()) {
    if (item.type === 'greeting' && ev.kind === 'join' && ev.user) greet(item, ev.user);

    if (item.type === 'chat' && (ev.kind === 'chat' || (ev.kind === 'gift' && String(opt(item.w, 'show_gifts', true)) !== 'false'))) chatLine(item, ev);
    else if (item.type === 'gift' && ev.kind === 'gift' && ev.value >= Number(opt(item.w, 'min_coins', 0)))
      alert(item, withImage(item, el('div', 'gift-notification', `${ev.user} sent ${ev.text} x${ev.count}`)));
    else if (item.type === 'donation' && ev.kind === 'donation' && ev.value >= Number(opt(item.w, 'min_amount', 0))) {
      const box = el('div', 'donation-notification');
      box.append(el('div', 'donation-name', ev.user), el('div', 'donation-amount', rupiah(ev.value)));
      if (ev.text && String(opt(item.w, 'show_message', true)) !== 'false') box.append(el('div', 'donation-message', ev.text));
      alert(item, withImage(item, box));
    }
    else if (item.type === 'follow' && ev.kind === 'follow')
      alert(item, withImage(item, el('div', 'follow-notification', `${ev.user} followed`)));
  }
}

// Counts a cooldown tag down and removes it once the viewer may request again.
function tick(tag) {
  const left = Math.ceil(tag.dataset.until - Date.now() / 1000);
  if (left > 0) tag.textContent = `Cooldown ${left}s`;
  else tag.remove();
}
setInterval(() => {
  for (const i of widgets.values()) if (i.type === 'queue') i.body.querySelectorAll('.queue-tag.cooldown').forEach(tick);
}, 1000);

function refresh(type) { for (const i of widgets.values()) if (type.includes(i.type)) render(i); }

// Messages that arrive while the state is being fetched wait here, so none is
// lost or overwritten by the older state.
let held = null, stale = false;
async function load() {
  if (held) { stale = true; return; }
  held = [];
  do {
    stale = false;
    try {
      const s = await (await fetch('/api/state', { cache: 'no-store' })).json();
      config = s.overlay; music = s.music; stats = s.stats; session = s.session; lyric = s.lyric ?? '';
      build();
    } catch (e) {
      console.error(e);
      stale = true;
      await new Promise(done => setTimeout(done, 500));
    }
  } while (stale);
  const waiting = held;
  held = null;
  waiting.forEach(receive);
}

if (editing) {
  // The editor pushes unsaved drafts for live preview.
  window.addEventListener('message', m => {
    if (m.origin !== location.origin || !m.data) return;
    if (m.data.config) { config = m.data.config; profileName = m.data.profile; build(); }
    if (m.data.event) live(m.data.event);
  });
}

const handlers = {
  live,
  notice({ text }) {
    // Which app plays the music is the streamer's business, not the viewers'.
    if (/\bAeri\b/.test(text)) return;
    for (const item of widgets.values()) if (item.type === 'chat') chatLine(item, { kind: 'notice', user: 'Music', text, avatar: '' });
  },
  lyric(data) { lyric = data.text; refresh(['nowplaying', 'player']); },
  music(data) { music = data; refresh(['nowplaying', 'player', 'queue']); },
  stats(data) { stats = data; refresh(['viewers', 'likes', 'goal']); },
  session(data) { session = data; refresh(['goal', 'leaderboard']); },
  config() { if (!editing) load(); },
  reset() { for (const i of widgets.values()) { clearTimeout(i.timer); i.timer = 0; i.pending = []; i.body.replaceChildren(); render(i); } load(); }
};

function receive(message) {
  if (held) held.push(message);
  else handlers[message.event]?.(message.data);
}

(function connect() {
  const socket = new WebSocket(`ws://${location.host}/events`);
  socket.onopen = () => load().then(() => editing && parent.postMessage({ ready: true }, location.origin));
  socket.onmessage = m => receive(JSON.parse(m.data));
  socket.onclose = () => setTimeout(connect, 500);
})();
})();
