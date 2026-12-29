// Plays the engine's current song in YouTube's embedded player. The player is
// driven with its postMessage protocol, so no third-party script runs here.
'use strict';
const YT = 'https://www.youtube.com';
let song = null;   // { id, video, paused }
let frame = null;
let state = -1;    // YouTube player state: 0 ended, 1 playing, 2 paused
let heard = false; // the embed has answered
let stuckSince = 0;
let report = null; // result still to be delivered to the engine
let clock = { time: 0, duration: 0 }; // for the lyrics on the overlay

function send(message) {
  if (frame && frame.contentWindow) frame.contentWindow.postMessage(JSON.stringify(message), YT);
}
const command = func => send({ event: 'command', func, args: [] });

function finish(ok) {
  if (song && !song.reported) { song.reported = true; report = { id: song.id, ok }; }
}

function load(next) {
  if (frame) frame.remove();
  frame = null; song = null; state = -1; heard = false;
  clock = { time: 0, duration: 0 };
  if (!next || !/^[\w-]{6,20}$/.test(next.video)) return;
  song = { id: next.id, video: next.video, paused: next.paused, reported: false };
  stuckSince = Date.now();
  frame = document.createElement('iframe');
  frame.allow = 'autoplay; encrypted-media';
  const query = new URLSearchParams({ autoplay: 1, enablejsapi: 1, playsinline: 1, rel: 0, origin: location.origin });
  frame.src = `${YT}/embed/${song.video}?${query}`;
  document.body.append(frame);
}

addEventListener('message', e => {
  if (e.origin !== YT || !frame || e.source !== frame.contentWindow) return;
  let data;
  try { data = JSON.parse(e.data); } catch { return; }
  if (!heard) {
    heard = true;
    send({ event: 'command', func: 'addEventListener', args: ['onStateChange'] });
    send({ event: 'command', func: 'addEventListener', args: ['onError'] });
  }
  if (data.event === 'onError') { finish(false); return; }
  if (typeof data.info?.currentTime === 'number') clock.time = data.info.currentTime;
  if (typeof data.info?.duration === 'number') clock.duration = data.info.duration;
  const next = data.event === 'onStateChange' ? data.info : data.info && data.info.playerState;
  if (typeof next !== 'number') return;
  state = next;
  if (state === 0) finish(true);
});

async function tick() {
  try {
    if (report) {
      const r = await fetch('/api/player/done', { method: 'POST', headers: { 'X-LinTik-Player': '1' }, body: JSON.stringify(report) });
      if (r.ok) report = null;
    }
    const now = await (await fetch('/api/player')).json();
    if (now.id === null) { if (song) load(null); return; }
    if (!song || song.id !== now.id) { load(now); return; }
    song.paused = now.paused;
    if (clock.duration > 0) {
      const at = { video: song.video, time: clock.time, duration: clock.duration };
      await fetch('/api/player/position', { method: 'POST', headers: { 'X-LinTik-Player': '1' }, body: JSON.stringify(at) });
    }
    if (!heard) send({ event: 'listening', id: 1, channel: 'widget' });
    else if (song.paused && (state === 1 || state === 3)) command('pauseVideo');
    else if (!song.paused && state === 2) command('playVideo');
    // Never started or stopped loading: give up so the queue keeps moving.
    if (song.paused || state === 1) stuckSince = Date.now();
    else if (Date.now() - stuckSince > 25000) finish(false);
  } catch {
    // The engine is restarting; the next tick tries again.
  }
}

(async function loop() {
  await tick();
  setTimeout(loop, 700);
})();
