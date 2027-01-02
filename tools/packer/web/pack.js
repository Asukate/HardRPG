// Runs the workers: estimate, pack, and the check of the finished copy.
// Copyright (C) 2026 Asukate - GNU General Public License v3.
import { wasmUrl } from './codec.js';
import { VOLUME, ContainerWriter, DxaWriter, dxaMembers, RgssWriter, byName, bytesOf, containerIndex, containerOrder, fnv, rgssMembers, sha } from './formats.js';
import { bfsOrderRanks, buildMvManifest } from './manifest.js';
import { BIG, suffix } from './rules.js';

export const SPEEDS = { standard: { code: 0, zstd: 11 }, fast: { code: 1, zstd: 5 }, max: { code: 2, zstd: 19 } };
export const PACKER_VERSION = '1.1.0';

export class Pool {
  // ahead: bytes that may be worked on at the same time
  static async start(count, ahead = 192 << 20) {
    const p = new Pool();
    let module;
    try {
      const response = await fetch(wasmUrl());
      if (!response.ok) throw new Error(response.status);
      module = await WebAssembly.compile(await response.arrayBuffer());
    } catch (e) { throw new Error(`Could not load the packer codec (${e?.message || 'unknown'}). Check the connection and WebAssembly support, then reload.`); }
    Object.assign(p, { ahead, held: 0, rested: 0, idle: [], queue: [], waiting: new Map(), id: 0, count, workers: [] });
    try {
      await Promise.all(Array.from({ length: count }, () => new Promise((ok, bad) => {
        const w = new Worker(new URL('worker.js', import.meta.url), { type: 'module' });
        p.workers.push(w);
        w.onerror = w.onmessageerror = e => { bad(new Error(e.message || 'a worker did not start')); p.stop(new Error(e.message || 'a worker stopped')); };
        w.onmessage = ({ data }) => {
          if (data.id === 0) { w.onmessage = m => p.answer(w, m.data); p.idle.push(w); return data.error ? bad(new Error(data.error.message)) : ok(); }
        };
        w.postMessage({ id: 0, type: 'start', module, most: ahead * 8 / 3 });
      })));
    } catch (e) {
      p.stop(e);
      if (count > 1) return Pool.start(1, ahead);
      throw new Error('Could not start a packing worker. Allow workers or try another browser. ' + e.message);
    }
    return p;
  }
  run(job) {
    return new Promise((ok, bad) => {
      if (this.stopped) return bad(this.stopped);
      this.queue.push({ job, ok, bad });
      this.next();
    });
  }
  // Pause: what is being converted is finished, nothing new begins, and the clock stands still.
  pause() {
    if (this.held) return;
    this.held = performance.now();
    this.paused = new Promise(resolve => { this.unblock = resolve; });
  }
  async checkpoint() {
    if (this.held) await this.paused;
    if (this.stopped) throw this.stopped;
  }
  resume() { if (this.held) this.rested += performance.now() - this.held; this.held = 0; this.unblock?.(); this.next(); }
  now() { return (this.held || performance.now()) - this.rested; }
  next() {
    while (!this.held && this.idle.length && this.queue.length) {
      const { job, ok, bad } = this.queue.shift(), id = ++this.id;
      this.waiting.set(id, { ok, bad });
      try { this.idle.pop().postMessage({ ...job, id }); } catch (e) { this.stop(e); }
    }
  }
  answer(w, { id, result, error }) {
    const { ok, bad } = this.waiting.get(id);
    this.waiting.delete(id);
    this.idle.push(w);
    this.next();
    error ? bad(Object.assign(new Error(error.message), { name: error.name })) : ok(result);
  }
  stop(why) {
    this.stopped ||= why;
    this.unblock?.();
    this.workers.forEach(w => w.terminate());
    for (const x of [...this.queue, ...this.waiting.values()]) x.bad(this.stopped);
    this.queue = []; this.waiting.clear();
  }
}

