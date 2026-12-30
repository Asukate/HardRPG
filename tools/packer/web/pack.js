// Runs the workers: estimate, pack, and the check of the finished copy.
// Copyright (C) 2026 Asukate - GNU General Public License v3.
import { ContainerWriter, RgssWriter, byName, bytesOf, containerIndex, fnv, rgssMembers } from './formats.js';
import { BIG, suffix } from './rules.js';


export class Pool {
  // ahead: bytes that may be worked on at the same time
  static async start(count, ahead = 192 << 20) {
    const p = new Pool();
    const module = await WebAssembly.compile(await (await fetch(new URL('codec.wasm', import.meta.url))).arrayBuffer());
    Object.assign(p, { ahead, held: 0, rested: 0, idle: [], queue: [], waiting: new Map(), id: 0, count, workers: [] });
    await Promise.all(Array.from({ length: count }, () => new Promise((ok, bad) => {
      const w = new Worker(new URL('worker.js', import.meta.url), { type: 'module' });
      p.workers.push(w);
      w.onerror = e => { bad(new Error(e.message || 'a worker did not start')); p.stop(new Error(e.message || 'a worker stopped')); };
      w.onmessage = ({ data }) => {
        if (data.id === 0) { w.onmessage = m => p.answer(w, m.data); p.idle.push(w); return data.error ? bad(new Error(data.error.message)) : ok(); }
      };
      w.postMessage({ id: 0, type: 'start', module, most: ahead * 8 / 3 });
    })));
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
  pause() { this.held ||= performance.now(); }
  resume() { if (this.held) this.rested += performance.now() - this.held; this.held = 0; this.next(); }
  now() { return (this.held || performance.now()) - this.rested; }
  next() {
    while (!this.held && this.idle.length && this.queue.length) {
      const { job, ok, bad } = this.queue.shift(), id = ++this.id;
      this.waiting.set(id, { ok, bad });
      this.idle.pop().postMessage({ ...job, id });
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
async function parallel(items, count, run) {
  let i = 0;
  await Promise.all(Array.from({ length: count }, async () => { while (i < items.length) await run(items[i++]); }));
}

async function findZoomed(game, pool) {
  if (game.zoomed || !game.isWeb) return;
  game.zoomed = await pool.run({ type: 'zoom', files: game.shown < 0.96 ? await Promise.all(game.events.map(f => f.file())) : [] });
}

// Converts a random sample, larger files more often, so that the mean saving is right on average.
export async function estimate(game, pool, level, count = 24) {
  if (level !== 'lossless') await findZoomed(game, pool);
  let seed = 1;
  const random = () => { seed = (seed + 0x6D2B79F5) | 0; let t = Math.imul(seed ^ (seed >>> 15), 1 | seed); t = (t + Math.imul(t ^ (t >>> 7), 61 | t)) ^ t; return ((t ^ (t >>> 14)) >>> 0) / 2 ** 32; };
  const inside = new Set(game.inside), groups = { picture: [], music: [], data: [], rest: [] };
  for (const f of game.items) {
    const t = game.task(f, level);
    groups[t.picture ? 'picture' : t.music && t.small ? 'music' : inside.has(f) && !t.raw ? 'data' : 'rest'].push(f);
  }
  let after = 0, ms = 0;
  const samples = [];
  for (const [name, g] of Object.entries(groups)) {
    const total = g.reduce((n, f) => n + f.size, 0);
    if (name === 'rest' || !total) { after += total; continue; }
    const pick = new Map();
    for (let i = Math.min(name === 'picture' ? count : count / 3, g.length * 4); i > 0; --i) {
      let at = random() * total, j = 0;
      while (j < g.length - 1 && (at -= g[j].size) >= 0) ++j;
      pick.set(g[j], (pick.get(g[j]) || 0) + 1);
    }
    let n = 0, ratio = 0, cost = 0;
    await Promise.all([...pick].map(async ([f, times]) => {
      const r = await pool.run({ ...game.task(f, level), file: await f.file(), container: inside.has(f) });
      n += times;
      ratio += times * (r.data ? r.data.length : r.size) / Math.max(1, f.size);
      cost += times * r.ms / Math.max(1, f.size);
      samples.push({ f, how: r.how, kind: name, data: r.data });
    }));
    after += total * ratio / n;
    ms += total * cost / n;
  }
  return { after, seconds: ms / 1000 / pool.count, samples };
}

// Work is counted in bytes; pictures and music take far longer than plain copies.
const costOf = (game, f, level) => { const t = game.task(f, level); return f.size * (t.picture || (t.small && t.music) ? 1 : 0.05) + 2000; };
export const costs = (game, level) => game.items.reduce((n, f) => n + costOf(game, f, level), 0);

export async function pack(game, pool, sink, level, onProgress = () => {}) {
  const started = pool.now(), results = new Map(), written = new Map(), known = new Map(), skipped = [];
  await findZoomed(game, pool);
  const cost = f => costOf(game, f, level), total = costs(game, level);
  let done = 0, files = 0;
  const finished = (f, r) => {
    results.set(f, r);
    if (r.skipped) skipped.push(f.path);
    done += cost(f); ++files;
    onProgress({ phase: 'pack', part: done / total, files, of: game.items.length, seconds: (pool.now() - started) / 1000 });
  };
  const convert = async (f, container) => pool.run({ ...game.task(f, level), file: await f.file(), container });

  await parallel(game.loose, pool.count + 2, async f => {
    const r = f.size > BIG ? { kind: game.task(f, level).kind, how: 'original', same: true, size: f.size } : await convert(f, false);
    const out = await sink.create(f.path);
    if (r.data) await out.write(r.data);
    else if (f.stream) for await (const part of f.stream()) await out.write(part);
    else await out.copy(await f.file());
    await out.close();
    written.set(f.path, r.size);
    finished(f, { ...r, data: null });
  });

  // Files of the same size may be copies of each other: those are compared before they are converted.
  const convertOnce = (list, container) => {
    const rule = f => { const t = game.task(f, level); return [f.size, suffix(f.path), t.plain, t.shrink ? t.shrink.known : '-'].join('|'); };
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
        const key = rule(f) + await pool.run({ type: 'hash', file: await f.file(), crypt: game.task(f, level).crypt });
        await turn;
        p = known.get(key);
        if (!p) known.set(key, p = convert(f, container));
        else p = p.then(r => ({ ...r, data: null }));
      } finally { next(); }
      return p;
    };
  };
  const create = async path => {
    const f = await sink.create(path);
    let n = 0;
    return { write: d => { n += d.length; return f.write(d); }, writeAt: (at, d) => f.writeAt(at, d), close: async () => { written.set(path, n); await f.close(); } };
  };
  const inside = [...game.inside].sort((a, b) => byName(a.path, b.path));
  for (const a of game.archives) {
    await a.check?.();
    const out = await create(a.path), w = new RgssWriter(out, a.version, a.members);
    await w.start();
    await ordered(a.items, pool, a.version === 3 ? convertOnce(a.items, false) : f => convert(f, false), async (f, r) => {
      await w.add(r.data || new Uint8Array(0), r.sha);
      finished(f, { ...r, data: null });
    });
    await w.finish();
    await out.close();
    known.clear();
  }
  let index = null;
  if (inside.length) {
    const c = new ContainerWriter(name => create(game.prefix + name));
    await ordered(inside, pool, convertOnce(inside, true), async (f, r) => {
      const t = game.task(f, level);
      await c.add(f.path.slice(game.prefix.length), r.sha + (t.raw || t.picture), r.data || new Uint8Array(0), r.size, f.size);
      finished(f, { ...r, data: null });
    });
    const near = p => p.startsWith(game.prefix), local = p => p.slice(game.prefix.length);
    index = await c.finish([...game.loose.filter(f => near(f.path)).map(f => [local(f.path), results.get(f).size, f.size]),
      ...game.archives.filter(a => near(a.path)).map(a => [local(a.path), written.get(a.path), a.size])]);
    written.set(game.prefix + 'hardrpg.pak', index.length);
  }
  known.clear();

  // Read the finished copy back: every file must hold what was made of it.
  const checks = [], bad = [];
  for (const f of game.loose) checks.push(async () => {
    const file = await sink.get(f.path), r = results.get(f);
    if (r.sha ? await pool.run({ type: 'check', file }) !== r.sha : file.size !== f.size) bad.push(f.path);
  });
  if (inside.length) {
    const rows = await containerIndex(new Blob([index])), volumes = new Map();
    for (const f of inside) checks.push(async () => {
      const [block, size, raw] = rows.get(fnv(f.path.slice(game.prefix.length))) || [], n = Math.floor(block * 16 / 2 ** 31), at = block * 16 % 2 ** 31;
      if (size === undefined) return bad.push(f.path);
      if (!volumes.has(n)) volumes.set(n, sink.get(`${game.prefix}hardrpg.p${String(n).padStart(2, '0')}`));
      if (await pool.run({ type: 'check', file: (await volumes.get(n)).slice(at, at + size), raw }) !== results.get(f).sha) bad.push(f.path);
    });
  }
  for (const a of game.archives) {
    const blob = await sink.get(a.path), now = await rgssMembers(blob);
    if (now.members.length !== a.members.length) bad.push(a.path);
    a.items.forEach((f, i) => checks.push(async () => {
      const m = now.members[i];
      if (m?.name !== f.path || await pool.run({ type: 'check', file: blob.slice(m.offset, m.offset + m.size), crypt: m.key }) !== results.get(f).sha) bad.push(f.path);
    }));
  }
  let checked = 0;
  await parallel(checks, pool.count * 2, async c => { await c(); onProgress({ phase: 'check', part: ++checked / checks.length, files: checked, of: checks.length }); });
  if (bad.length) throw new Error(`${bad.length} files did not come out right: ${bad.slice(0, 5).join(', ')}`);

  const by = new Map(), gone = {};
  for (const [f, r] of results) for (const how of ['', r.how]) {
    const k = r.kind + '|' + how, v = by.get(k) || { kind: r.kind, how, files: 0, before: 0, after: 0 };
    by.set(k, { ...v, files: v.files + 1, before: v.before + f.size, after: v.after + r.size });
  }
  for (const f of game.drop) gone[f.why] = (gone[f.why] || 0) + f.size;
  const sum = v => v.reduce((a, b) => a + b, 0), card = v => sum(v.map(n => Math.ceil(n / 65536) * 65536));
  const before = game.files.map(f => f.size), after = [...written.values()];
  const report = { settings: { version: 1, game: game.name, pictures: level, sound: level === 'small' ? 'small' : 'keep', full_size: level === 'lossless' },
    made_with: 'HardRPG Game Packer (web)', engine: game.isWeb ? 'MV/MZ' : 'RGSS', screen: game.isWeb ? game.screen : null,
    seconds: Math.round((pool.now() - started) / 100) / 10, before: sum(before), after: sum(after), files_before: before.length, files_after: after.length,
    card_before_64k: card(before), card_after_64k: card(after), kinds: [...by.values()].sort((a, b) => byName(a.kind + a.how, b.kind + b.how)),
    left_out: gone, left_out_files: game.drop.map(f => f.path) };
  const f = await sink.create(game.prefix + 'hardrpg-packed.json');
  await f.write(bytesOf(JSON.stringify(report, null, 1)));
  await f.close();
  if (index) {
    const pak = game.prefix + 'hardrpg.pak', out = await sink.create(pak);
    await out.write(index);
    await out.close();
    const back = new Uint8Array(await (await sink.get(pak)).arrayBuffer());
    if (back.length !== index.length || back.some((b, i) => b !== index[i])) throw new Error('hardrpg.pak did not come out right');
  }
  await sink.finish();
  return { ...report, skipped };
}
