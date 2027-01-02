// The page of the HardRPG Game Packer.
// Copyright (C) 2026 Asukate - GNU General Public License v3.
import { closeAudio, showAudio } from './audio-preview.js';
import { findGames, PACKED, packingDetails } from './find.js';
import { PARENT, droppedFolder, folderTree, pickedTree, readPicked } from './folders.js';
import { PACKER_VERSION, Pool, estimate, mixEstimate } from './pack.js';
import { Queue, total } from './queue.js';
import { LEVELS, NotAGame, kindOf, suffix } from './rules.js';
import { Store } from './store.js';
import { readZip } from './zip.js';

const $ = id => document.getElementById(id);
if ($('packerVersion')) $('packerVersion').textContent = 'Game Packer v' + PACKER_VERSION;
// iPads call themselves Macintosh, but a Mac has no touch screen.
const ios = /iPhone|iPad|iPod/.test(navigator.userAgent) || (/Macintosh/.test(navigator.userAgent) && navigator.maxTouchPoints > 1);
const phone = /Android/.test(navigator.userAgent) || ios;
// A phone gets a ZIP even when it could write folders: one file is easier to send to the Vita.
// Browsers on Windows refuse to write .ini and .dll files into a folder, and every XP, VX and VX Ace game has a Game.ini (#140).
let canPick = !phone && typeof window.showDirectoryPicker === 'function';
let canWrite = canPick && !!navigator.locks && !!crypto.randomUUID && !/Windows/.test(navigator.userAgent);
const openStore = () => Store.open(phone ? 3e8 : 1e9, phone ? 4e9 : Infinity);
const store = canWrite ? null : openStore();
const cores = navigator.hardwareConcurrency || 4;
const forcedWorkers = Number(new URLSearchParams(location.search).get('workers')) || 0;
function calcWorkers(mode = 'half') {
  if (forcedWorkers > 0) return Math.max(1, Math.min(16, Math.floor(forcedWorkers)));
  if (ios) return 1; // Keep iOS Safari safely below its ~300-500 MB per-tab Jetsam ceiling
  if (phone) return Math.min(2, Math.max(1, Math.floor(cores / 2)));
  if (mode === 'most') return Math.max(1, Math.min(16, Math.max(cores - 1, Math.round(cores * 0.75))));
  if (mode === 'low') return Math.max(1, Math.min(4, Math.floor(cores / 4)));
  return Math.max(1, Math.min(12, Math.floor(cores / 2)));
}
let workers = calcWorkers('half');
const ahead = (ios ? 16 : phone ? 48 : 192) << 20;
const KINDS = [['picture', 'Pictures'], ['sound', 'Music and sounds'], ['video', 'Videos'], ['data', 'Data and scripts'], ['other', 'Other files'], ['drop', 'Not needed on the Vita']];
const NAMES = { picture: 'Pictures', sound: 'Music and sounds', video: 'Videos', data: 'Data and scripts', fonts: 'Fonts', other: 'Other files' };
const engineName = engine => engine === 'WolfRPG' ? 'WOLF RPG Editor' : engine === 'Dante 98' ? 'Dante 98 (OpenDT)' : `RPG Maker ${engine}`;
const LEVEL = { custom: 'Custom', lossless: 'No loss', balanced: 'Balanced', small: 'Smallest' };
const TITLE = 'HardRPG Game Packer';

const size = n => n >= 1e9 ? (n / 1e9).toFixed(n >= 1e10 ? 1 : 2) + ' GB' : n >= 1e5 ? (n / 1e6).toFixed(n >= 1e7 ? 0 : 1) + ' MB' : Math.max(n ? 1 : 0, Math.round(n / 1e3)) + ' KB';
const percent = (a, b) => Math.round(100 * a / Math.max(1, b)) + '%';
const saved = (before, after) => {
  if (before === after) return 'same size';
  const change = percent(Math.abs(before - after), before);
  return `${change === '0%' ? 'under 1%' : change} ${after < before ? 'smaller' : 'larger'}`;
};
const fileChange = (before, after, estimated) =>
  `${before.toLocaleString('en')} → ${estimated ? 'about ' : ''}${many(after, 'file', 'files')}`;
const many = (n, one, more) => n.toLocaleString('en') + ' ' + (n === 1 ? one : more);
function time(s) {
  if (s < 60) return 'less than a minute';
  const m = Math.round(s / 60);
  return m < 60 ? many(m, 'minute', 'minutes') : `${Math.floor(m / 60)} h ${m % 60} min`;
}
function el(tag, props = {}, ...children) {
  const e = Object.assign(document.createElement(tag), props);
  e.append(...children);
  return e;
}
function show(id) {
  if (!$(id).hidden) return;
  // One set of controls keeps the queue and single-game views in sync.
  if (id === 'game' || id === 'queue')
    $(id === 'game' ? 'gamePerformance' : 'quality').append($('performance'));
  for (const s of document.querySelectorAll('main > section')) s.hidden = s.id !== id;
  scrollTo(0, 0);
}
function say(text, ...buttons) {
  $('message').replaceChildren(...(text ? [el('p', { className: 'note bad' }, text, ...(buttons.length ? [el('br')] : []), ...buttons)] : []));
  if (text) $('message').scrollIntoView({ block: 'center' });
}
function explain(e, when) {
  if (e.name === 'ZipError') return e.message;
  if (e.message === 'no folder') return 'This browser cannot choose folders. Choose the game as a ZIP.';
  if (e instanceof NotAGame) return 'This is not an RPG Maker XP, VX, VX Ace, MV or MZ game.';
  switch (e.name) {
    case 'QuotaExceededError': return 'The disk is full. Free some space or choose another drive.';
    case 'NotAllowedError': case 'SecurityError': case 'NoModificationAllowedError': return 'The browser was not allowed to use that folder. Try again and allow it, or choose another folder.';
    case 'NotReadableError': case 'NotFoundError': return when === 'write' ? 'The place to save in cannot be reached. Connect the drive again or choose another place.' : 'A file could not be read. The game folder changed, or its drive was removed.';
    case 'TypeMismatchError': return 'A file and a folder of the game have the same name.';
  }
  if (e.message === 'inside the game') return 'The place to save in is inside this game. Choose a folder outside it.';
  return when === 'read' ? `The game is damaged or cannot be read: ${e.message}` : `Something went wrong: ${e.message}`;
}

const queue = new Queue({ workers, ahead, canWrite, store, openStore, explain, onChange: changed });
let looking = null, viewing = null, detailRead = null, pool = null, run = 0, views, at = 0;

