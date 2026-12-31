// The page of the HardRPG Game Packer.
// Copyright (C) 2026 Asukate - GNU General Public License v3.
import { findGames } from './find.js';
import { PARENT, folderTree, pickedTree, readPicked } from './folders.js';
import { Pool, estimate } from './pack.js';
import { Queue, total } from './queue.js';
import { LEVELS, NotAGame, kindOf } from './rules.js';
import { Store } from './store.js';
import { readZip } from './zip.js';

const $ = id => document.getElementById(id);
// iPads call themselves Macintosh, but a Mac has no touch screen.
const phone = /Android|iPhone|iPad|iPod/.test(navigator.userAgent) || (/Macintosh/.test(navigator.userAgent) && navigator.maxTouchPoints > 1);
// A phone gets a ZIP even when it could write folders: one file is easier to send to the Vita.
// Browsers on Windows refuse to write .ini and .dll files into a folder, and every XP, VX and VX Ace game has a Game.ini (#140).
const canPick = !phone && 'showDirectoryPicker' in window, canWrite = canPick && !/Windows/.test(navigator.userAgent);
const store = canWrite ? null : Store.open(phone ? 3e8 : 1e9, phone ? 4e9 : Infinity);
const cores = navigator.hardwareConcurrency || 4;
// Half of the processor, so that the computer stays usable. ?workers=N for tests.
const workers = Math.max(1, Number(new URLSearchParams(location.search).get('workers')) || Math.min(phone ? 2 : 8, Math.floor(cores / 2)));
const ahead = (phone ? 48 : 192) << 20;
const KINDS = [['picture', 'Pictures'], ['sound', 'Music and sounds'], ['video', 'Videos'], ['data', 'Data and scripts'], ['other', 'Other files'], ['drop', 'Not needed on the Vita']];
const NAMES = { picture: 'Pictures', sound: 'Music and sounds', video: 'Videos', data: 'Data and scripts', fonts: 'Fonts', other: 'Other files' };
const LEVEL = { lossless: 'No loss', balanced: 'Balanced', small: 'Smallest' };
const TITLE = 'HardRPG Game Packer';

const size = n => n >= 1e9 ? (n / 1e9).toFixed(n >= 1e10 ? 1 : 2) + ' GB' : n >= 1e5 ? (n / 1e6).toFixed(n >= 1e7 ? 0 : 1) + ' MB' : Math.max(n ? 1 : 0, Math.round(n / 1e3)) + ' KB';
const percent = (a, b) => Math.round(100 * a / Math.max(1, b)) + '%';
const saved = (before, after) => after <= before ? `${percent(before - after, before)} smaller` : 'not smaller';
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

