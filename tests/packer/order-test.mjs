// Two equal files whose checksums come back in the wrong order: the first one must still be written with its content.
import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import { pack } from '../../tools/packer/web/pack.js';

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
const r = await pack(game, pool, sink, false);
assert.equal(new Blob(disk.get('hardrpg.p00')).size, files[0].size + 16 + 4 * 3);   // written once, then the three sizes
assert.equal(r.files_before, 3);
console.log('equal files: ok');