// ---- 1: choose, one or more folders at a time ----
fetch('results.json').then(r => r.json()).then(({ how, games }) => {
  $('results').replaceChildren(...games.map(g => {
    const left = el('i'), full = el('span', { className: 'part' }, left);
    left.style.width = percent(g.after, g.before);
    full.setAttribute('aria-hidden', 'true');
    // graphicsMemory: a measured text such as "a quarter of the graphics memory", for games where there is one
    return el('li', {}, el('b', {}, g.game), el('span', { className: 'was' }, `${size(g.before * 1e6)} → `, el('b', {}, size(g.after * 1e6))), full,
      el('small', {}, [g.engine, saved(g.before, g.after), `${g.files[0].toLocaleString('en')} files become ${g.files[1]}`, g.seconds < 100 ? `took ${g.seconds} seconds` : `took ${Math.round(g.seconds / 60)} minutes`, g.graphicsMemory].filter(Boolean).join(' · ')));
  }));
  $('measured').textContent = how;
});
const support = text => { $('support').textContent = text; $('support').hidden = !text; };
// A phone usually has the game as a downloaded ZIP; on a computer it is a folder.
document.body.classList.toggle('phone', phone);
if (phone) {
  $('pickZip').classList.add('main'); $('pick').classList.remove('main');
  $('pick').before($('pickZip'));
  // iOS Safari reports 'webkitdirectory' in input as true, yet cannot pick folders.
  $('pick').hidden = ios || !('webkitdirectory' in $('files'));
  // Some iOS Files / iCloud Drive providers gray out .zip when accept specifies MIME types; readZip validates magic bytes.
  if (ios) $('zips').removeAttribute('accept');
  if ($('cpuWrap')) $('cpuWrap').hidden = true;
  $('add').hidden = true; $('addZip').textContent = 'Add games';
  $('how').textContent = 'Choose the ZIP of a game. Check the estimated sizes before packing a new ZIP. Your file stays as it is, and nothing is uploaded.';
}
if (document.documentElement.classList.contains('site')) {   // the site has a film of every step (website/tutorial)
  const film = $('film'), name = phone ? 'pack-phone' : canWrite ? 'pack-pc' : 'pack-zip';
  film.classList.toggle('tall', phone);
  film.src = `../app/${name}.mp4`;
  film.hidden = false;
  if (!matchMedia('(prefers-reduced-motion: reduce)').matches) film.play().catch(() => {});
}
function zipInstructions() { $('thenCopy').replaceChildren('Copy the ZIP to the Vita. In VitaShell, open the ZIP with Cross. Press Triangle on the game folder and choose Copy. Go to ', el('code', {}, 'ux0:/data/hardrpg/games/'), ', press Triangle and choose Paste. Then delete the ZIP.'); }
async function storageInfo(s) {
  if (!s.disk) return support(`In this window only games up to ${size(s.limit)} are possible. Is it a private window? Use a normal one for bigger games.`);
  const free = await s.free();
  support(!Number.isFinite(free) ? 'This browser cannot report free storage. Check disk space before packing.' : free < s.limit && free < 2e10 ? `Works here for games up to about ${size(free)}.` : phone ? 'Works for games up to 4 GB.' : '');
}
if (!canWrite) { zipInstructions(); store.then(storageInfo); }
function useZip() {
  if (!canWrite || queue.current) return;
  canWrite = queue.canWrite = false;
  queue.store = openStore();
  queue.store.then(storageInfo);
  queue.chosen = null;
  zipInstructions();
  for (const g of queue.games) if (g.state === 'asks') queue.set(g, 'waiting');
  $('pack').textContent = 'Pack into a ZIP';
  changed(null);
  say('ZIP output selected. Start packing to make a downloadable copy.');
}
$('useZip').onclick = useZip;
$('pickZip').onclick = $('addZip').onclick = () => { say(); $('zips').click(); };
$('zips').onchange = e => { const f = [...e.target.files]; e.target.value = ''; if (f.length) bringZips(f).catch(failed); };
async function bringZips(files, plain = 0, folders = []) {
  looking = new AbortController();
  const { signal } = looking;
  $('readTitle').textContent = 'Reading the ZIP';
  $('readCount').textContent = '';
  show('reading');
  const ok = [...folders], bad = [];
  for (const f of files) try { ok.push(await readZip(f, signal)); } catch (e) { signal.throwIfAborted(); bad.push({ path: f.name, why: explain(e, 'read').replace(/\.$/, '') }); }
  signal.throwIfAborted();
  looking = null;
  if (ok.length) return bring(ok, plain, bad);
  home();
  tell('Not added:', bad.map(b => `${b.path}: ${b.why}.`));
}
$('pick').onclick = $('add').onclick = async () => {
  say();
  // A native folder handle may omit files without reporting an error.
  if ('webkitdirectory' in $('files') || !canPick) return $('files').click();
  let folder;
  try { folder = await showDirectoryPicker({ id: 'game', mode: 'read' }); }
  catch (e) {
    if (e.name === 'AbortError') return;
    canPick = false;
    useZip();
    return say('Folder access is unavailable. Choose the folder again using the standard file dialog, or choose a ZIP.');
  }
  try { await bring([folder]); } catch (e) { failed(e); }
};
$('files').onchange = e => { try { const f = readPicked(e.target.files); if (f.files.length) bring([f]).catch(failed); } catch (x) { failed(x); } e.target.value = ''; };
for (const t of ['dragover', 'dragleave', 'drop']) addEventListener(t, e => {
  e.preventDefault();
  $('drop').classList.toggle('over-it', t === 'dragover');
  $('queue').classList.toggle('over-it', t === 'dragover');
});
addEventListener('drop', async e => {
  if (looking || !$('loading').hidden) return;
  say();
  // All of them have to be asked for before the first wait: the list is gone after it.
  const zips = [...e.dataTransfer.files].filter(f => /\.zip$/i.test(f.name));
  const all = await Promise.all([...e.dataTransfer.items].map(async i => {
    const entry = i.webkitGetAsEntry?.();
    let handle;
    try { handle = await i.getAsFileSystemHandle?.(); } catch { /* the entry can still work */ }
    if (entry?.isDirectory) return droppedFolder(entry, handle && (async () => handle));
    return handle || entry;
  }));
  const folders = all.filter(h => h?.kind === 'directory');
  if (zips.length) bringZips(zips, all.length - zips.length - folders.length, folders).catch(failed);
  else if (folders.length) bring(folders, all.length - folders.length).catch(failed);
  else say(all.some(Boolean) ? 'That is a file. Drop the whole game folder, or a ZIP of it.' : 'Dropping a folder does not work in this browser. Use the button.');
});
function failed(e) {
  looking = null;
  home();
  if (e.name !== 'AbortError') say(explain(e, 'read'));
}
const home = () => { show(queue.games.length ? 'queue' : 'choose'); scheduleEstimates(); };
$('stopReading').onclick = () => {
  if (looking) { looking.abort(); return; }
  if (viewing) { leave(); return home(); }
  const g = queue.games.find(x => x.state === 'reading');
  if (g) { queue.remove(g); home(); }
};

