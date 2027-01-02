// Listen to one local track at a time. Keep media compressed until browser playback.
// Copyright (C) 2026 Asukate - GNU General Public License v3.
import { isSfxPath, kindOf, suffix } from './rules.js';

const $ = id => document.getElementById(id);
const panel = $('audioCompare'), picker = $('audioTrack'), prepare = $('audioPrepare');
const status = $('audioStatus'), player = $('audioPlayer'), play = $('audioPlay');
const seek = $('audioSeek'), volume = $('audioVolume'), clock = $('audioClock');
const sides = [$('audioOriginal'), $('audioPacked')];
const mime = new Map([['.ogg', 'audio/ogg'], ['.mp3', 'audio/mpeg'], ['.wav', 'audio/wav']]);
const time = n => Math.floor(n / 60) + ':' + String(Math.floor(n % 60)).padStart(2, '0');
let tracks = [], generation = 0, pair = [], active, current, mode, pending = false, timeout, volumeCheck;

function clear() {
  ++generation;
  clearTimeout(volumeCheck);
  clearTimeout(timeout);
  for (const a of pair) {
    a.oncanplay = null;
    a.pause();
    URL.revokeObjectURL(a.src);
    a.removeAttribute('src');
    a.load();
  }
  pair = [];
  active = null;
  player.hidden = true;
  play.textContent = 'Play';
  status.textContent = '';
  prepare.disabled = pending;
}
export function closeAudio() {
  clear();
  prepare.onclick = picker.onchange = null;
  current = mode = null;
  tracks = [];
  picker.replaceChildren();
  panel.hidden = true;
}
export function showAudio(game, pool, preset, label, size, phone) {
  const quality = preset === 'custom' ? game.custom.sound : preset;
  const next = preset + '/' + quality;
  if (game === current && next === mode) return;
  const sameGame = game === current;
  clear();
  current = game;
  mode = next;
  if (!sameGame) {
    const files = game.items.filter(f => kindOf(f.path) === 'sound');
    panel.hidden = !files.length;
    if (panel.hidden) return;
    const groups = [[], []];
    let encrypted = 0, large = 0;
    const limit = phone ? 8 : 32;
    for (const f of files) {
      const ext = suffix(f.path);
      if (!mime.has(ext) || !game.audioAllowed(ext)) {
        if (['.rpgmvo', '.ogg_', '.mp3_', '.rpgmvm', '.m4a_'].includes(ext)) ++encrypted;
        continue;
      }
      if (f.size > limit * 2 ** 20) { ++large; continue; }
      if (f.size) groups[+isSfxPath(f.path)].push(f);
    }
    tracks = [];
    picker.replaceChildren();
    for (const [i, list] of groups.entries()) {
      if (!list.length) continue;
      const group = document.createElement('optgroup');
      group.label = i ? 'Sound effects' : 'Music and other audio';
      for (const file of list.sort((a, b) => a.path.localeCompare(b.path)))
        group.append(new Option(file.path, String(tracks.push(file) - 1)));
      picker.append(group);
    }
    $('audioLimits').textContent = [encrypted && 'Encrypted audio is excluded from playback.',
      large && 'Preview limit per track is ' + limit + ' MiB.',
      !tracks.length && 'No supported audio is available to compare.'].filter(Boolean).join(' ');
  }
  $('audioChoose').hidden = !tracks.length || quality === 'lossless';
  if (!tracks.length) return;
  if (quality === 'lossless') {
    status.textContent = 'This setting keeps the original audio.';
    return;
  }
  picker.onchange = clear;
  prepare.onclick = async () => {
    if (pending) return;
    clear();
    const id = generation, f = tracks[picker.selectedIndex];
    pending = prepare.disabled = true;
    status.textContent = 'Preparing ' + label + ' audio…';
    try {
      const file = await f.file();
      if (id !== generation) return;
      const result = await pool.run({ ...game.task(f, quality), file, previewAudio: mime.get(suffix(f.path)) });
      if (id !== generation) return;
      if (result.reason) { status.textContent = result.reason; return; }
      sides[0].textContent = 'Original · ' + size(result.original.size).replace(' ', '\u00a0');
      sides[1].textContent = label + ' · ' + size(result.packed.size).replace(' ', '\u00a0');
      const unavailable = () => {
        if (generation !== id) return;
        clear();
        status.textContent = 'This browser cannot play both versions. You can still pack the game.';
      };
      timeout = setTimeout(unavailable, 15000);
      pair = [result.original, result.packed].map(blob => {
        const a = new Audio();
        a.preload = 'auto';
        a.volume = Number(volume.value);
        a.oncanplay = syncVolume;
        a.onloadedmetadata = () => {
          if (generation !== id || !pair.every(x => Number.isFinite(x.duration) && x.duration > 0)) return;
          clearTimeout(timeout);
          seek.max = Math.min(...pair.map(x => x.duration));
          active = pair[0];
          update();
          player.hidden = false;
          status.textContent = 'Switch versions as you listen. Both use the same playback position.';
        };
        a.onerror = unavailable;
        a.ontimeupdate = a.onplay = a.onpause = () => { if (active === a) update(); };
        a.src = URL.createObjectURL(blob);
        return a;
      });
    } catch {
      if (id === generation) {
        clear();
        status.textContent = 'Could not prepare this track. Try another file.';
      }
    } finally {
      pending = prepare.disabled = false;
    }
  };
}
function update() {
  if (!active) return;
  seek.value = active.currentTime;
  clock.textContent = time(active.currentTime) + ' / ' + time(Number(seek.max));
  play.textContent = active.paused ? 'Play' : 'Pause';
  sides.forEach((b, i) => b.setAttribute('aria-pressed', String(active === pair[i])));
}
async function start(a) {
  syncVolume();
  try { await a.play(); }
  catch (e) { if (a === active && e.name !== 'AbortError') status.textContent = 'Playback stopped. Press Play to retry.'; }
}
play.onclick = () => { if (active) active.paused ? start(active) : active.pause(); };
seek.oninput = () => { if (active) { active.currentTime = Number(seek.value); update(); } };
function syncVolume() {
  const target = Number(volume.value);
  for (const a of pair) if (Math.abs(a.volume - target) > 0.001) a.volume = target;
}
volume.onchange = volume.oninput = () => {
  syncVolume();
  // WebKit can restore the initial volume asynchronously while loading a track.
  // Recheck both once, without a volumechange loop on devices with fixed volume.
  clearTimeout(volumeCheck);
  volumeCheck = setTimeout(syncVolume, 150);
};
sides.forEach((button, i) => {
  button.onclick = () => {
    if (!active || active === pair[i]) return;
    const resume = !active.paused, position = active.currentTime;
    active.pause();
    active = pair[i];
    active.currentTime = Math.min(position, Number(seek.max));
    update();
    if (resume) start(active);
  };
});
window.addEventListener('pagehide', clear);
