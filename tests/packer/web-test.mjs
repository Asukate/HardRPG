// Called by web.sh: every way through the packer's page, and the ways it can go wrong.
import assert from 'node:assert/strict';
import { execFileSync, spawnSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { existsSync, mkdirSync, readFileSync, readdirSync, rmSync, statSync } from 'node:fs';
import { join } from 'node:path';
import { browser, sleep } from './cdp.mjs';
import { openPage } from './web.mjs';

const [url, work, only] = process.argv.slice(2), mv = `${work}/games/Paper Lanterns`, xp = `${work}/games/Lantern Keeper`;
const tree = d => readdirSync(d, { recursive: true }).sort().map(n => join(d, n)).filter(p => statSync(p).isFile())
  .map(p => p + createHash('sha256').update(readFileSync(p)).digest('hex') + statSync(p).mtimeMs).join('\n');
const before = tree(`${work}/games`);
const compare = (a, b) => console.log('   ', execFileSync('python3', [new URL('compare.py', import.meta.url).pathname, a, b], { encoding: 'utf8' }).trim());
// A browser may not write Windows shortcuts, so the page leaves them out.
if (!process.env.FULL_DISK) for (const level of ['lossless', 'balanced', 'small']) for (const d of [`Paper Lanterns-${level}`, `many-${level}/Paper Lanterns 2`]) rmSync(`${work}/pc/${d}/Shop page.url`, { force: true });
let n = 0;
const fresh = () => { const d = `${work}/out${process.pid}-${++n}`; mkdirSync(d); return d; };
const game = async (b, path) => { await b.drop(path); await b.until('!document.getElementById("game").hidden', 60); };
const message = async (b, like) => { await b.until(`${like}.test(document.getElementById('message').innerText)`); return b.text('message'); };
const row = (name, sel = '') => `[...document.querySelectorAll('#list > li')].find(l => l.querySelector('b').innerText === ${JSON.stringify(name)})${sel && `.querySelector('${sel}')`}`;
const state = (b, name) => b.eval(row(name, '.state') + '.innerText');
const is = (b, name, s, seconds = 120) => b.until(`${row(name, '.state')}.innerText === '${s}'`, seconds);
const act = (b, name, what) => b.eval(row(name, `[data-do=${what}]`) + '.click()', true);
const names = b => b.eval(`[...document.querySelectorAll('#list b')].map(x => x.innerText)`);
const title = (b, like, seconds = 300) => b.until(`${like}.test(document.getElementById('queueTitle').innerText)`, seconds);
const working = (b, part = 0.1) => b.until(`(document.querySelector('.s-packing progress')?.value || 0) > ${part}`);
const level = (b, v) => b.eval(`document.querySelector('[name=level][value=${v}]').click()`);
const library = async (b, ...more) => { await b.drop(`${work}/games`, ...more); await b.until('!document.getElementById("found").hidden'); };
const ALL = ['Lantern Keeper', 'Night Ferry', 'Paper Lanterns', 'Paper Lanterns 2', 'Snow Line', 'Tide Clock'];
async function test(name, run) {
  if (only && !new RegExp(only).test(name)) return;
  const open = [];
  try { await run(async (...a) => { const b = await openPage(url, ...a); open.push(b); return b; }); console.log('  ok', name); } finally { for (const b of open) await b.close().catch(() => {}); }
}

for (const [path, name] of [[mv, 'Paper Lanterns'], [xp, 'Lantern Keeper']]) for (const level of ['lossless', 'balanced', 'small'])
  await test(`${name}, ${level}: the same as the PC tool`, async page => {
    const out = fresh(), b = await page(out);
    await game(b, path);
    if (level !== 'balanced') await b.click(`[name=gameLevel][value=${level}]`);   // balanced is the default
    await b.click('#pack');
    await title(b, /^Ready/);
    assert.deepEqual(readdirSync(`${out}/HardRPG packed`), [name]);
    compare(`${work}/pc/${name}-${level}`, `${out}/HardRPG packed/${name}`);
    assert.deepEqual(b.log, []);
    assert.deepEqual(b.requests.filter(u => !u.startsWith(new URL(url).origin) && u !== 'about:blank'), []);
    if (level !== 'lossless') return;
    // Again to the same place, and the packed copy as the game.
    const was = tree(`${out}/HardRPG packed`);
    await b.click('#clear'); await b.drop(path);
    await message(b, /already has a copy/);
    await b.click('#skipAll');
    assert.equal(await state(b, name), 'Skipped');
    assert.equal(tree(`${out}/HardRPG packed`), was);
    await b.drop(`${out}/HardRPG packed/${name}`);
    await message(b, /already packed[\s\S]*Game Packer v\d+\.\d+\.\d+.*Pictures No loss.*Audio No loss/);
  });

await test('eight games: the folder, the list, one after the other', async page => {
  const out = fresh(), b = await page(out);
  await library(b);
  assert.equal(await b.text('foundTitle'), '7 games found');
  const left = await b.eval(`document.getElementById('foundOthers').textContent`);
  for (const t of ['5 folders left out', 'Half Moon: not complete: the data folder is missing', 'Tin Soldier: not complete: RPG_RT.lmt is missing', 'Glass Wing: not possible: its files are inside resources/app.asar', 'Music: no supported RPG game', 'Holiday photos: no supported RPG game']) assert(left.includes(t), t);
  await b.click('#tickNone'); assert.equal(await b.eval(`document.getElementById('addFound').disabled`), true);
  await b.click('#tickAll'); await b.click('#addFound');
  await is(b, 'Broken Compass', 'Failed'); await is(b, 'Paper Lanterns 2', 'Waiting');
  assert.deepEqual(await names(b), ['Lantern Keeper', 'Paper Lanterns', 'Tide Clock', 'Snow Line', 'Night Ferry', 'Broken Compass', 'Paper Lanterns 2']);
  // The same game twice is not taken twice.
  await b.drop(xp, `${work}/games/Library/VX/Snow Line`); await message(b, /Lantern Keeper: already in the list[^]*Snow Line: already in the list/);
  await level(b, 'small');
  await b.eval(`{ const s = ${row('Snow Line', 'select')}; s.value = 'lossless'; s.dispatchEvent(new Event('change')); }`);
  await b.click('#start');
  await title(b, /^Ready/);
  assert.deepEqual(readdirSync(`${out}/HardRPG packed`).sort(), ALL);
  for (const n of ALL) compare(`${work}/pc/many-${n === 'Snow Line' ? 'lossless' : 'small'}/${n}`, `${out}/HardRPG packed/${n}`);
  assert.equal(await state(b, 'Broken Compass'), 'Failed');
  assert.match(await b.text('card'), /6 games packed, 1 failed/);
  assert.deepEqual(b.log, []);
  // Everything again: keep every existing folder, even an unrelated one.
  const { rmSync: rm, writeFileSync } = await import('node:fs');
  rm(`${out}/HardRPG packed/Night Ferry/hardrpg-packed.json`); writeFileSync(`${out}/HardRPG packed/Night Ferry/mine.txt`, 'mine');
  writeFileSync(out + '/HardRPG packed/Tide Clock/Save01.rvdata2', 'save');
  const original = tree(out + '/HardRPG packed');
  await b.click('#clear'); await library(b); await b.click('#addFound');
  await b.until(`document.querySelectorAll('.s-asks').length === 6`);
  await message(b, /copies of 6 of these games/);
  await b.click('#bothAll');
  await title(b, /^Ready/);
  assert.equal(readFileSync(`${out}/HardRPG packed/Night Ferry/mine.txt`, 'utf8'), 'mine');
  const after = new Set(tree(out + '/HardRPG packed').split('\n'));
  for (const line of original.split('\n')) assert(after.has(line), line);
  compare(work + '/pc/many-small/Tide Clock', out + '/HardRPG packed/Tide Clock 2');
  // The finished games are still listed after the page is loaded again.
  await b.eval('location.reload()').catch(() => {}); await sleep(500);
  await b.until(`document.querySelectorAll('.s-done').length === 6`);
});
await test('order, pause, cancel one, add while it works, try again, cancel all', async page => {
  const out = fresh(), b = await page(out);
  await library(b); await b.click('#addFound');
  await is(b, 'Paper Lanterns 2', 'Waiting');
  for (let i = 0; i < 6; ++i) await act(b, 'Paper Lanterns 2', 'up');
  assert.equal((await names(b))[0], 'Paper Lanterns 2');
  await act(b, 'Tide Clock', 'remove'); assert(!(await names(b)).includes('Tide Clock'));
  await b.click('#start');
  await working(b);
  assert.equal(await b.eval("document.querySelectorAll('#overall:not([hidden]) progress, .s-packing progress:not([hidden])').length"), 2);
  await b.click('#pause'); await sleep(1500);
  const held = await b.eval(row('Paper Lanterns 2', 'progress') + '.value');
  assert.equal(await state(b, 'Paper Lanterns 2'), 'Paused'); await sleep(1500);
  assert.equal(await b.eval(row('Paper Lanterns 2', 'progress') + '.value'), held);
  assert(!existsSync(`${out}/HardRPG packed/Paper Lanterns 2/www/hardrpg.pak`));
  await b.drop(`${work}/games/Library/MZ/Tide Clock`); await is(b, 'Tide Clock', 'Waiting');
  assert.equal(await b.eval(`dispatchEvent(new Event('beforeunload', { cancelable: true }))`), false);
  await act(b, 'Paper Lanterns 2', 'cancel'); assert.match(await b.eval(row('Paper Lanterns 2', '[data-do=cancel]') + '.innerText'), /Really/);
  await act(b, 'Paper Lanterns 2', 'cancel');
  await is(b, 'Paper Lanterns 2', 'Skipped'); assert(!existsSync(`${out}/HardRPG packed/Paper Lanterns 2`));
  await b.click('#pause');
  await is(b, 'Tide Clock', 'Done');
  await title(b, /^Ready/);
  await act(b, 'Paper Lanterns 2', 'retry'); await working(b, 0.05);
  await b.click('#cancelAll'); await b.click('#cancelAll');
  await is(b, 'Paper Lanterns 2', 'Skipped');
  assert.deepEqual(readdirSync(`${out}/HardRPG packed`).sort(), ['Lantern Keeper', 'Night Ferry', 'Paper Lanterns', 'Snow Line', 'Tide Clock']);
  assert.deepEqual(b.log, []);
});
await test('by keyboard, in a small window', async page => {
  const out = fresh(), b = await page(out, { width: 360, height: 640 });
  await library(b);
  const press = async (sel, key = 'Enter', most = 60) => {
    for (let i = 0; i < most; ++i) { if (await b.eval(`document.activeElement.matches(${JSON.stringify(sel)})`)) return b.key(key, key === ' ' ? 'Space' : key, key === ' ' ? ' ' : '\r'); await b.key('Tab'); }
    throw new Error('not reached by Tab: ' + sel);
  };
  assert.equal(await b.eval('document.documentElement.scrollWidth <= innerWidth'), true);
  await press('#foundList input', ' ');                // without Lantern Keeper
  await press('#addFound'); await is(b, 'Paper Lanterns 2', 'Waiting').catch(() => is(b, 'Paper Lanterns', 'Waiting'));
  await b.until(`!document.querySelector('.s-reading')`);
  assert(!(await names(b)).includes('Lantern Keeper'));
  const [one, two] = await names(b);
  await press('[data-do=down]');
  assert.deepEqual((await names(b)).slice(0, 2), [two, one]);
  assert.equal(await b.eval(`document.activeElement.getAttribute('aria-label')`), `Move down: ${one}`);
  const n = (await names(b)).length;
  await press('[data-do=remove]'); assert.equal((await names(b)).length, n - 1);
  assert.equal(await b.eval(`document.activeElement.dataset.do`), 'remove');
  assert.equal(await b.eval('document.documentElement.scrollWidth <= innerWidth'), true);
  await b.eval(`document.getElementById('queueTitle').focus()`);
  await press('#start');
  await title(b, /^Ready/);
  assert.equal(await b.eval('document.documentElement.scrollWidth <= innerWidth'), true);
});
// ---- ZIPs and phones ----
const PHONES = { android: 'Mozilla/5.0 (Linux; Android 15; Pixel 8) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/140.0.0.0 Mobile Safari/537.36',
  iphone: 'Mozilla/5.0 (iPhone; CPU iPhone OS 18_5 like Mac OS X) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/18.5 Mobile/15E148 Safari/604.1' };
const zips = `${work}/zips`;
if (!existsSync(zips)) execFileSync('python3', [new URL('zips.py', import.meta.url).pathname, zips, mv, xp]);
const save = async (b, name, to) => {   // press Save, then unpack the ZIP with Python, which checks it as well
  await b.downloads(to); await act(b, name, 'zip');
  for (let i = 0; !existsSync(`${to}/${name}.zip`); ++i) { assert(i < 200, 'not saved'); await sleep(100); }
  execFileSync('python3', ['-c', 'import sys, zipfile\nz = zipfile.ZipFile(sys.argv[1]); assert z.testzip() is None; z.extractall(sys.argv[2])', `${to}/${name}.zip`, to]);
};
await test('a ZIP on a computer: a folder comes out', async page => {
  const out = fresh(), b = await page(out);
  await game(b, `${zips}/Paper Lanterns.zip`); await b.click('#pack');
  await title(b, /^Ready/);
  compare(`${work}/pc/Paper Lanterns-balanced`, `${out}/HardRPG packed/Paper Lanterns`);
  assert.deepEqual(b.log, []);
});
for (const [name, ua] of Object.entries(PHONES)) await test(`${name}: ZIP in, ZIP out`, async page => {
  const out = fresh(), b = await page(out, { width: 390, height: 844, scale: 2, phone: ua });
  await b.until(`document.getElementById('support').innerText`);
  assert.match(await b.text('thenCopy'), /VitaShell/);
  assert.equal(await b.eval('document.documentElement.scrollWidth <= innerWidth'), true);
  await b.choose('#zips', `${zips}/Paper Lanterns.zip`, `${zips}/Lantern Keeper.zip`);
  await is(b, 'Paper Lanterns', 'Waiting'); await is(b, 'Lantern Keeper', 'Waiting');
  assert.equal(await b.text('start'), 'Pack into ZIPs');
  await b.click('#start');
  await title(b, /^Ready/);
  assert.match(await b.text('steps'), /VitaShell/);
  assert.equal(await b.eval('document.documentElement.scrollWidth <= innerWidth'), true);
  for (const n of ['Paper Lanterns', 'Lantern Keeper']) { await save(b, n, out); compare(`${work}/pc/${n}-balanced`, `${out}/${n}`); }
  // Remove gives the room back.
  const stored = `(async () => { let n = 0; const d = await (await navigator.storage.getDirectory()).getDirectoryHandle('packing'); for await (const x of d.values()) for await (const f of x.values()) ++n; return n; })()`;
  assert(await b.eval(stored) > 5);
  await b.click('#clear');
  assert.equal(await b.eval("document.querySelectorAll('[data-do=zip]').length"), 2);
  for (const n of ['Paper Lanterns', 'Lantern Keeper']) { await act(b, n, 'remove'); await act(b, n, 'remove'); }
  await b.until(`${stored}.then(n => n === 0)`);
  assert.deepEqual(b.log, []);
});
await test('without room on the disk: in memory, with the limit said', async page => {
  const out = fresh(), b = await page(out, { phone: PHONES.android, before: 'navigator.storage.getDirectory = async () => { throw new Error("private"); }' });
  await b.until(`/up to 300 MB/.test(document.getElementById('support').innerText)`);
  await b.choose('#zips', `${zips}/Lantern Keeper.zip`); await b.until('!document.getElementById("game").hidden');
  await b.click('#pack'); await title(b, /^Ready/);
  await save(b, 'Lantern Keeper', out); compare(`${work}/pc/Lantern Keeper-balanced`, `${out}/Lantern Keeper`);
});
await test('ZIPs of every kind, and those that cannot be read', async page => {
  const b = await page(fresh(), { phone: PHONES.android });
  for (const [file, why] of [['password', /password/], ['short', /damaged or was not downloaded/], ['rar', /not a ZIP/], ['outside', /cannot be used/], ['bzip2', /packed in a way/], ['empty', /empty/], ['nogame', /no supported RPG game/]]) {
    await b.choose('#zips', `${zips}/${file}.zip`); await message(b, why); await b.eval(`document.querySelector('#message button')?.click()`);
  }
  await b.choose('#zips', `${zips}/zip64.zip`, `${zips}/japanese.zip`, `${zips}/broken.zip`);
  await is(b, 'game', 'Waiting'); await b.until(`!document.querySelector('.s-reading')`);
  await b.click('#start');
  await title(b, /^Ready/);
  assert.equal(await state(b, 'broken'), 'Failed');
  assert.match(await b.eval(row('broken') + '.innerText'), /damaged/);
  assert.equal(await state(b, 'game'), 'Done'); assert.equal(await state(b, 'japanese'), 'Done');
});
await test('reading a big ZIP needs few reads and shows a count', async page => {
  const b = await page(fresh(), { phone: PHONES.android });
  // Every read is slow on a phone. Counted here: the reads of the ZIP itself.
  await b.eval(`(() => { window.reads = 0; window.counts = new Set(); const s = File.prototype.slice, own = Blob.prototype.slice;
    Blob.prototype.slice = function (...a) { if (this instanceof File) ++reads; return own.apply(this, a); };
    new MutationObserver(() => counts.add(document.getElementById('readCount').textContent)).observe(document.getElementById('readCount'), { childList: true }); })()`);
  await b.choose('#zips', `${zips}/many.zip`); await b.until('!document.getElementById("game").hidden');
  assert.ok(await b.eval('reads') < 60, 'reads: ' + await b.eval('reads'));
  assert.ok((await b.eval('[...counts].join("|")')).includes('of 1,2'), await b.eval('[...counts].join("|")'));
});
await test('Cancel leaves nothing behind', async page => {
  const out = fresh(), b = await page(out);
  await game(b, mv); await b.click('[name=gameLevel][value=small]'); await b.click('#pack');
  await working(b);
  assert.equal(await b.eval("document.getElementById('overall').hidden"), false);
  assert.equal(await b.eval("document.querySelector('.s-packing progress').hidden"), true);
  assert.doesNotMatch(await b.eval("document.querySelector('.s-packing').innerText"), /%|minutes? left/);
  await act(b, 'Paper Lanterns', 'cancel'); await act(b, 'Paper Lanterns', 'cancel');
  await is(b, 'Paper Lanterns', 'Skipped');
  assert.match(await b.eval(row('Paper Lanterns') + '.innerText'), /Cancelled\. The unfinished copy was deleted/);
  assert.deepEqual(readdirSync(out), []);
  await act(b, 'Paper Lanterns', 'retry');
  await title(b, /^Ready/);
});
await test('a copy interrupted by closing the browser is preserved', async page => {
  const out = fresh();
  let b = await page(out);
  await game(b, mv); await b.click('[name=gameLevel][value=small]'); await b.click('#pack');
  await working(b);
  await b.close();
  assert(existsSync(`${out}/HardRPG packed/Paper Lanterns/NOT FINISHED.txt`));
  assert(!existsSync(`${out}/HardRPG packed/Paper Lanterns/www/hardrpg.pak`));
  b = await page(out);
  await game(b, mv); await b.click('#pack');
  await message(b, /already has a copy/);
  assert.match(await b.eval(row('Paper Lanterns') + '.innerText'), /unfinished copy/);
  await b.click('#bothAll');
  await title(b, /^Ready/);
  assert(existsSync(out + '/HardRPG packed/Paper Lanterns/NOT FINISHED.txt'));
  assert(existsSync(out + '/HardRPG packed/Paper Lanterns 2/www/hardrpg.pak'));
});
await test('no permission to write', async page => {
  const out = fresh(), b = await page(out, { writable: '' });
  await game(b, mv); await b.click('#pack');
  await message(b, /not allowed to use that folder/);
  assert.deepEqual(readdirSync(out), []);
  assert.match(await b.text('message'), /Try again|choose/);
});
await test('not a game, a file, the game as the place to save', async page => {
  const b = await page(fresh());
  await b.drop(`${work}/games/Holiday photos`);
  await message(b, /no supported RPG game/);
  await b.drop(`${mv}/Game.exe`);
  await message(b, /That is a file/);
  await game(b, mv);
  await b.eval('window.takeOut = true'); await b.drop(mv); await b.until('window.out.name === "Paper Lanterns"');
  await b.click('#pack');
  await message(b, /That is the game itself/);
});
await test('full disk', async () => {
  // A small disk of its own, with room for the first two games only; the browser cannot use its sandbox inside this one.
  const r = spawnSync('bwrap', ['--dev-bind', '/', '/', '--size', String(5 << 20), '--tmpfs', `${work}/pc`, process.execPath, import.meta.filename, url, work, 'inside: full'],
    { encoding: 'utf8', env: { ...process.env, CHROMIUM_FLAGS: '--no-sandbox', FULL_DISK: '1' } });
  assert.equal(r.status, 0, r.stdout + r.stderr);
});
if (process.env.FULL_DISK) await test('inside: full', async page => {
  const out = `${work}/pc`, b = await page(out);
  await library(b); await b.click('#addFound'); await is(b, 'Paper Lanterns 2', 'Waiting'); await level(b, 'lossless');
  await b.click('#start');
  await message(b, /[Tt]he disk is full.*The unfinished copy was deleted/);
  assert.equal(await b.text('queueTitle'), 'Paused');
  const have = readdirSync(`${out}/HardRPG packed`);
  assert(have.length && have.length < 6, have);
  assert.equal(await b.eval(`document.querySelectorAll('.s-done').length`), have.length);
  // Room again: it goes on where it stopped.
  for (const n of have) rmSync(`${out}/HardRPG packed/${n}`, { recursive: true });
  await b.click('#pause');
  await b.until(`document.querySelectorAll('.s-done').length > ${have.length}`);
});
await test('a browser without folder access makes a ZIP', async () => {
  const out = fresh(), b = await browser();
  b.click = q => b.eval(`document.querySelector(${JSON.stringify(q)}).click()`, true);
  try {
    await b.send('Page.addScriptToEvaluateOnNewDocument', { source: 'delete window.showDirectoryPicker' });
    await b.open(url);
    await b.raw('Browser.setDownloadBehavior', { behavior: 'allow', downloadPath: out });
    const { root } = await b.send('DOM.getDocument'), { nodeId } = await b.send('DOM.querySelector', { nodeId: root.nodeId, selector: '#files' });
    await b.send('DOM.setFileInputFiles', { nodeId, files: [mv] });
    await b.until('!document.getElementById("game").hidden');
    await b.click('#pack');
    await title(b, /^Ready/);
    await act(b, 'Paper Lanterns', 'zip');
    for (let i = 0; !existsSync(`${out}/Paper Lanterns.zip`) && i < 100; ++i) await sleep(100);
    await sleep(500);
    execFileSync('python3', ['-c', 'import sys,zipfile; z=zipfile.ZipFile(sys.argv[1]); assert z.testzip() is None; z.extractall(sys.argv[2])', `${out}/Paper Lanterns.zip`, `${out}/unzipped`]);
    compare(`${work}/pc/Paper Lanterns-balanced`, `${out}/unzipped/Paper Lanterns`);
  } finally { await b.close(); }
});
await test('Windows gets a ZIP: its browsers refuse to write Game.ini', async () => {
  const out = fresh(), b = await browser();
  b.click = q => b.eval(`document.querySelector(${JSON.stringify(q)}).click()`, true);
  try {
    await b.send('Emulation.setUserAgentOverride', { userAgent: 'Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/140.0.0.0 Safari/537.36' });
    await b.open(url);
    await b.raw('Browser.setDownloadBehavior', { behavior: 'allow', downloadPath: out });
    await game(b, xp);
    await b.click('#pack');
    await title(b, /^Ready/);
    await act(b, 'Lantern Keeper', 'zip');
    for (let i = 0; !existsSync(`${out}/Lantern Keeper.zip`) && i < 100; ++i) await sleep(100);
    await sleep(500);
    execFileSync('python3', ['-c', 'import sys,zipfile; z=zipfile.ZipFile(sys.argv[1]); assert z.testzip() is None; z.extractall(sys.argv[2])', `${out}/Lantern Keeper.zip`, `${out}/unzipped`]);
    compare(`${work}/pc/Lantern Keeper-balanced`, `${out}/unzipped/Lantern Keeper`);
  } finally { await b.close(); }
});
await test('a small window', async page => {
  const b = await page(fresh(), { width: 360, height: 640 });
  await game(b, mv); await b.click('[name=gameLevel][value=small]'); await b.until('document.getElementById("which").innerText', 120);
  assert.equal(await b.eval('document.documentElement.scrollWidth <= innerWidth'), true);
});
if (!process.env.FULL_DISK) { assert.equal(tree(`${work}/games`), before, 'an original changed'); console.log('packer page: all checks passed'); }