// folders: handles, or {name, files} of a browser that cannot write
async function bring(folders, plain = 0, bad = []) {
  leave();
  looking = new AbortController();
  const signal = looking.signal, games = [], others = [...bad];
  let seen = 0;
  $('readTitle').textContent = 'Looking for games';
  $('readCount').textContent = '';
  show('reading');
  for (const f of folders) {
    const tree = f.files ? pickedTree(f) : await folderTree(f);
    const r = await findGames(tree, () => { if (++seen > 1) $('readCount').textContent = many(seen, 'folder', 'folders') + ' looked at'; }, signal);
    games.push(...r.games.map(g => ({ ...g, inside: g.tree !== tree && (!f.files || r.games.length > 1) })));
    others.push(...r.others);
  }
  signal.throwIfAborted();
  looking = null;
  if (games.length > 1 && games.some(g => g.inside)) return checklist(games, others);
  await take(games, others, plain);
}
async function take(games, others, plain = 0) {
  const first = !queue.games.some(g => g.state !== 'done') && !queue.running, added = [], twice = [];
  for (const { tree, path } of games) {
    const dir = tree.handle;
    const handle = dir?.fromDrop ? await dir.native?.().catch(() => null) : dir;
    const g = await queue.add({ name: tree.name, handle, dir, files: tree.list, picked: tree.picked });
    g ? added.push(g) : twice.push(path);
  }
  const notes = [...others.map(o => `${o.path}: ${o.why}.`), ...twice.map(p => `${p}: already in the list.`), ...(plain ? [`${many(plain, 'file', 'files')}: only folders and ZIPs can be added.`] : [])];
  if (first && added.length === 1) {
    $('readTitle').textContent = 'Reading the game';
    show('reading');
    await added[0].reading;
    if (!queue.games.includes(added[0])) return;
    if (added[0].state === 'waiting') look(added[0]); else home();
  } else home();
  if (!games.length && !plain && others.length === 1 && others[0].why.startsWith(PACKED)) {
    const details = others[0].why.slice(PACKED.length);
    $('message').replaceChildren(el('div', { className: 'note' },
      'This copy is already packed for HardRPG. Include this line when reporting a problem.',
      diagnostics(details),
      'To pack it again, choose the original game. ', el('button', { onclick: () => say() }, 'OK')));
    $('message').scrollIntoView({ block: 'center' });
    return;
  }
  if (notes.length) tell(games.length ? 'Not added:' : notes.length > 1 ? 'No game was found:' : 'Not added.', notes);
}
function tell(text, notes) {
  const li = notes.map(n => el('li', {}, n));
  $('message').replaceChildren(el('div', { className: 'note' }, text, el('ul', {}, ...li.slice(0, 6)),
    ...(li.length > 6 ? [el('details', {}, el('summary', {}, `${li.length - 6} more`), el('ul', {}, ...li.slice(6)))] : []), el('button', { onclick: () => say() }, 'OK')));
}
let offer = null;
function checklist(games, others) {
  offer = { games, others };
  $('foundTitle').textContent = `${many(games.length, 'game', 'games')} found`;
  $('foundList').replaceChildren(...games.map((g, i) => el('li', {}, el('label', {}, el('input', { type: 'checkbox', checked: true, value: i, onchange: ticked }),
    el('span', {}, el('b', {}, g.tree.name), el('small', {}, g.path))))));
  $('foundOthers').hidden = !others.length;
  $('foundOthers').querySelector('summary').textContent = many(others.length, 'folder', 'folders') + ' left out';
  $('foundOthers').querySelector('ul').replaceChildren(...others.map(o => el('li', {}, `${o.path}: ${o.why}.`)));
  ticked();
  show('found');
  $('foundTitle').focus();
}
const ticks = () => [...$('foundList').querySelectorAll('input')];
function ticked() {
  const n = ticks().filter(t => t.checked).length;
  $('addFound').textContent = n ? `Add ${many(n, 'game', 'games')}` : 'Add';
  $('addFound').disabled = !n;
}
$('tickAll').onclick = $('tickNone').onclick = e => { ticks().forEach(t => { t.checked = e.target.id === 'tickAll'; }); ticked(); };
$('addFound').onclick = () => { const g = ticks().filter(t => t.checked).map(t => offer.games[t.value]); offer = null; take(g, []).catch(failed); };
$('dropFound').onclick = () => { offer = null; home(); };