// Runs ahead on several items but hands the results over in order.
async function ordered(items, { count, ahead }, run, use) {
  const q = [];
  let i = 0, bytes = 0;
  while (i < items.length || q.length) {
    while (i < items.length && q.length < count * 4 && (!q.length || bytes + items[i].size < ahead)) {
      const p = run(items[i]);
      p.catch(() => {});
      q.push([items[i], p]);
      bytes += items[i++].size;
    }
    const [f, p] = q.shift();
    await use(f, await p);
    bytes -= f.size;
  }
}
// Keep the bytes in flight bounded. On failure wait for writers to settle
// before the queue tries to remove a partial copy.
async function parallel(items, count, run, budget = Infinity, weight = () => 0) {
  let batch = [], bytes = 0;
  const flush = async () => {
    const results = await Promise.allSettled(batch.map(run));
    const failed = results.find(r => r.status === 'rejected');
    if (failed) throw failed.reason;
    batch = []; bytes = 0;
  };
  for (const item of items) {
    const n = weight(item);
    if (batch.length && (batch.length >= count || bytes + n > budget)) await flush();
    batch.push(item); bytes += n;
  }
  if (batch.length) await flush();
}

async function findZoomed(game, pool) {
  if (game.zoomed || !game.isWeb) return;
  const zoomed = new Set();
  if (game.shown < 0.96) await parallel(game.events, pool.count, async f => {
    const names = await pool.run({ type: 'zoom', files: [await f.file()] });
    for (const name of names) zoomed.add(name);
  }, pool.ahead, f => f.size);
  game.zoomed = zoomed;
}

// Large unchanged files are copied in chunks. Retain only each chunk's digest
// and length so the readback checks content even for a streaming ZIP member.
export async function copyLarge(f, out, signal, pool) {
  const chunks = [];
  async function* pieces() {
    if (f.stream) {
      // DecompressionStream may produce many tiny buffers. Group them before
      // hashing and crossing the storage worker boundary.
      let parts = [], bytes = 0;
      for await (const part of f.stream()) {
        signal?.throwIfAborted();
        parts.push(part); bytes += part.length;
        if (bytes >= 4 << 20) {
          yield new Uint8Array(await new Blob(parts).arrayBuffer());
          parts = []; bytes = 0;
        }
      }
      if (bytes) yield new Uint8Array(await new Blob(parts).arrayBuffer());
      return;
    }
    const file = await f.file();
    for (let i = 0; i < file.size; i += 4 << 20)
      yield new Uint8Array(await file.slice(i, i + (4 << 20)).arrayBuffer());
  }
  let size = 0;
  for await (const part of pieces()) {
    signal?.throwIfAborted();
    await pool?.checkpoint?.();
    chunks.push([part.length, await sha(part)]);
    size += part.length;
    await out.write(part);
  }
  if (size !== f.size) throw new Error(f.path + ' changed while packing.');
  return chunks;
}
export async function verifyLarge(file, chunks, signal) {
  let at = 0;
  for (const [size, digest] of chunks) {
    signal?.throwIfAborted();
    if (await sha(await file.slice(at, at + size).arrayBuffer()) !== digest) return false;
    at += size;
  }
  return at === file.size;
}

const cardRound = n => Math.ceil(n / 65536) * 65536;
const groupOf = (f, t, inside) => f.size > BIG ? 'rest' : t.picture ? 'picture' : t.music ? 'music' :
  t.optimizeFont ? 'fonts' : (t.minifyJson || (inside.has(f) && !t.raw)) ? 'data' : 'rest';

function estimateCardAfter(game, level, ratios, volumeBytes) {
  const inside = new Set(game.inside || []);
  let bytes = 65536; // hardrpg-packed.json
  for (const f of game.loose || []) {
    const t = game.task(f, level), r = ratios[groupOf(f, t, inside)] ?? 1;
    bytes += cardRound(Math.round(f.size * r));
  }
  for (const a of game.archives || []) {
    let est = 0;
    for (const f of a.items || []) {
      const t = game.task(f, level), r = ratios[groupOf(f, t, inside)] ?? 1;
      est += f.size * r;
    }
    bytes += cardRound(Math.max(1, Math.round(est)));
  }
  if (inside.size) {
    bytes += cardRound(24 + 20 * inside.size + 4096); // hardrpg.pak
    const totalVol = Math.max(1, Math.round(volumeBytes + 16 + 4 * inside.size));
    const full = Math.floor(totalVol / VOLUME), rem = totalVol % VOLUME;
    bytes += full * VOLUME + (rem ? cardRound(rem) : 0);
  }
  return bytes;
}