const queue = new Queue({ workers, ahead, canWrite, store, explain, onChange: changed });
let looking = null, viewing = null, pool = null, run = 0, views, at = 0;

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
  $('pick').hidden = !('webkitdirectory' in $('files'));
  $('add').hidden = true; $('addZip').textContent = 'Add games';
  $('how').textContent = 'Choose the ZIP of a game. You get a smaller ZIP. Your file stays as it is, and nothing is uploaded.';
}
if (document.documentElement.classList.contains('site')) {   // the site has a film of every step (website/tutorial)
  const film = $('film'), name = phone ? 'pack-phone' : canWrite ? 'pack-pc' : 'pack-zip';
  film.classList.toggle('tall', phone);
  film.src = `../app/${name}.mp4`;
  film.hidden = false;
  if (!matchMedia('(prefers-reduced-motion: reduce)').matches) film.play().catch(() => {});
}
if (!canWrite) $('thenCopy').replaceChildren('Copy the ZIP to the Vita. In VitaShell, open the ZIP with Cross. Press Triangle on the game folder and choose Copy. Go to ', el('code', {}, 'ux0:/data/hardrpg/games/'), ', press Triangle and choose Paste. Then delete the ZIP.');
store?.then(async s => {
  if (!s.disk) return support(`In this window only games up to ${size(s.limit)} are possible. Is it a private window? Use a normal one for bigger games.`);
  const free = await s.free();
  support(free < s.limit && free < 2e10 ? `Works here for games up to about ${size(free)}.` : phone ? 'Works for games up to 4 GB.' : '');
});
$('pickZip').onclick = $('addZip').onclick = () => { say(); $('zips').click(); };
$('zips').onchange = e => { const f = [...e.target.files]; e.target.value = ''; if (f.length) bringZips(f).catch(failed); };
async function bringZips(files, plain = 0) {
  $('readTitle').textContent = 'Reading the ZIP';
  $('readCount').textContent = '';
  show('reading');
  const ok = [], bad = [];
  for (const f of files) try { ok.push(await readZip(f)); } catch (e) { bad.push({ path: f.name, why: explain(e, 'read').replace(/\.$/, '') }); }
  if (ok.length) return bring(ok, plain, bad);
  home();
  tell('Not added:', bad.map(b => `${b.path}: ${b.why}.`));
}
$('pick').onclick = $('add').onclick = async () => {
  say();
  if (!canPick) return $('files').click();
  try { await bring([await showDirectoryPicker({ id: 'game', mode: 'read' })]); } catch (e) { if (e.name !== 'AbortError') failed(e); }
};
$('files').onchange = e => { try { const f = readPicked(e.target.files); if (f.files.length) bring([f]).catch(failed); } catch (x) { failed(x); } e.target.value = ''; };
for (const t of ['dragover', 'dragleave', 'drop']) addEventListener(t, e => {
  e.preventDefault();
  $('drop').classList.toggle('over-it', t === 'dragover');
  $('queue').classList.toggle('over-it', t === 'dragover');
});
addEventListener('drop', async e => {
  if (looking) return;
  say();
  // All of them have to be asked for before the first wait: the list is gone after it.
  const zips = [...e.dataTransfer.files].filter(f => /\.zip$/i.test(f.name));
  const all = await Promise.all([...e.dataTransfer.items].map(i => i.getAsFileSystemHandle?.()));
  const folders = all.filter(h => h?.kind === 'directory');
  if (folders.length) bring(folders, all.length - folders.length).catch(failed);
  else if (zips.length) bringZips(zips, all.length - zips.length).catch(failed);
  else say(all.some(Boolean) ? 'That is a file. Drop the whole game folder, or a ZIP of it.' : 'Dropping a folder does not work in this browser. Use the button.');
});
function failed(e) {
  looking = null;
  home();
  if (e.name !== 'AbortError') say(explain(e, 'read'));
}
const home = () => show(queue.games.length ? 'queue' : 'choose');
$('stopReading').onclick = () => { looking?.abort(); const g = queue.games.length === 1 && queue.games[0]; if (g?.state === 'reading') { queue.remove(g); home(); } };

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
  looking = null;
  if (games.length > 1 && games.some(g => g.inside)) return checklist(games, others);
  await take(games, others, plain);
}
async function take(games, others, plain = 0) {
  const first = !queue.games.some(g => g.state !== 'done') && !queue.running, added = [], twice = [];
  for (const { tree, path } of games) {
    const g = await queue.add(tree.handle ? { name: tree.name, handle: tree.handle } : { name: tree.name, files: tree.list });
    g ? added.push(g) : twice.push(path);
  }
  const notes = [...others.map(o => `${o.path}: ${o.why}.`), ...twice.map(p => `${p}: already in the list.`), ...(plain ? [`${many(plain, 'file', 'files')}: only folders and ZIPs can be added.`] : [])];
  if (first && added.length === 1) {
    $('readTitle').textContent = 'Reading the game';
    show('reading');
    await added[0].reading;
    if (queue.games.includes(added[0]) && added[0].state === 'waiting') look(added[0]); else home();
  } else home();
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
  const mine = ++run;
  viewing = g;
  if (!g.game) {
    $('readTitle').textContent = 'Reading the game';
    $('readCount').textContent = '';
    show('reading');
    try { g.game = await queue.open(g); } catch (e) { viewing = null; home(); return say(explain(e, 'read')); }
    if (mine !== run) return void (g.game = null);
  }
  const game = g.game, sums = Object.fromEntries(KINDS.map(k => [k[0], 0]));
  for (const f of game.items) sums[kindOf(f.path) in sums ? kindOf(f.path) : 'other'] += f.size;
  for (const f of game.drop) sums.drop += f.size;
  $('engine').textContent = `RPG Maker ${game.engine}` + (game.title !== g.name ? ` · ${game.title}` : '');
  $('gameName').textContent = g.name;
  $('total').textContent = `${size(g.before)}, ${many(g.count, 'file', 'files')}`;
  const used = KINDS.filter(k => sums[k[0]]);
  $('bar').replaceChildren(...used.map(([k]) => { const i = el('i', { className: 'k-' + k }); i.style.flexGrow = sums[k]; return i; }));
  $('legend').replaceChildren(...used.map(([k, n]) => el('li', {}, el('i', { className: 'k-' + k }), n, el('span', {}, size(sums[k])))));
  const alone = queue.games.filter(x => x.state !== 'done').length === 1;
  $('toList').textContent = alone ? 'Add more games' : 'Back to the list';
  $('pack').hidden = !alone;
  $('pack').textContent = !canWrite ? 'Pack into a ZIP' : queue.chosen ? 'Start' : 'Choose where to save';
  $('needOne').textContent = !alone ? '' : canWrite ? `Have about ${size(g.before)} free. The copy goes to a new folder named “${PARENT}”.` : `Have about ${size(g.before)} free. Keep this page open and the screen on.`;
  document.querySelector(`[name=gameLevel][value=${queue.levelOf(g)}]`).checked = true;
  $('compare').hidden = true;
  views = null;
  for (const k of LEVELS) $('size-' + k).replaceChildren('…', el('small', {}, ' estimating'));
  show('game');
  try {
    let estimates = {};
    pool ||= await Pool.start(workers);
    for (const k of LEVELS) {
      const r = estimates[k] = await estimate(game, pool, k);
      if (mine !== run) return;
      $('size-' + k).replaceChildren(`about ${size(r.after)}`, el('small', {}, ` ${percent(r.after, g.before)} · ${time(r.seconds * 1.3)}`));
    }
    // The pictures "smallest" changes most freely, and what each level makes of them.
    const of = (k, f) => estimates[k].samples.find(s => s.f === f && s.kind === 'picture');
    views = estimates.small.samples.filter(s => s.kind === 'picture' && !['original', 'lossless WebP'].includes(s.how))
      .map(s => ({ f: s.f, small: s, balanced: of('balanced', s.f) }));
    at = 0;
    await compare();
  } catch (e) { if (mine === run) say(explain(e, 'pack')); }
}
function leave(keep = false) {
  ++run;
  halt();
  if (viewing && !keep) viewing.game = null;
  viewing = views = null;
}
const level = () => document.querySelector('[name=gameLevel]:checked').value;
for (const r of document.querySelectorAll('[name=gameLevel]')) r.onchange = () => {
  if (queue.games.length === 1) { queue.level = level(); document.querySelector(`[name=level][value=${level()}]`).checked = true; }
  else viewing.level = level() === queue.level ? null : level();
  changed(viewing);
  compare();
};
$('toList').onclick = () => { leave(); say(); show('queue'); $('queueTitle').focus(); };
$('pack').onclick = () => start();