// ---- 2: one game up close ----
async function look(g) {
  say();
  stopEstimates();
  const mine = ++run;
  viewing = g;
  if (!g.game) {
    $('readTitle').textContent = 'Reading the game';
    $('readCount').textContent = '';
    show('reading');
    detailRead = new AbortController();
    try {
      const opened = await queue.open(g, detailRead.signal);
      if (mine !== run) return;
      g.game = opened;
    } catch (e) {
      if (mine !== run) return;
      viewing = null;
      home();
      return say(explain(e, 'read'));
    }
  }
  const game = g.game, sums = Object.fromEntries(KINDS.map(k => [k[0], 0]));
  for (const f of game.items) sums[kindOf(f.path) in sums ? kindOf(f.path) : 'other'] += f.size;
  if (!game.danteDisk) for (const f of game.drop) sums.drop += f.size;
  const engLabel = engineName(game.engine);
  $('engine').textContent = engLabel + (game.title !== g.name ? ` · ${game.title}` : '');
  $('gameName').textContent = g.name;
  $('total').textContent = `${size(g.before)}, ${many(g.count, 'file', 'files')}`;
  const used = KINDS.filter(k => sums[k[0]]);
  $('bar').replaceChildren(...used.map(([k]) => { const i = el('i', { className: 'k-' + k }); i.style.flexGrow = sums[k]; return i; }));
  $('legend').replaceChildren(...used.map(([k, n]) => el('li', {}, el('i', { className: 'k-' + k }), n, el('span', {}, size(sums[k])))));
  $('keyBox').hidden = !game.needsKey;
  $('keyInput').value = g.manualKey ? Array.from(g.manualKey, b => b.toString(16).padStart(2, '0')).join('') : '';
  $('keyStatus').hidden = true;
  const alone = queue.games.filter(x => x.state !== 'done').length === 1;
  $('toList').textContent = alone ? 'Add more games' : 'Back to the list';
  $('pack').hidden = !alone;
  $('pack').textContent = !canWrite ? 'Pack into a ZIP' : queue.chosen ? 'Start' : 'Choose where to save';
  $('needOne').textContent = !alone ? '' : canWrite ? `Have about ${size(g.before)} free. The copy goes to a new folder named “${PARENT}”.` : `Have about ${size(g.before)} free. Keep this page open and the screen on.`;
  document.querySelector(`[name=gameLevel][value=${queue.levelOf(g)}]`).checked = true;
  $('savingHint').textContent = baseSavingHint(g, game);
  $('encryptedHint').hidden = true;
  showCustom();
  $('compare').hidden = true;
  views = null;
  for (const k of LEVELS) $('size-' + k).replaceChildren('…', el('small', {}, ' estimating'));
  show('game');
  await runEstimates(g, game, mine);
}
function baseSavingHint(g, game) {
  const deep = game.loose.filter(f => f.path.split('/').length > 10).length;
  const deepNote = deep ? ` Warning: ${many(deep, 'loose file sits', 'loose files sit')} more than 9 folders deep, which can fail to open on a Vita.` : '';
  const vids = game.loose.filter(f => kindOf(f.path) === 'video');
  const vidBytes = vids.reduce((n, f) => n + f.size, 0);
  const vidNote = (game.isWeb || game.isRgss) && vidBytes >= 10e6 ?
    ` Includes ${size(vidBytes)} of video (${many(vids.length, 'file', 'files')}). Videos keep their original format and size.` : '';
  if (game.danteDisk)
    return `The chart shows the extracted files. ${g.cardHint} OpenDT also extracts the game on first launch if you keep the disk image.${deepNote}`;
  return 'Savings vary by game. Estimates use a sample of the files.' +
    (game.inside.length > 1 ? ' Packing groups many files into fewer, larger ones. This can speed up copying even if the size barely changes.' : '') + vidNote + deepNote;
}
function updateCardHint(g, game, r) {
  const base = baseSavingHint(g, game);
  if (game.danteDisk || !r || !r.cardBefore || !r.cardAfter) { $('savingHint').textContent = base; return; }
  const logicalDiff = Math.abs(r.cardAfter - r.after);
  const clusterGain = (r.cardBefore - r.cardAfter) - (g.before - r.after);
  if (r.cardAfter > r.cardBefore) {
    $('savingHint').textContent = `${base} On a 64 KiB memory card: about ${size(r.cardBefore)} before, about ${size(r.cardAfter)} after (small files occupy whole 64 KiB blocks).`;
  } else if (logicalDiff >= 1e6 && logicalDiff > r.after * 0.05 || clusterGain >= 5e6) {
    $('savingHint').textContent = `${base} On a 64 KiB memory card: about ${size(r.cardBefore)} before, about ${size(r.cardAfter)} after.`;
  } else {
    $('savingHint').textContent = base;
  }
}
let measured;
function showCustom() {
  const { custom } = viewing;
  $('customOptions').hidden = level() !== 'custom';
  for (const part of ['pictures', 'sound']) {
    $(part + 'Compress').checked = custom[part] !== 'lossless';
    $(part + 'Strong').disabled = custom[part] === 'lossless';
    $(part + 'Strong').checked = custom[part] === 'small';
  }
  $('customSummary').textContent = `Pictures · ${LEVEL[custom.pictures]} / Audio · ${LEVEL[custom.sound]}`;
  if (!measured) return;
  const sound = level() === 'custom' ? custom.sound : level();
  showAudio(viewing.game, pool, level(), LEVEL[sound], size, phone);
  const r = mixEstimate(viewing.game, measured, custom);
  viewing.estimates.custom = r.after;
  viewing.fileCounts.custom = r.filesAfter;
  displayEstimate(viewing, 'custom', r);
  updateCardHint(viewing, viewing.game, level() === 'custom' ? r : measured[level()]);
}
function displayEstimate(g, k, r) {
  $('size-' + k).replaceChildren(`about ${size(r.after)}`, el('small', {}, ` ${saved(g.before, r.after)} · ${time(r.seconds * 1.3)}`),
    el('small', { className: k === 'custom' ? 'customFiles' : 'fileCount' }, fileChange(g.count, r.filesAfter, true)));
}
$('customOptions').onchange = () => {
  for (const part of ['pictures', 'sound'])
    viewing.custom[part] = !$(part + 'Compress').checked ? 'lossless' : $(part + 'Strong').checked ? 'small' : 'balanced';
  showCustom();
  changed(viewing);
  at = 0;
  preview();
};
async function runEstimates(g, game, mine) {
  measured = null;
  $('size-custom').textContent = 'Estimating…';
  $('encryptedHint').hidden = true;
  for (const k of LEVELS) $('size-' + k).replaceChildren('…', el('small', {}, ' estimating'));
  $('compare').hidden = true;
  views = null;
  try {
    let estimates = {};
    const started = await Pool.start(workers, ahead);
    if (mine !== run) return started.stop(new Error('closed'));
    pool = started;
    for (const k of LEVELS) {
      const r = estimates[k] = await estimate(game, pool, k, 24, true, queue.packSpeed);
      if (mine !== run) return;
      g.estimates[k] = r.after;
      g.fileCounts[k] = r.filesAfter;
      displayEstimate(g, k, r);
    }
    measured = estimates;
    showCustom();
    if (Object.values(estimates).some(r => r.lockedPictures)) {
      $('keyBox').hidden = false;
      const flagged = game.items.filter(f => ['.rpgmvp', '.png_', '.rpgmvo', '.ogg_', '.mp3_'].includes(suffix(f.path)));
      const images = flagged.filter(f => kindOf(f.path) === 'picture').length;
      const counts = [images && many(images, 'picture', 'pictures'),
        flagged.length > images && many(flagged.length - images, 'audio file', 'audio files')].filter(Boolean);
      const identical = new Set(LEVELS.map(k => size(estimates[k].after))).size === 1;
      $('encryptedHint').textContent = 'The sample includes encrypted media. Without a key, encrypted files stay unchanged and cannot be previewed.' +
        (counts.length ? ' Files with encrypted extensions include ' + counts.join(' and ') + ' (' + size(total(flagged)) + ').' : '') +
        (identical ? ' All three presets round to the same size.' : '');
      $('encryptedHint').hidden = false;
    }
    views = Object.fromEntries(LEVELS.map(k => [k, estimates[k].samples.filter(s => !['lossless WebP', 'lossless indexed PNG'].includes(s.how))]));
    at = 0;
    if (mine === run) await compare();
  } catch (e) { if (mine === run) say(explain(e, 'pack')); }
}
$('keyApply').onclick = async () => {
  if (!viewing?.game) return;
  const g = viewing, original = run;
  $('keyApply').disabled = true;
  let res;
  try { res = await g.game.applyKey($('keyInput').value); }
  catch { res = { ok: false, error: 'Cannot read the sample file.' }; }
  finally { $('keyApply').disabled = false; }
  if (g !== viewing || original !== run) return;
  $('keyStatus').hidden = false;
  if (!res.ok) { $('keyStatus').textContent = res.error; return; }
  g.manualKey = res.cleared ? null : g.game.key.slice();
  g.estimates = {};
  g.fileCounts = {};
  halt();
  $('keyStatus').textContent = res.cleared ? 'Key cleared. Encrypted files will stay unchanged.' : 'Key accepted. Re-estimating…';
  const mine = ++run;
  await runEstimates(viewing, viewing.game, mine);
  if (mine === run && !res.cleared) $('keyStatus').textContent = 'Key accepted. Encrypted pictures and sounds will be packed and re-encrypted.';
};
function leave(keep = false) {
  ++run;
  detailRead?.abort();
  detailRead = null;
  halt();
  if (viewing && !keep) viewing.game = null;
  $('keyInput').value = '';
  measured = viewing = views = null;
  pictures?.forEach(p => p.close());
  pictures = null;
}
const level = () => document.querySelector('[name=gameLevel]:checked').value;
for (const r of document.querySelectorAll('[name=gameLevel]')) r.onchange = () => {
  if (level() === 'custom') viewing.level = 'custom';
  else if (queue.games.length === 1) { viewing.level = null; queue.level = level(); document.querySelector(`[name=level][value=${level()}]`).checked = true; }
  else viewing.level = level() === queue.level ? null : level();
  showCustom();
  changed(viewing);
  at = 0;
  preview();
};
$('toList').onclick = () => { leave(); say(); show('queue'); changed(null); $('queueTitle').focus(); };
$('pack').onclick = () => start();