// Converts a random sample, larger files more often, so that the mean saving is right on average.
export async function estimate(game, pool, level, count = 24, previews = true, packSpeed = 'standard') {
  const sp = SPEEDS[packSpeed] || SPEEDS.standard;
  if (level !== 'lossless') await findZoomed(game, pool);
  let seed = 1;
  const random = () => { seed = (seed + 0x6D2B79F5) | 0; let t = Math.imul(seed ^ (seed >>> 15), 1 | seed); t = (t + Math.imul(t ^ (t >>> 7), 61 | t)) ^ t; return ((t ^ (t >>> 14)) >>> 0) / 2 ** 32; };
  const inside = new Set(game.inside), groups = { picture: [], music: [], data: [], fonts: [], rest: [] };
  for (const f of game.items) groups[groupOf(f, game.task(f, level), inside)].push(f);
  let after = 0, ms = 0, volumeBytes = 0;
  const samples = [], ratios = { picture: 1, music: 1, data: 1, fonts: 1, rest: 1 };
  let audio = { bytes: 0, contained: 0, seconds: 0 };
  let lockedPictures = false;
  for (const [name, g] of Object.entries(groups)) {
    const total = g.reduce((n, f) => n + f.size, 0);
    const contained = g.reduce((n, f) => inside.has(f) ? n + f.size : n, 0);
    if (name === 'music' && level === 'lossless') {
      audio = { bytes: total, contained, seconds: 0 };
      after += total;
      volumeBytes += contained;
      continue;
    }
    if (name === 'rest' || !total) { after += total; volumeBytes += contained; continue; }
    const pick = new Map();
    for (let i = Math.min(name === 'picture' ? count : count / 3, g.length * 4); i > 0; --i) {
      let at = random() * total, j = 0;
      while (j < g.length - 1 && (at -= g[j].size) >= 0) ++j;
      pick.set(g[j], (pick.get(g[j]) || 0) + 1);
    }
    let n = 0, ratio = 0, cost = 0;
    await parallel([...pick], pool.count, async ([f, times]) => {
      const r = await pool.run({ ...game.task(f, level), file: await f.file(), container: inside.has(f), speed: sp.code, zstdLevel: sp.zstd });
      if (r.lockedPicture) lockedPictures = true;
      n += times;
      ratio += times * (r.data ? r.data.length : r.size) / Math.max(1, f.size);
      cost += times * r.ms / Math.max(1, f.size);
      if (previews && name === 'picture' && level !== 'lossless' && !r.same && r.data && r.data.length <= (pool.ahead >> 4) && samples.length < 6)
        samples.push({ f, how: r.how, kind: name, data: r.data });
    }, pool.ahead, ([f]) => f.size);
    const meanRatio = ratio / n;
    ratios[name] = meanRatio;
    if (name === 'music') audio = { bytes: total * meanRatio, contained: contained * meanRatio, seconds: total * cost / n / 1000 / pool.count };
    after += total * meanRatio;
    volumeBytes += contained * meanRatio;
    ms += total * cost / n;
  }
  const seconds = ms / 1000 / pool.count;
  const cardBefore = (game.files || game.items).reduce((n, f) => n + cardRound(f.size), 0);
  const cardAfter = estimateCardAfter(game, level, ratios, volumeBytes);
  return { after, seconds, audio, volumeBytes, ratios, cardBefore, cardAfter, samples, lockedPictures, filesAfter: outputCount(game, volumeBytes) };
}

// Reuse the measured parts of each preset. Changing a checkbox never reads
// the game again or starts another encoder.
export function mixEstimate(game, estimates, custom) {
  const base = estimates[custom.pictures], sound = estimates[custom.sound].audio;
  const bytes = base.volumeBytes - base.audio.contained + sound.contained;
  const ratios = { ...base.ratios, music: estimates[custom.sound].ratios.music };
  return { after: base.after - base.audio.bytes + sound.bytes, filesAfter: outputCount(game, bytes),
    cardBefore: base.cardBefore, cardAfter: estimateCardAfter(game, 'custom', ratios, bytes),
    seconds: base.seconds - base.audio.seconds + sound.seconds };
}

function outputCount(game, volumeBytes) {
  const inside = game.inside.length;
  // Count files on the card, including the report and each rebuilt archive.
  // The container adds one index plus volumes. Deduplication and padding can
  // change the final volume count, especially near a split.
  const volumes = inside ? Math.floor((volumeBytes + 16 + 4 * inside) / VOLUME) + 1 : 0;
  return game.loose.length + game.archives.length + 1 + (inside ? 1 + volumes : 0);
}

