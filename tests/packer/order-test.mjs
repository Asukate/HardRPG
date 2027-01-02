// Two equal files whose checksums come back in the wrong order: the first one must still be written with its content.
import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import { execFileSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';
import { identify } from '../../tools/packer/web/find.js';
import { pack, PACKER_VERSION } from '../../tools/packer/web/pack.js';

import { kindOf } from '../../tools/packer/web/rules.js';
for (const ext of ['AVI', 'wmv', 'mpg', 'mpeg', 'mov', 'm4v', 'mp4', 'webm', 'mkv', 'ogv'])
  assert.equal(kindOf('Graphics/Movies/intro.' + ext), 'video');

const files = ['a', 'b', 'c'].map(n => { const blob = new Blob(['the same picture']); return { path: `img/${n}.png`, size: blob.size, file: async () => blob }; });
const game = { name: 'x', engine: 'MV', isWeb: true, prefix: '', shown: 1, screen: [1, 1], zoomed: new Set(), files, items: files, inside: files, loose: [], archives: [], drop: [],
  task: () => ({ type: 'convert', kind: 'picture', picture: true, music: false, small: false, mode: 0, plain: false, shrink: null, crypt: null }) };
const sha = d => createHash('sha256').update(d).digest('hex'), wait = ms => new Promise(r => setTimeout(r, ms));
let slow = 90;
const pool = { count: 3, now: () => performance.now(), async run(job) {
  const d = new Uint8Array(await job.file.arrayBuffer());
  if (job.type === 'hash') await wait(slow -= 30);     // the later, the faster
  return job.type === 'convert' ? { kind: 'picture', how: 'original', same: true, sha: sha(d), size: d.length, data: d } : sha(d);
} };
const disk = new Map();
const sink = { get: async p => new Blob(disk.get(p)), finish() {}, create: async p => { const parts = []; disk.set(p, parts); return { write: async d => { parts.push(d.slice()); }, close: async () => {} }; } };
const r = await pack(game, pool, sink, 'balanced');
assert.equal(new Blob(disk.get('hardrpg.p00')).size, files[0].size + 16 + 4 * 3);   // written once, then the three sizes
assert.equal(r.files_before, 3);
const cli = fileURLToPath(new URL('../../tools/packer/hrpack.py', import.meta.url));
assert.equal(execFileSync('python3', [cli, '--version'], { encoding: 'utf8' }).trim(), 'HardRPG Game Packer v' + PACKER_VERSION);
const report = JSON.parse(await (await sink.get('hardrpg-packed.json')).text());
assert.equal(report.packer_version, PACKER_VERSION);
assert.equal(report.settings.version, 1);
assert.equal(report.settings.preset, 'balanced');
assert.equal(report.settings.pack_speed, 'standard');
assert.equal(report.settings.manual_key_used, false);
const rFast = await pack(game, pool, sink, 'balanced', () => {}, undefined, 'fast');
assert.equal(rFast.settings.pack_speed, 'fast');
game.custom = { pictures: 'balanced', sound: 'balanced' };
slow = 90;
const custom = await pack(game, pool, sink, 'custom');
assert.equal(custom.settings.preset, 'custom');
assert.equal(custom.settings.pictures, report.settings.pictures);
assert.equal(custom.settings.sound, report.settings.sound);
const packedTree = entry => ({ dirs: new Map(), files: new Map([['hardrpg-packed.json', entry]]) });
const fromReport = text => packedTree({ file: async () => new Blob([text]) });
const old = fromReport(JSON.stringify({ packer_version: '2.3.4', settings: { pictures: 'balanced', sound: 'keep' } }));
assert.equal(await identify({ files: new Map(), dirs: new Map([['www', { open: async () => old }]]) }),
  'already packed for HardRPG · Game Packer v2.3.4 · Pictures Balanced · Audio No loss');
for (const text of ['{}', '{', 'null', '{"settings":{"version":1}}', '{"packer_version":"bad"}'])
  assert.match(await identify(fromReport(text)), /already packed.*version unknown/);
let read = false;
assert.match(await identify(packedTree({ size: 9 << 20, file: () => { read = true; } })), /version unknown/);
assert.equal(read, false);
console.log('equal files: ok');

// WOLF archives also receive duplicates without a second copy of the body.
import { DxaWriter, containerOrder, dxaMembers, minifyJson, optimizeFont } from '../../tools/packer/web/formats.js';
import { estimate, mixEstimate } from '../../tools/packer/web/pack.js';
const bytes = s => new TextEncoder().encode(s);
const parts = [];
const writer = new DxaWriter({
  async write(data) { parts.push(data.slice()); },
  async writeAt(at, data) { parts[0].set(data, at); },
}, ['face/a.png', 'face/b.png', 'other/c.png'].map(name => ({ raw: bytes(name) })));
await writer.start();
const first = bytes('shared body');
await writer.add(first, sha(first));
await writer.add(bytes('another'), sha(bytes('another')));
await writer.add(new Uint8Array(), sha(first));
await writer.finish();
const archive = new Blob(parts);
const { members } = await dxaMembers(archive);
assert.equal(members.length, 3);
for (const entry of members) {
  const expected = entry.name === 'face/b.png' ? 'another' : 'shared body';
  assert.equal(entry.size, expected.length);
  assert.equal(await archive.slice(entry.offset, entry.offset + entry.storedSize).text(), expected);
}
console.log('WOLF duplicate lengths: ok');

// Phase 1: container locality ordering, lexical JSON minification, TrueType optimization, and 64 KiB card estimates.
const samplePaths = ['audio/bgm/Field.ogg', 'img/pictures/cg1.png', 'data/Map010.json', 'data/Map002.json',
  'img/system/Window.png', 'data/Actors.json', 'js/plugins/Foo.js', 'audio/se/Cursor.ogg'];
assert.deepEqual([...samplePaths].sort(containerOrder), [
  'js/plugins/Foo.js', 'data/Actors.json', 'img/system/Window.png', 'audio/se/Cursor.ogg',
  'data/Map002.json', 'data/Map010.json', 'img/pictures/cg1.png', 'audio/bgm/Field.ogg',
]);
const rawJson = new Uint8Array([0xef, 0xbb, 0xbf, ...bytes('{\n  "neg": -0,\n  "dec": 1.00,\n  "text": "keep  spaces\\n\\t\\"quoted\\" \\u3042"\n}\n')]);
const minJson = minifyJson(rawJson);
assert.deepEqual(minJson, new Uint8Array([0xef, 0xbb, 0xbf, ...bytes('{"neg":-0,"dec":1.00,"text":"keep  spaces\\n\\t\\"quoted\\" \\u3042"}')]));
assert.equal(minifyJson(minJson), null);
assert.equal(minifyJson(bytes('{ /* comment */ "a": 1 }')), null);
assert.equal(optimizeFont(bytes('not a font'), true), null);

// Estimate reports 64 KiB cardBefore and cardAfter cleanly for both presets and Custom.
const estFiles = Array.from({ length: 10 }, (_, i) => {
  const b = new Blob([new Uint8Array(1024)]);
  return { path: `img/p${i}.png`, size: b.size, file: async () => b };
});
const estGame = { name: 'est', engine: 'MV', isWeb: true, prefix: '', shown: 1, screen: [816, 624], zoomed: new Set(),
  files: estFiles, items: estFiles, inside: estFiles, loose: [], archives: [], drop: [],
  custom: { pictures: 'balanced', sound: 'lossless' },
  task: () => ({ type: 'convert', kind: 'picture', picture: true, music: false, small: false, mode: 0, plain: false, shrink: null, crypt: null }) };
const estPool = { count: 1, ahead: 1 << 20, now: () => performance.now(), async run(job) {
  return { kind: 'picture', how: 'original', same: true, size: job.file.size, data: new Uint8Array(await job.file.arrayBuffer()), ms: 1 };
} };
const estBal = await estimate(estGame, estPool, 'balanced', 4, false);
const estLoss = await estimate(estGame, estPool, 'lossless', 4, false);
assert.equal(estBal.cardBefore, 10 * 65536);
assert.ok(estBal.cardAfter < estBal.cardBefore);
const estCustom = mixEstimate(estGame, { lossless: estLoss, balanced: estBal, small: estBal }, estGame.custom);
assert.equal(estCustom.cardBefore, estBal.cardBefore);
assert.ok(estCustom.cardAfter > 0 && estCustom.cardAfter < estCustom.cardBefore);
console.log('Phase 1 unit checks: ok');

// Phase 4: MV manifest builder & BFS co-access ranking.
import { bfsOrderRanks, buildMvManifest } from '../../tools/packer/web/manifest.js';
const mfFiles = [
  ['data/System.json', JSON.stringify({ startMapId: 1 })],
  ['data/Tilesets.json', JSON.stringify([null, { id: 1, tilesetNames: ['Town_A1'] }])],
  ['data/Map001.json', JSON.stringify({ tilesetId: 1, events: [null, { pages: [{ image: { characterName: 'Hero' },
    list: [{ code: 201, parameters: [0, 2, 0, 0, 0, 0] }] }] }] })],
  ['data/Map002.json', JSON.stringify({ tilesetId: 1, events: [null, { pages: [{ image: { characterName: 'Boss' }, list: [] }] }] })],
  ['img/tilesets/Town_A1.png', 'p'],
  ['img/characters/Hero.png', 'p'],
  ['img/characters/Boss.png', 'p'],
].map(([path, text]) => { const b = new Blob([text]); return { path, size: b.size, file: async () => b }; });
const mfByRel = new Map(mfFiles.map(f => [f.path, f]));
const mf = await buildMvManifest({ isWeb: true, engine: 'MV/MZ', prefix: '', items: mfFiles },
  async rel => new Uint8Array(await (await mfByRel.get(rel).file()).arrayBuffer()));
assert.ok(mf && mf.maps['1'] && mf.maps['2']);
assert.ok(mf.maps['1'].img.includes('img/characters/Hero.png'));
assert.deepEqual(mf.maps['1'].next, [2]);
const ranks = bfsOrderRanks(mf);
const rHero = ranks.get('img/characters/hero.png'), rBoss = ranks.get('img/characters/boss.png');
assert.ok(rHero && rBoss && rHero[1] < rBoss[1]);
console.log('Phase 4 manifest checks: ok');