// ---- compare ----
const previewLevel = () => level() === 'custom' ? viewing.custom.pictures : level();
let pan = { x: 0, y: 0 }, pictures = null;
function preview() {
  const mine = run;
  compare().catch(e => { if (mine === run && e.name !== 'AbortError') say(explain(e, 'pack')); });
}
async function compare() {
  const chosen = previewLevel(), samples = views?.[chosen];
  $('compare').hidden = chosen === 'lossless' || !samples || (!samples.length && !$('encryptedHint').hidden);
  if ($('compare').hidden) return;
  const count = samples.length;
  $('prev').parentElement.hidden = count < 2;
  document.querySelector('.pair').hidden = $('dragHint').hidden = true;
  $('which').textContent = count ? `${at + 1} of ${count}` : '';
  $('pictureName').textContent = 'No picture comparison is available for this sample.';
  if (!count) return;
  const v = samples[at], mine = run, t = viewing.game.task(v.f, chosen);
  const file = await v.f.file(), packed = new Blob([v.data]);
  if (mine !== run) return;
  const scale = viewing.game.view;
  const [a, b] = await Promise.all([
    pool.run({ type: 'view', file, crypt: t.crypt, wolf: t.wolf, gameKey: viewing.game.key, scale }),
    pool.run({ type: 'view', file: packed, crypt: null, gameKey: viewing.game.key, scale }),
  ]);
  if (mine !== run || samples[at] !== v || previewLevel() !== chosen || !a?.data || !b?.data) return;
  const nextPictures = await Promise.all([a, b].map(p => createImageBitmap(new ImageData(new Uint8ClampedArray(p.data.buffer), p.w, p.h))));
  if (mine !== run || samples[at] !== v || previewLevel() !== chosen) return nextPictures.forEach(p => p.close());
  pictures?.forEach(p => p.close());
  pictures = nextPictures;
  $('sizeA').textContent = size(v.f.size);
  document.querySelector('.pair').hidden = $('dragHint').hidden = false;
  $('previewLevel').textContent = LEVEL[chosen];
  $('sizeB').textContent = `${size(v.data.length)}, ${v.how}`;
  $('pictureName').textContent = v.f.path;
  pan = { x: 0, y: 0 };
  draw();
}
function draw() {
  if (!pictures || $('compare').hidden) return;
  const w = $('a').clientWidth, h = Math.min(400, pictures[0].height, 544);
  pan.x = Math.max(Math.min(0, w - pictures[0].width), Math.min(0, pan.x));
  pan.y = Math.max(Math.min(0, h - pictures[0].height), Math.min(0, pan.y));
  [$('a'), $('b')].forEach((c, i) => {
    c.width = w; c.height = h;
    c.style.height = h + 'px';
    c.getContext('2d').drawImage(pictures[i], Math.round(pan.x), Math.round(pan.y));
  });
}
for (const c of [$('a'), $('b')]) {
  c.onpointerdown = e => c.setPointerCapture(e.pointerId);
  c.onpointermove = e => { if (e.buttons) { pan.x += e.movementX; pan.y += e.movementY; draw(); } };
}
$('a').onkeydown = e => {
  const d = { ArrowLeft: [40, 0], ArrowRight: [-40, 0], ArrowUp: [0, 40], ArrowDown: [0, -40] }[e.key];
  if (d) { e.preventDefault(); pan.x += d[0]; pan.y += d[1]; draw(); }
};
addEventListener('resize', draw);
$('prev').onclick = () => { at = (at + views[previewLevel()].length - 1) % views[previewLevel()].length; preview(); };
$('next').onclick = () => { at = (at + 1) % views[previewLevel()].length; preview(); };
function halt(why = new DOMException('stopped', 'AbortError')) { closeAudio(); pool?.stop(why); pool = null; }

// ---- 3: the list ----
async function place() {
  let chosen;
  try { chosen = await showDirectoryPicker({ id: 'save', mode: 'readwrite', startIn: 'documents' }); }
  catch (e) {
    if (e.name === 'AbortError') return false;
    say(explain(e, 'write'), el('button', { onclick: useZip }, 'Use ZIP output'));
    return false;
  }
  const inside = await queue.saveTo(chosen);
  if (inside) say(queue.games.length === 1 ? 'That is the game itself. Choose a folder outside the game.' : `That folder is inside the game “${inside}”. Choose a folder outside your games.`);
  return !inside;
}
async function start() {
  say();
  try {
    if (canWrite && !queue.chosen && !await place()) return;
    stopEstimates();
    if (viewing) { leave(true); show('queue'); }
    if (queue.paused) queue.resume();
    changed(null);
    await queue.run();
    if (!queue.count('waiting', 'asks', 'reading')) $('live').textContent = $('queueTitle').textContent;
  } catch (e) { if (e.name !== 'AbortError') say(explain(e, 'write')); }
}
$('start').onclick = start;
$('place').onclick = async () => { say(); try { await place(); changed(null); } catch (e) { if (e.name !== 'AbortError') say(explain(e, 'write')); } };
$('pause').onclick = () => { queue.paused ? queue.resume() : queue.pause(); };
for (const r of document.querySelectorAll('[name=level]')) r.onchange = () => { queue.level = r.value; changed(null); };
function performanceChanged() {
  workers = queue.workers = calcWorkers($('cpuUsage').value);
  const speedChanged = queue.packSpeed !== $('packSpeed').value;
  queue.packSpeed = $('packSpeed').value;
  stopEstimates();
  if (speedChanged) {
    for (const g of queue.games) if (pending(g)) {
      g.estimates = {};
      g.fileCounts = {};
      g.estimateError = false;
    }
  }
  queue.speed = {};
  queue.past = {};
  if (viewing?.game) {
    say();
    halt();
    $('savingHint').textContent = baseSavingHint(viewing, viewing.game);
    runEstimates(viewing, viewing.game, ++run);
  }
  changed(null);
}
$('packSpeed').onchange = $('cpuUsage').onchange = performanceChanged;
$('clear').onclick = () => { for (const g of queue.games.filter(g => ['done', 'skipped', 'failed'].includes(g.state) && !g.zip)) queue.remove(g); if (!queue.games.length) { say(); show('choose'); } else $('queueTitle').focus(); };
// The first click asks, a second one within five seconds does it.
function twice(button, question, act) {
  let sure = 0;
  const text = button.textContent;
  button.onclick = () => {
    if (Date.now() < sure) { sure = 0; button.textContent = text; return act(); }
    sure = Date.now() + 5000;
    button.textContent = question;
    setTimeout(() => { button.textContent = text; }, 5000);
  };
  return button;
}
twice($('cancelAll'), 'Really cancel all?', () => queue.cancelAll());
addEventListener('beforeunload', e => { if (queue.running || queue.games.some(g => g.zip)) e.preventDefault(); });