// Work is counted in bytes; pictures and music take far longer than plain copies.
const costOf = (game, f, level) => { const t = game.task(f, level); return f.size * (t.picture || t.audioMode ? 1 : 0.05) + 2000; };
export const costs = (game, level) => game.items.reduce((n, f) => n + costOf(game, f, level), 0);

export async function pack(game, pool, sink, level, onProgress = () => {}, signal, packSpeed = 'standard') {
  const sp = SPEEDS[packSpeed] || SPEEDS.standard;
  const started = pool.now(), results = new Map(), written = new Map(), known = new Map(), skipped = [];
  await findZoomed(game, pool);
  signal?.throwIfAborted();
  const cost = f => costOf(game, f, level), total = costs(game, level);
  let done = 0, files = 0;
  const finished = (f, r) => {
    results.set(f, r);
    if (r.skipped) skipped.push(f.path);
    done += cost(f); ++files;
    onProgress({ phase: 'pack', part: done / total, files, of: game.items.length, seconds: (pool.now() - started) / 1000 });
  };
  const convert = async (f, container) => pool.run({ ...game.task(f, level), file: await f.file(), container, speed: sp.code, zstdLevel: sp.zstd });

  const outPath = (f, r) => {
    if (!r?.newExt) return f.path;
    const e = suffix(f.path);
    return e ? f.path.slice(0, -e.length) + r.newExt : f.path + r.newExt;
  };
  await parallel(game.loose, pool.count + 2, async f => {
    const r = f.size > BIG ? { kind: game.task(f, level).kind, how: 'original', same: true, size: f.size } : await convert(f, false);
    const dstPath = outPath(f, r), out = await sink.create(dstPath);
    if (f.size > BIG) r.chunks = await copyLarge(f, out, signal, pool);
    else if (r.data) await out.write(r.data);
    else if (f.stream) for await (const part of f.stream()) await out.write(part);
    else await out.copy(await f.file());
    await out.close();
    written.set(dstPath, r.size);
    finished(f, { ...r, data: null });
  }, pool.ahead, f => f.size);

  // Files of the same size may be copies of each other: those are compared before they are converted.
  const convertOnce = (list, container) => {
    const rule = f => { const t = game.task(f, level); return [f.size, suffix(f.path), t.plain, t.isSfx, t.shrink ? t.shrink.known : '-', t.minifyJson, t.optimizeFont].join('|'); };
    const count = new Map();
    for (const f of list) count.set(rule(f), (count.get(rule(f)) || 0) + 1);
    let before = Promise.resolve();
    return async f => {
      if (count.get(rule(f)) === 1) return convert(f, container);
      // Hashes come back in any order, but the first copy in the list has to be the one with the content: it is written first.
      const turn = before;
      let next, p;
      before = new Promise(r => { next = r; });
      try {
        const t = game.task(f, level);
        const key = rule(f) + await pool.run({ type: 'hash', file: await f.file(), crypt: t.crypt, wolf: t.wolf });
        await turn;
        p = known.get(key);
        if (!p) {
          p = convert(f, container);
          const metadata = p.then(r => ({ ...r, data: null }));
          metadata.catch(() => {});
          known.set(key, metadata);
        }
      } finally { next(); }
      return p;
    };
  };
  const create = async path => {
    const f = await sink.create(path);
    let n = 0;
    return { write: d => { n += d.length; return f.write(d); }, writeAt: (at, d) => f.writeAt(at, d), close: async () => { written.set(path, n); await f.close(); } };
  };
  const pfx = game.danteDisk ? '' : game.prefix;
  let mapManifest = null, manifestBytes = null, manifestSha = null, manifestMaps = 0;
  let bfsRanks = new Map();
  if (game.isWeb && game.inside.length) {
    const byLocal = new Map(game.items.filter(f => f.path.startsWith(pfx)).map(f => [f.path.slice(pfx.length), f]));
    mapManifest = await buildMvManifest(game, async rel => {
      const f = byLocal.get(rel);
      return f ? new Uint8Array(await (await f.file()).arrayBuffer()) : new Uint8Array(0);
    });
    if (mapManifest && Object.keys(mapManifest.maps).length) {
      manifestMaps = Object.keys(mapManifest.maps).length;
      bfsRanks = bfsOrderRanks(mapManifest);
      manifestBytes = new TextEncoder().encode(JSON.stringify(mapManifest));
      manifestSha = await sha(manifestBytes);
    }
  }
  const inside = [...game.inside].sort((a, b) => {
    const la = a.path.slice(pfx.length), lb = b.path.slice(pfx.length);
    const ra = bfsRanks.get(la.toLowerCase()), rb = bfsRanks.get(lb.toLowerCase());
    if (ra && rb) {
      for (let i = 0; i < 3; ++i) if (ra[i] !== rb[i]) return ra[i] - rb[i];
      return byName(la, lb);
    }
    if (ra) return -1;
    if (rb) return 1;
    return containerOrder(la, lb);
  });
  for (const a of game.archives) {
    await a.check?.();
    const out = await create(a.path);
    const w = a.kind === 'wolf' ? new DxaWriter(out, a.members) : new RgssWriter(out, a.version, a.members);
    await w.start();
    const dedup = a.kind === 'wolf' || a.version === 3;
    await ordered(a.items, pool, dedup ? convertOnce(a.items, false) : f => convert(f, false), async (f, r) => {
      await w.add(r.data || new Uint8Array(0), r.sha);
      finished(f, { ...r, data: null });
    });
    await w.finish();
    await out.close();
    known.clear();
  }
  let index = null;
  const hasManifest = manifestBytes !== null && !inside.some(f => f.path.slice(pfx.length).toLowerCase() === 'hardrpg-manifest.json');
  if (inside.length) {
    const c = new ContainerWriter(name => create(pfx + name));
    if (hasManifest) {
      await c.add('hardrpg-manifest.json', manifestSha + 'raw', manifestBytes, manifestBytes.length, manifestBytes.length);
    }
    await ordered(inside, pool, convertOnce(inside, true), async (f, r) => {
      const t = game.task(f, level);
      await c.add(f.path.slice(pfx.length), r.sha + (t.raw || t.picture), r.data || new Uint8Array(0), r.size, f.size);
      finished(f, { ...r, data: null });
    });
    const near = p => p.startsWith(pfx), local = p => p.slice(pfx.length);
    index = await c.finish([...game.loose.filter(f => near(f.path)).map(f => [local(f.path), results.get(f).size, f.size]),
      ...game.archives.filter(a => near(a.path)).map(a => [local(a.path), written.get(a.path), a.size])]);
    written.set(pfx + 'hardrpg.pak', index.length);
  }
  known.clear();

  // Read the finished copy back: every file must hold what was made of it.
  const checks = [], bad = [];
  for (const f of game.loose) checks.push(async () => {
    const r = results.get(f), file = await sink.get(outPath(f, r));
    if (r.chunks ? !await verifyLarge(file, r.chunks, signal) : await pool.run({ type: 'check', file }) !== r.sha) bad.push(f.path);
  });
  if (inside.length) {
    const rows = await containerIndex(new Blob([index])), volumes = new Map();
    for (const f of inside) checks.push(async () => {
      const [block, size, raw] = rows.get(fnv(f.path.slice(pfx.length))) || [], n = Math.floor(block * 16 / 2 ** 31), at = block * 16 % 2 ** 31;
      if (size === undefined) return bad.push(f.path);
      if (!volumes.has(n)) volumes.set(n, sink.get(`${pfx}hardrpg.p${String(n).padStart(2, '0')}`));
      if (await pool.run({ type: 'check', file: (await volumes.get(n)).slice(at, at + size), raw }) !== results.get(f).sha) bad.push(f.path);
    });
    if (hasManifest) checks.push(async () => {
      const [block, size, raw] = rows.get(fnv('hardrpg-manifest.json')) || [], n = Math.floor(block * 16 / 2 ** 31), at = block * 16 % 2 ** 31;
      if (size === undefined) return bad.push('hardrpg-manifest.json');
      if (!volumes.has(n)) volumes.set(n, sink.get(`${pfx}hardrpg.p${String(n).padStart(2, '0')}`));
      if (await pool.run({ type: 'check', file: (await volumes.get(n)).slice(at, at + size), raw }) !== manifestSha) bad.push('hardrpg-manifest.json');
    });
  }
  for (const a of game.archives) {
    const blob = await sink.get(a.path);
    if (a.kind === 'wolf') {
      const now = await dxaMembers(blob);
      if (!now || now.members.length !== a.members.length) { bad.push(a.path); continue; }
      const byNameMap = new Map(now.members.map(m => [m.name, m]));
      a.items.forEach(f => checks.push(async () => {
        const m = byNameMap.get(f.path);
        if (!m || await pool.run({ type: 'check', file: blob.slice(m.offset, m.offset + m.storedSize), wolf: { size: m.size, fkey: m.fkey, press: m.press, huff: m.huff } }) !== results.get(f).sha) bad.push(f.path);
      }));
    } else {
      const now = await rgssMembers(blob);
      if (now.members.length !== a.members.length) bad.push(a.path);
      a.items.forEach((f, i) => checks.push(async () => {
        const m = now.members[i];
        if (m?.name !== f.path || await pool.run({ type: 'check', file: blob.slice(m.offset, m.offset + m.size), crypt: m.key }) !== results.get(f).sha) bad.push(f.path);
      }));
    }
  }
  let checked = 0;
  const weights = [...game.loose, ...inside, ...game.archives.flatMap(a => a.items)].map(f => f.size);
  let checkIndex = 0;
  await parallel(checks, pool.count * 2, async c => { signal?.throwIfAborted(); await c(); onProgress({ phase: 'check', part: ++checked / checks.length, files: checked, of: checks.length }); }, pool.ahead, () => weights[checkIndex++]);
  if (bad.length) throw new Error(`${bad.length} files did not come out right: ${bad.slice(0, 5).join(', ')}`);

  const by = new Map(), gone = {};
  for (const [f, r] of results) for (const how of ['', r.how]) {
    const k = r.kind + '|' + how, v = by.get(k) || { kind: r.kind, how, files: 0, before: 0, after: 0 };
    by.set(k, { ...v, files: v.files + 1, before: v.before + f.size, after: v.after + r.size });
  }
  for (const f of game.drop) gone[f.why] = (gone[f.why] || 0) + f.size;
  const sum = v => v.reduce((a, b) => a + b, 0), card = v => sum(v.map(n => Math.ceil(n / 65536) * 65536));
  const before = game.files.map(f => f.size), after = [...written.values()];
  const { pictures, sound } = level === 'custom' ? game.custom : { pictures: level, sound: level };
  const report = { packer_version: PACKER_VERSION, settings: { version: 1, game: game.name,
      preset: level, pack_speed: packSpeed, manual_key_used: Boolean(game.needsKey && game.key),
      pictures, sound: sound === 'lossless' ? 'keep' : sound, full_size: pictures === 'lossless' },
    made_with: 'HardRPG Game Packer (web)', engine: game.isWeb ? 'MV/MZ' : game.isRgss ? 'RGSS' : game.engine, screen: game.isWeb ? game.screen : null,
    seconds: Math.round((pool.now() - started) / 100) / 10, before: sum(before), after: sum(after), files_before: before.length, files_after: after.length,
    card_before_64k: card(before), card_after_64k: card(after), manifest_maps: manifestMaps,
    container_order: manifestMaps ? 'map-bfs' : (inside.length ? 'folder-locality' : 'loose'),
    kinds: [...by.values()].sort((a, b) => byName(a.kind + a.how, b.kind + b.how)),
    left_out: gone, left_out_files: game.drop.map(f => f.path) };
  const f = await sink.create(pfx + 'hardrpg-packed.json');
  // Include the report itself. Its length changes only when a byte count
  // gains a digit, or when crossing a 64 KiB allocation boundary.
  report.files_after++;
  const payload = report.after, allocated = report.card_after_64k;
  let manifest;
  for (;;) {
    manifest = bytesOf(JSON.stringify(report, null, 1));
    if (report.after === payload + manifest.length) break;
    report.after = payload + manifest.length;
    report.card_after_64k = allocated + card([manifest.length]);
  }
  await f.write(manifest);
  await f.close();
  if (index) {
    const pak = game.prefix + 'hardrpg.pak', out = await sink.create(pak);
    await out.write(index);
    await out.close();
    const back = new Uint8Array(await (await sink.get(pak)).arrayBuffer());
    if (back.length !== index.length || back.some((b, i) => b !== index[i])) throw new Error('hardrpg.pak did not come out right');
  }
  if (await sha(await (await sink.get(game.prefix + 'hardrpg-packed.json')).arrayBuffer()) !== await sha(manifest))
    throw new Error('The packing report did not come out right.');
  await sink.finish(signal, onProgress, pool);
  signal?.throwIfAborted();
  return { ...report, skipped };
}