// ---- compare ----
let pan = { x: 0, y: 0 }, pictures = null;
async function compare() {
  $('compare').hidden = level() === 'lossless' || !views;
  if ($('compare').hidden) return;
  const none = !views.length;
  for (const id of ['prev', 'next']) $(id).disabled = views.length < 2;
  document.querySelector('.pair').hidden = none;
  $('which').textContent = none ? '' : `${at + 1} of ${views.length}`;
  if (none) return void ($('pictureName').textContent = 'None of the pictures tried would lose quality in this game.');
  const v = views[at], chosen = level(), made = v[chosen], mine = run, t = viewing.game.task(v.f, chosen);
  const file = await v.f.file(), packed = made?.data ? new Blob([made.data]) : file, scale = viewing.game.view;
  const [a, b] = await Promise.all([
    pool.run({ type: 'view', file, crypt: t.crypt, gameKey: viewing.game.key, scale }),
    pool.run({ type: 'view', file: packed, crypt: made?.data ? null : t.crypt, gameKey: viewing.game.key, scale }),
  ]);
  if (mine !== run || views[at] !== v || level() !== chosen || !a?.data || !b?.data) return;
  pictures = await Promise.all([a, b].map(p => createImageBitmap(new ImageData(new Uint8ClampedArray(p.data.buffer), p.w, p.h))));
  $('sizeA').textContent = size(v.f.size);
  $('sizeB').textContent = made?.data ? `${size(made.data.length)}, ${made.how}` : 'Stays as it is';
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
$('prev').onclick = () => { at = (at + views.length - 1) % views.length; compare(); };
$('next').onclick = () => { at = (at + 1) % views.length; compare(); };
function halt(why = new DOMException('stopped', 'AbortError')) { pool?.stop(why); pool = null; }

// ---- 3: the list ----
async function place() {
  const chosen = await showDirectoryPicker({ id: 'save', mode: 'readwrite', startIn: 'documents' });
  const inside = await queue.saveTo(chosen);
  if (inside) say(queue.games.length === 1 ? 'That is the game itself. Choose a folder outside the game.' : `That folder is inside the game “${inside}”. Choose a folder outside your games.`);
  return !inside;
}
async function start() {
  say();
  try {
    if (canWrite && !queue.chosen && !await place()) return;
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
$('clear').onclick = () => { for (const g of queue.games.filter(g => ['done', 'skipped', 'failed'].includes(g.state) && !(g.zip && !g.saved))) queue.remove(g); if (!queue.games.length) { say(); show('choose'); } else $('queueTitle').focus(); };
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
addEventListener('beforeunload', e => { if (queue.running || queue.games.some(g => g.zip && !g.saved)) e.preventDefault(); });

const STATE = { reading: 'Reading', waiting: 'Waiting', asks: 'Your answer', packing: 'Packing', done: 'Done', failed: 'Failed', skipped: 'Skipped' };
const rows = new Map();
function row(g) {
  if (!rows.has(g)) {
    const r = { li: el('li'), name: el('b'), about: el('span', { className: 'hint' }), state: el('span', { className: 'state' }), note: el('p', { className: 'hint' }),
      bar: el('progress', { max: 1, value: 0 }), tools: el('div', { className: 'tools' }), sizes: el('span', { className: 'sizes' }) };
    r.li.append(el('div', { className: 'line' }, el('div', { className: 'who' }, r.name, r.about), r.sizes, r.state), r.bar, r.note, r.tools);
    rows.set(g, r);
  }
  return rows.get(g);
}
function draws(g) {
  const r = row(g), state = g.state === 'packing' ? g.stop.signal.aborted ? 'Cancelling' : queue.paused ? 'Paused' : g.phase === 'check' ? 'Checking' : 'Packing' : STATE[g.state];
  r.li.className = 's-' + g.state;
  r.name.textContent = g.name;
  r.about.textContent = g.engine ? `RPG Maker ${g.engine} · ${many(g.count, 'file', 'files')}` : g.state === 'reading' && g.looked ? looked(g) : g.state === 'reading' && g.found ? many(g.found, 'file', 'files') + ' found' : '';
  r.state.textContent = state;
  r.sizes.textContent = g.state === 'done' ? `${size(g.before)} → ${size(g.after)}, ${saved(g.before, g.after)}` : g.before ? size(g.before) : '';
  r.bar.hidden = g.state !== 'packing';
  r.bar.value = g.phase === 'check' ? 1 : g.part || 0;
  r.bar.setAttribute('aria-label', g.name);
  r.note.textContent = g.state === 'packing' ? (g.phase === 'check' ? 'Reading the copy back' : `${percent(g.part, 1)}, ${(g.done || 0).toLocaleString('en')} of ${many(g.of || g.count, 'file', 'files')}` +
    (g.seconds > 4 && g.part > 0.02 && !queue.paused ? `, ${time(g.seconds * (1 / g.part - 1))} left` : '')) : g.state === 'done' && g.old ? 'Finished before the page was loaded again.' : g.note;
  r.note.hidden = !r.note.textContent;
  // The buttons are only made anew when the state changed, so that the keyboard keeps its place.
  const busy = queue.running, key = [g.state, busy, g.zip ? 'zip' : '', g.saved].join();
  if (r.key === key) { if (r.pick) r.pick.value = g.level || ''; return; }
  const had = r.tools.contains(document.activeElement) && document.activeElement.dataset.do;
  r.key = key; r.pick = null;
  const button = (id, text, label, act) => { const b = el('button', { onclick: act }, text); b.dataset.do = id; b.setAttribute('aria-label', `${label} ${g.name}`); return b; };
  const t = [];
  if (['waiting', 'reading', 'asks'].includes(g.state)) {
    if (g.state === 'asks') t.push(button('replace', 'Replace it', 'Replace the copy of', () => queue.answer(g, true)), button('keep', 'Keep it', 'Keep the copy of', () => queue.answer(g, false)));
    r.pick = el('select', { value: '', onchange: () => { g.level = r.pick.value || null; changed(null); } }, el('option', { value: '' }, 'Quality: as above'), ...Object.entries(LEVEL).map(([v, n]) => el('option', { value: v }, n)));
    r.pick.dataset.do = 'level';
    r.pick.setAttribute('aria-label', `Quality for ${g.name}`);
    r.pick.value = g.level || '';
    t.push(r.pick);
    if (g.state === 'waiting' && !busy) t.push(button('look', 'Details', 'Details of', () => look(g)));
    t.push(button('up', '↑', 'Move up:', () => moved(g, -1)), button('down', '↓', 'Move down:', () => moved(g, 1)));
  }
  if (g.state === 'packing') t.push(twice(button('cancel', 'Cancel', 'Cancel', null), 'Really cancel? The copy is deleted', () => queue.cancel(g)));
  if (['failed', 'skipped'].includes(g.state) && (g.handle || g.files)) t.push(button('retry', 'Try again', 'Try again:', () => { queue.retry(g); if (!queue.running && queue.chosen) start(); }));
  if (g.zip) { const a = el('a', { className: 'main button', href: g.zip, download: g.name + '.zip', onclick: () => { g.saved = true; setTimeout(() => changed(g)); } }, g.saved ? 'Save ZIP again' : 'Save ZIP'); a.dataset.do = 'zip'; t.push(a); }
  if (g.state === 'done' && g.report) t.push(el('details', {}, el('summary', {}, 'What changed'), report(g.report)));
  if (g.state !== 'packing') t.push(button('remove', 'Remove', 'Remove from the list:', () => {
    const i = queue.games.indexOf(g);
    queue.remove(g);
    const next = queue.games[Math.min(i, queue.games.length - 1)];
    if (next) row(next).tools.querySelector('[data-do=remove]')?.focus(); else { say(); show('choose'); $('pick').focus(); }
  }));
  r.tools.replaceChildren(...t);
  if (had) (r.tools.querySelector(`[data-do=${had}]`) || r.tools.querySelector('button, select'))?.focus();
}
function moved(g, by) {
  if (!queue.move(g, by)) return;
  row(g).tools.querySelector(by < 0 ? '[data-do=up]' : '[data-do=down]').focus();
  $('live').textContent = `${g.name} is number ${queue.games.indexOf(g) + 1} of ${queue.games.length}`;
}
function report(r) {
  const line = (cls, ...cells) => el('tr', { className: cls }, ...cells.map(c => el('td', {}, c))), kinds = [...new Set(r.kinds.map(k => k.kind))];
  return el('div', {}, el('p', { className: 'hint' }, `On a memory card with 64 KB blocks: ${size(r.card_before_64k)} before, ${size(r.card_after_64k)} after. ` +
    `Took ${r.seconds < 60 ? Math.round(r.seconds) + ' seconds' : time(r.seconds)}. Every file was checked.` +
    (r.skipped ? ` ${many(r.skipped, 'picture was', 'pictures were')} too large for this browser and stayed as they are.` : '')),
  el('table', {}, el('tr', {}, ...['', 'Files', 'Before', 'After'].map(t => el('th', {}, t))), ...kinds.flatMap(k => r.kinds.filter(x => x.kind === k)
    .filter((x, i, all) => !x.how || all.length > 2 || x.how !== 'original')
    .map(x => line(x.how ? 'part' : '', x.how ? (x.how === 'original' ? 'unchanged' : x.how) : NAMES[k] || k, x.files.toLocaleString('en'), size(x.before), size(x.after)))),
  ...Object.entries(r.left_out).map(([k, n]) => line('', `Left out: ${k}`, '', size(n), '0 KB'))));
}

let drawn = 0, told = '';
const looked = g => `${g.looked[0].toLocaleString('en')} of ${many(g.looked[1], 'file', 'files')}`;
function changed(g) {
  if (g) draws(g);
  if (g?.looked && !looking && (g.state === 'reading' || g === viewing && !g.game)) $('readCount').textContent = looked(g);
  // Progress comes many times a second.
  if (g?.state === 'packing' && Date.now() - drawn < 200) return;
  drawn = Date.now();
  const all = queue.games, busy = queue.running;
  if (!g || g.state !== 'packing') for (const x of all) draws(x);
  for (const x of rows.keys()) if (!all.includes(x)) { rows.get(x).li.remove(); rows.delete(x); }
  all.forEach((x, i) => { const li = row(x).li; if ($('list').children[i] !== li) $('list').insertBefore(li, $('list').children[i] || null); });

  const done = all.filter(x => x.state === 'done'), open = queue.count('waiting', 'reading', 'packing'), asks = queue.count('asks'), bad = queue.count('failed'), skipped = queue.count('skipped');
  const before = done.reduce((n, x) => n + x.before, 0), after = done.reduce((n, x) => n + x.after, 0), over = done.length > 0 && !busy && !open && !asks;
  const p = queue.progress();
  $('queueTitle').textContent = busy ? queue.paused ? 'Paused' : `Packing ${Math.min(all.length, done.length + bad + skipped + 1)} of ${all.length}` :
    over ? `Ready: ${size(Math.max(0, before - after))} smaller` : many(all.length, 'game', 'games');
  $('overall').hidden = !busy;
  $('allProgress').value = p.part;
  $('allText').textContent = [`${percent(p.part, 1)}`, `${done.length} done`, bad && `${bad} failed`, skipped && `${skipped} skipped`, asks && `${asks} waiting for your answer`,
    before && `${size(before - after)} saved so far`, !queue.paused && p.left > 0 && `${time(p.left)} left`].filter(Boolean).join(' · ');
  document.title = busy ? `${percent(p.part, 1)} · ${TITLE}` : TITLE;
  $('result').hidden = !over;
  if (over) {
    $('sizes').replaceChildren(...[['Before', before], ['After', after]].map(([n, v]) => {
      const i = el('i'); i.style.width = 100 * v / Math.max(before, after) + '%';
      return el('div', {}, el('span', {}, n), i, el('b', {}, size(v)));
    }));
    $('card').textContent = `${many(done.length, 'game', 'games')} packed` + (bad ? `, ${bad} failed` : '') + (skipped ? `, ${skipped} skipped` : '') + '. Every file was read back and checked.';
  }
  $('quality').hidden = !queue.count('waiting', 'reading', 'asks');
  $('start').hidden = busy || !queue.count('waiting', 'reading');
  $('start').textContent = !canWrite ? 'Pack into ZIPs' : queue.chosen ? 'Start' : 'Choose where to save';
  $('pause').hidden = !busy;
  $('pause').textContent = queue.paused ? 'Continue' : 'Pause';
  $('cancelAll').hidden = !busy;
  $('place').hidden = !canWrite || !queue.chosen || (busy && !queue.paused) || queue.current !== null;
  $('clear').hidden = !done.length && !bad && !skipped;
  const need = all.filter(x => ['waiting', 'packing'].includes(x.state)).reduce((n, x) => n + x.before, 0);
  $('need').textContent = !need ? '' : (canWrite ? `Have up to ${size(need)} free. The copies go to “${PARENT}”${queue.chosen ? ` in “${queue.chosen.name}”` : ''}, one folder for each game.` : `Have up to ${size(need)} free for the ZIPs.`) + (busy ? phone ? ' Keep this page open and the screen on: phones stop pages in the background.' : ' Keep this tab open. You can use other programs.' : '');
  $('after').hidden = !done.length || open > 0;
  if (!$('after').hidden) steps(done);
  // Trouble that stops everything, and copies that are in the way.
  const trouble = queue.paused && queue.why || (asks && !queue.count('packing') ? 'asks' + asks : '');
  if (trouble !== told) {
    told = trouble;
    if (trouble.startsWith('asks')) say(asks === 1 ? `“${PARENT}” already has a copy of “${all.find(x => x.state === 'asks').name}”.` : `“${PARENT}” already has copies of ${asks} of these games.`,
      el('button', { id: 'replaceAll', onclick: () => answer(true) }, asks === 1 ? 'Replace it' : 'Replace all'), el('button', { id: 'keepAll', onclick: () => answer(false) }, asks === 1 ? 'Keep it' : 'Keep all'));
    else say(trouble);
  }
  if (!busy) try {
    sessionStorage.setItem('finished', JSON.stringify(done.filter(x => !x.zip).map(({ name, engine, count, before, after, report }) => ({ name, engine, count, before, after, report }))));
  } catch { /* no room or not allowed: the list is just not kept */ }
}
function answer(replace) {
  for (const g of queue.games.filter(g => g.state === 'asks')) queue.answer(g, replace);
  if (replace && !queue.running) start();
}
function steps(done) {
  const code = t => el('code', {}, t), li = (...c) => el('li', {}, ...c), one = done.length === 1;
  const web = done.some(g => /^M[VZ]$/.test(g.engine)), old = done.some(g => !/^M[VZ]$/.test(g.engine));
  $('steps').replaceChildren(
    li(...(canWrite ? ['Open ', code(PARENT), ' where you saved it. '] : phone ? ['Send the ZIP to the Vita by USB or FTP. There, open it in VitaShell with Cross. '] : [one ? 'Unzip it. ' : 'Unzip them. ']), phone ? 'Press Triangle on the game folder and choose Copy. Then press Triangle and choose Paste in ' : one ? 'Copy the folder ' : 'Copy the folders in it', ...(one && !phone ? [code(done[0].name)] : []), phone ? '' : ' to ', code('ux0:/data/hardrpg/games/'), phone ? '. Then delete the ZIP.' : ' on the Vita, by USB or FTP.'),
    li('Keep the folder names. HardRPG uses them to find your settings, artwork and save backups.'),
    li('Already playing on the Vita? Move the old folder out of ', code('games'), ' first. Then copy your saves from it into the new folder: ',
      ...(web ? ['the ', code('save'), ' folder', old ? ' (MV and MZ), ' : '.'] : []), ...(old ? ['the files named ', code('Save…'), web ? ' (XP, VX and VX Ace).' : '.'] : [])),
    li('Keep your originals. Packed copies only run in HardRPG.'));
}

// What was finished before the page was loaded again.
try {
  for (const g of JSON.parse(sessionStorage.getItem('finished')) || []) queue.games.push({ ...g, id: ++queue.id, state: 'done', old: true, note: '' });
  if (queue.games.length) { changed(null); show('queue'); }
} catch { sessionStorage.removeItem('finished'); }