const STATE = { reading: 'Reading', waiting: 'Waiting', asks: 'Your answer', packing: 'Packing', done: 'Done', failed: 'Failed', skipped: 'Skipped' };
// Keep only numbers for queued games. Preview and packing take priority.
const totals = LEVELS.map(k => {
  const label = el('small', { className: 'estimate', id: 'estimate-' + k });
  document.querySelector('[name=level][value=' + k + ']').nextElementSibling.append(label);
  return label;
});
let estimator = null, estimateTimer;
const pending = g => ['waiting', 'asks'].includes(g.state);
const needsEstimate = g => pending(g) && !g.estimateError && (LEVELS.some(k => g.estimates[k] == null) || (g.level === 'custom' && g.estimates.custom == null));
const choice = (g, k) => LEVEL[k] + (g.estimates[k] == null ? (g.estimateError ? '' : ' …') : ' ≈ ' + size(g.estimates[k]));
function stopEstimates() {
  clearTimeout(estimateTimer);
  if (!estimator) return;
  estimator.controller.abort();
  estimator.pool?.stop(new DOMException('stopped', 'AbortError'));
  estimator = null;
}
function scheduleEstimates() {
  if (estimator && (!pending(estimator.game) || queue.running || viewing)) stopEstimates();
  if (estimator || queue.running || viewing || $('queue').hidden) return;
  clearTimeout(estimateTimer);
  if (queue.games.some(needsEstimate)) estimateTimer = setTimeout(estimateNext, 100);
}
async function estimateNext() {
  const g = queue.games.find(needsEstimate);
  if (!g || estimator || viewing || queue.running || $('queue').hidden) return;
  const job = estimator = { game: g, controller: new AbortController() };
  try {
    const game = g.game || await queue.open(g, job.controller.signal);
    if (job !== estimator) return;
    job.pool = await Pool.start(workers, ahead);
    if (job !== estimator) return job.pool.stop(new Error('cancelled'));
    const choices = g.level === 'custom' ? [...LEVELS, 'custom'] : LEVELS;
    for (const k of choices) {
      if (job !== estimator) return;
      if (g.estimates[k] != null) continue;
      const result = await estimate(game, job.pool, k, 24, false, queue.packSpeed);
      if (job !== estimator) return;
      g.estimates[k] = result.after;
      g.fileCounts[k] = result.filesAfter;
      changed(g);
    }
  } catch (e) {
    if (job === estimator) g.estimateError = e.message || 'Unavailable';
  } finally {
    job.pool?.stop(new Error('estimate finished'));
    if (job === estimator) { estimator = null; changed(g); }
  }
}
function showTotals(games) {
  const waiting = games.filter(pending);
  LEVELS.forEach((k, i) => {
    const values = waiting.map(g => g.estimates[g.level || k]);
    const count = values.filter(v => v != null).length;
    totals[i].textContent = !waiting.length ? '' : count === waiting.length ?
      'About ' + size(values.reduce((a, b) => a + b, 0)) :
      waiting.some(g => g.estimateError) ? 'Estimate incomplete' : (queue.running ? 'Estimated ' : 'Estimating ') + count + '/' + waiting.length;
  });
}
const rows = new Map();
function row(g) {
  if (!rows.has(g)) {
    const r = { li: el('li'), name: el('b'), about: el('span', { className: 'hint' }), state: el('span', { className: 'state' }), note: el('p', { className: 'hint' }),
      est: el('p', { className: 'hint estimates' }), bar: el('progress', { max: 1, value: 0 }), tools: el('div', { className: 'tools' }), sizes: el('span', { className: 'sizes' }) };
    r.li.append(el('div', { className: 'line' }, el('div', { className: 'who' }, r.name, r.about), r.sizes, r.state), r.est, r.bar, r.note, r.tools);
    rows.set(g, r);
  }
  return rows.get(g);
}
function draws(g) {
  const r = row(g), state = g.state === 'packing' ? g.stop.signal.aborted ? 'Cancelling' : queue.paused ? 'Paused' : g.phase === 'zip' ? 'Making ZIP' : g.phase === 'check' ? 'Checking' : 'Packing' : STATE[g.state];
  r.li.className = 's-' + g.state;
  r.name.textContent = g.name;
  r.about.textContent = g.engine ? `${engineName(g.engine)} · ${many(g.count, 'file', 'files')}` : g.state === 'reading' && g.looked ? looked(g) : g.state === 'reading' && g.found ? many(g.found, 'file', 'files') + ' found' : '';
  const count = pending(g) ? g.fileCounts[queue.levelOf(g)] : null;
  if (count != null) r.about.textContent = `${engineName(g.engine)} · ${fileChange(g.count, count, true)}`;
  if (g.state === 'done' && g.report?.files_after != null) {
    const { files_before, files_after } = g.report;
    r.about.textContent = `${engineName(g.engine)} · ${fileChange(files_before, files_after, false)}`;
  }
  r.state.textContent = state;
  r.sizes.textContent = g.state === 'done' ? `${size(g.before)} → ${size(g.after)}, ${saved(g.before, g.after)}` : g.before ? size(g.before) : '';
  r.est.hidden = !pending(g);
  if (pending(g)) {
    const text = g.estimateError ? 'Estimate unavailable. ' + g.estimateError : LEVELS.map(k => choice(g, k)).join(' · ');
    const info = [text, g.level === 'custom' && choice(g, 'custom'), g.cardHint].filter(Boolean).join(' · ');
    if (r.est.textContent !== info) r.est.textContent = info;
    if (r.pick && g.level === 'custom' && r.pick.querySelector('[value=custom]'))
      r.pick.querySelector('[value=custom]').textContent = choice(g, 'custom');
    if (r.pick) LEVELS.forEach((k, i) => { const opt = r.pick.options[i + 1]; if (opt.text !== choice(g, k)) opt.text = choice(g, k); });
  }
  // A single game's overall bar already includes verification and ZIP creation.
  const batch = queue.games.length > 1;
  r.bar.hidden = !batch || g.state !== 'packing';
  r.bar.value = g.part || 0;
  r.bar.setAttribute('aria-label', g.name);
  if (g.state === 'packing') {
    const stage = g.phase === 'zip' ? 'Making ZIP' : g.phase === 'check' ? 'Reading the copy back' :
      `${(g.done || 0).toLocaleString('en')} of ${many(g.of || g.count, 'file', 'files')}`;
    const eta = batch && g.phase === 'pack' && g.seconds > 4 && g.part > 0.02 && !queue.paused;
    r.note.textContent = (batch ? percent(g.part, 1) + ', ' : '') + stage +
      (eta ? `, ${time(g.seconds * (1 / g.part - 1))} left` : '');
  } else r.note.textContent = g.state === 'done' && g.old ? 'Finished before the page was loaded again.' : g.note;
  r.note.hidden = !r.note.textContent;
  // The buttons are only made anew when the state changed, so that the keyboard keeps its place.
  const busy = queue.running, key = [g.state, g.level === 'custom', busy, g.zip ? 'zip' : ''].join();
  if (r.key === key) { if (r.pick) r.pick.value = g.level || ''; return; }
  const had = r.tools.contains(document.activeElement) && document.activeElement.dataset.do;
  r.key = key; r.pick = null;
  const button = (id, text, label, act) => { const b = el('button', { onclick: act }, text); b.dataset.do = id; b.setAttribute('aria-label', `${label} ${g.name}`); return b; };
  const t = [];
  if (['waiting', 'reading', 'asks'].includes(g.state)) {
    if (g.state === 'asks') t.push(button('both', 'Keep both', 'Make another copy of', () => queue.answer(g, true)), button('keep', 'Skip', 'Skip', () => queue.answer(g, false)));
    r.pick = el('select', { value: '', onchange: () => { g.level = r.pick.value || null; changed(null); } }, el('option', { value: '' }, 'Quality: as above'), ...LEVELS.map(v => el('option', { value: v }, choice(g, v))));
    if (g.level === 'custom') r.pick.append(el('option', { value: 'custom' }, choice(g, 'custom')));
    r.pick.dataset.do = 'level';
    r.pick.setAttribute('aria-label', `Quality for ${g.name}`);
    r.pick.value = g.level || '';
    t.push(r.pick);
    if (g.state === 'waiting' && !busy) t.push(button('look', 'Details', 'Details of', () => look(g)));
    t.push(button('up', '↑', 'Move up:', () => moved(g, -1)), button('down', '↓', 'Move down:', () => moved(g, 1)));
  }
  if (g.state === 'packing') t.push(twice(button('cancel', 'Cancel', 'Cancel', null), 'Really cancel? The copy is deleted', () => queue.cancel(g)));
  if (['failed', 'skipped'].includes(g.state) && (g.dir || g.handle || g.files)) t.push(button('retry', 'Try again', 'Try again:', () => { queue.retry(g); if (!queue.running && queue.chosen) start(); }));
  if (g.zip) {
    const a = el('a', { className: 'main button', href: g.zip, download: g.name + '.zip' }, 'Save ZIP (' + size(g.zipSize) + ')');
    a.dataset.do = 'zip';
    t.push(a);
  }
  if (g.state === 'done' && g.report) t.push(el('details', {}, el('summary', {}, 'What changed'), report(g.report)));
  if (g.state !== 'packing') {
    const remove = () => {
      const i = queue.games.indexOf(g);
      queue.remove(g);
      const next = queue.games[Math.min(i, queue.games.length - 1)];
      if (next) row(next).tools.querySelector('[data-do=remove]')?.focus(); else { say(); show('choose'); $('pick').focus(); }
    };
    const b = button('remove', g.zip ? 'Remove ZIP' : 'Remove', 'Remove from the list:', remove);
    t.push(g.zip ? twice(b, 'Saved your ZIP? Click again to discard it', remove) : b);
  }
  r.tools.replaceChildren(...t);
  if (had) (r.tools.querySelector(`[data-do=${had}]`) || r.tools.querySelector('button, select'))?.focus();
}
function moved(g, by) {
  if (!queue.move(g, by)) return;
  row(g).tools.querySelector(by < 0 ? '[data-do=up]' : '[data-do=down]').focus();
  $('live').textContent = `${g.name} is number ${queue.games.indexOf(g) + 1} of ${queue.games.length}`;
}
// Copy only the displayed, allowlisted summary. Reports can contain local filenames.
function diagnostics(text) {
  const line = el('p', { className: 'packingDetails' }, text);
  const status = el('span', { role: 'status' });
  const copy = el('button', { type: 'button', className: 'copyDiagnostics' }, 'Copy diagnostic info');
  copy.onclick = async () => {
    try {
      await navigator.clipboard.writeText(text);
      status.textContent = 'Copied.';
    } catch {
      const range = document.createRange();
      range.selectNodeContents(line);
      const selection = window.getSelection();
      selection?.removeAllRanges();
      selection?.addRange(range);
      status.textContent = 'Clipboard unavailable. Copy the selected line manually.';
    }
  };
  return el('div', {}, line, copy, ' ', status);
}
function report(r) {
  const line = (cls, ...cells) => el('tr', { className: cls }, ...cells.map(c => el('td', {}, c))), kinds = [...new Set(r.kinds.map(k => k.kind))];
  return el('div', {}, diagnostics(packingDetails(r)),
  el('p', { className: 'hint' }, `On a memory card with 64 KB blocks: ${size(r.card_before_64k)} before, ${size(r.card_after_64k)} after. ` +
    `Took ${r.seconds < 60 ? Math.round(r.seconds) + ' seconds' : time(r.seconds)}. Packed data checked before saving.` +
    (r.skipped ? ` ${many(r.skipped, 'picture was', 'pictures were')} too large for this browser and stayed as they are.` : '')),
  el('table', {}, el('tr', {}, ...['', 'Files', 'Before', 'After'].map(t => el('th', {}, t))), ...kinds.flatMap(k => r.kinds.filter(x => x.kind === k)
    .filter((x, i, all) => !x.how || all.length > 2 || x.how !== 'original')
    .map(x => line(x.how ? 'part' : '', x.how ? (x.how === 'original' ? 'unchanged' : x.how) : NAMES[k] || k, x.files.toLocaleString('en'), size(x.before), size(x.after)))),
  ...Object.entries(r.left_out).map(([k, n]) => line('', `Left out: ${k}`, '', size(n), '0 KB'))));
}

let drawn = 0, told = '';
const looked = g => `${g.looked[0].toLocaleString('en')} of ${many(g.looked[1], 'file', 'files')}`;
function changed(g) {
  if (g?.state === 'packing') draws(g);
  if (g?.looked && !looking && (g.state === 'reading' || g === viewing && !g.game)) $('readCount').textContent = looked(g);
  // Progress comes many times a second.
  if (g?.state === 'packing' && Date.now() - drawn < 200 && !g.stop.signal.aborted) return;
  drawn = Date.now();
  const all = queue.games, busy = queue.running;
  scheduleEstimates();
  showTotals(all);
  if (!g || g.state !== 'packing') for (const x of all) draws(x);
  for (const x of rows.keys()) if (!all.includes(x)) { rows.get(x).li.remove(); rows.delete(x); }
  all.forEach((x, i) => { const li = row(x).li; if ($('list').children[i] !== li) $('list').insertBefore(li, $('list').children[i] || null); });

  const done = all.filter(x => x.state === 'done'), open = queue.count('waiting', 'reading', 'packing'), asks = queue.count('asks'), bad = queue.count('failed'), skipped = queue.count('skipped');
  const before = done.reduce((n, x) => n + x.before, 0), after = done.reduce((n, x) => n + x.after, 0), over = done.length > 0 && !busy && !open && !asks;
  const p = queue.progress();
  $('queueTitle').textContent = busy ? queue.paused ? 'Paused' : all.length === 1 ? 'Packing' : `Packing ${Math.min(all.length, done.length + bad + skipped + 1)} of ${all.length}` :
    over ? `Ready · ${saved(before, after)}` : many(all.length, 'game', 'games');
  $('overall').hidden = !busy;
  $('allProgress').value = p.part;
  $('allText').textContent = [`${percent(p.part, 1)}`, all.length > 1 && `${done.length} done`, bad && `${bad} failed`, skipped && `${skipped} skipped`, asks && `${asks} waiting for your answer`,
    before > after && `${size(before - after)} saved so far`, !queue.paused && p.left > 0 && `${time(p.left)} left`].filter(Boolean).join(' · ');
  document.title = busy ? `${percent(p.part, 1)} · ${TITLE}` : TITLE;
  $('result').hidden = !over;
  if (over) {
    $('sizes').replaceChildren(...[['Before', before], ['After', after]].map(([n, v]) => {
      const i = el('i'); i.style.width = 100 * v / Math.max(before, after) + '%';
      return el('div', {}, el('span', {}, n), i, el('b', {}, size(v)));
    }));
    $('card').textContent = `${many(done.length, 'game', 'games')} packed` + (bad ? `, ${bad} failed` : '') + (skipped ? `, ${skipped} skipped` : '') + '. Packed data checked before saving.';
  }
  $('packSpeed').disabled = $('cpuUsage').disabled = busy;
  $('quality').hidden = !queue.count('waiting', 'reading', 'asks');
  $('start').hidden = busy || !queue.count('waiting', 'reading');
  $('start').textContent = !canWrite ? 'Pack into ZIPs' : queue.chosen ? 'Start' : 'Choose where to save';
  $('pause').hidden = !busy;
  $('pause').textContent = queue.paused ? 'Continue' : 'Pause';
  $('cancelAll').hidden = !busy;
  $('place').hidden = !canWrite || !queue.chosen || (busy && !queue.paused) || queue.current !== null;
  $('useZip').hidden = !canWrite || !!queue.current || (busy && !queue.paused);
  $('clear').hidden = !done.some(g => !g.zip) && !bad && !skipped;
  const need = all.filter(x => ['waiting', 'packing'].includes(x.state)).reduce((n, x) => n + x.before, 0);
  $('need').textContent = !need ? '' : (canWrite ? `Have up to ${size(need)} free. The copies go to “${PARENT}”${queue.chosen ? ` in “${queue.chosen.name}”` : ''}, one folder for each game.` : `Have up to ${size(need)} free for the ZIPs.`) + (busy ? phone ? ' Keep this page open and the screen on: phones stop pages in the background.' : ' Keep this tab open. You can use other programs.' : '');
  $('after').hidden = !done.length || open > 0;
  if (!$('after').hidden) steps(done);
  // Trouble that stops everything, and copies that are in the way.
  const trouble = queue.paused && queue.why || (asks && !queue.count('packing') ? 'asks' + asks : '');
  if (trouble !== told) {
    told = trouble;
    if (trouble.startsWith('asks')) say(asks === 1 ? `“${PARENT}” already has a copy of “${all.find(x => x.state === 'asks').name}”.` : `“${PARENT}” already has copies of ${asks} of these games.`,
      el('button', { id: 'bothAll', onclick: () => answer(true) }, asks === 1 ? 'Keep both' : 'Keep all copies'), el('button', { id: 'skipAll', onclick: () => answer(false) }, asks === 1 ? 'Skip' : 'Skip these'));
    else say(trouble);
  }
  if (!busy) try {
    sessionStorage.setItem('finished', JSON.stringify(done.filter(x => !x.zip).map(({ name, engine, count, before, after, report }) => ({ name, engine, count, before, after, report }))));
  } catch { /* no room or not allowed: the list is just not kept */ }
}
function answer(keepBoth) {
  for (const g of queue.games.filter(g => g.state === 'asks')) queue.answer(g, keepBoth);
  if (keepBoth && !queue.running) start();
}
function steps(done) {
  const code = t => el('code', {}, t), li = (...c) => el('li', {}, ...c), one = done.length === 1;
  const web = done.some(g => /^M[VZ]$/.test(g.engine));
  const old = done.some(g => ['XP', 'VX', 'VX Ace', '2000/2003'].includes(g.engine));
  $('steps').replaceChildren(
    li(...(canWrite ? ['Open ', code(PARENT), ' where you saved it. '] : phone ? ['Send the ZIP to the Vita by USB or FTP. There, open it in VitaShell with Cross. '] : [one ? 'Unzip it. ' : 'Unzip them. ']), phone ? 'Press Triangle on the game folder and choose Copy. Then press Triangle and choose Paste in ' : one ? 'Copy the folder ' : 'Copy the folders in it', ...(one && !phone ? [code(done[0].name)] : []), phone ? '' : ' to ', code('ux0:/data/hardrpg/games/'), phone ? '. Then delete the ZIP.' : ' on the Vita, by USB or FTP.'),
    li('Keep the folder names. HardRPG uses them to find your settings, artwork and save backups.'),
    li('Already playing on the Vita? Back up your saves and move the old folder out of ', code('games'), ' before copying the new one.',
      ...(web ? [' For MV and MZ, copy your ', code('save'), ' folder into the new game.'] : []),
      ...(old ? [' For older RPG Maker games, copy your ', code('Save…'), ' files.'] : [])),
    li('Keep your originals. Packed copies only run in HardRPG.'));
}

// What was finished before the page was loaded again.
try {
  for (const g of JSON.parse(sessionStorage.getItem('finished')) || []) queue.games.push({ ...g, id: ++queue.id, state: 'done', old: true, note: '' });
  if (queue.games.length) { changed(null); show('queue'); }
} catch { /* storage may be disabled */ }
if (!window.WebAssembly || !window.Worker || !crypto.subtle || !AbortSignal.prototype.throwIfAborted) {
  $('loading').textContent = 'This browser lacks required packing features. Open this page over HTTPS in a current browser.';
} else {
  $('loading').hidden = true;
  $('pick').disabled = $('pickZip').disabled = false;
}
