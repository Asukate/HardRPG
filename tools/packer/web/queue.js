// The list of games to pack, one after the other. No page elements here.
// Copyright (C) 2026 Asukate - GNU General Public License v3.
import { FolderSink, PARENT, ZipSink, readFolder } from './folders.js';
import { Pool, costs, pack } from './pack.js';
import { Game, LEVELS } from './rules.js';

export const total = files => files.reduce((n, f) => n + f.size, 0);
const sizeText = n => n >= 1e9 ? +(n / 1e9).toFixed(2) + ' GB' : +(n / 1e6).toFixed(2) + ' MB';
const diskTrouble = e => e.name === 'QuotaExceededError' || e.name === 'AbortError';   // Chrome reports a write without space as AbortError too

// States: reading, waiting, asks (a copy exists), packing, done, failed, skipped.
export class Queue {
  // store: where ZIPs are made (store.js), for a browser that cannot write folders
  constructor({ workers, ahead, canWrite, store, openStore, explain, onChange, packSpeed = 'standard' }) {
    Object.assign(this, { workers, ahead, canWrite, store, openStore, explain, onChange, packSpeed, games: [], level: 'balanced', chosen: null, running: false, paused: false, why: '',
      current: null, speed: {}, past: {}, id: 0, wake: [], reads: Promise.resolve() });
  }
  levelOf(g) { return g.level || this.level; }
  count(...states) { return this.games.filter(g => states.includes(g.state)).length; }
  changed(g) {
    this.onChange(g);
    this.wake.splice(0).forEach(f => f());
  }
  set(g, state, note = '') { Object.assign(g, { state, note }); this.changed(g); }

  // source: {name, handle} or {name, files}
  async add(source) {
    if (source.handle) for (const g of this.games) if (g.handle && !['done', 'skipped'].includes(g.state) && await g.handle.isSameEntry(source.handle)) return null;
    const g = { id: ++this.id, folder: source.name, name: source.name, handle: source.handle, dir: source.dir, picked: source.picked, files: source.files, level: null, state: 'reading', note: '', found: 0 };
    this.games.push(g);
    this.read(g);
    return g;
  }
  read(g) {
    g.looked = null;
    g.custom ||= { pictures: 'balanced', sound: 'lossless' };
    g.estimates = {};
    g.fileCounts = {};
    g.estimateError = false;
    const reader = g.reader = new AbortController();
    this.set(g, 'reading');
    return g.reading = this.reads = this.reads.then(async () => {
      if (reader.signal.aborted || g.state !== 'reading') return;
      try {
        const game = await this.open(g);
        if (reader.signal.aborted || g.state !== 'reading') return;
        g.name = this.free(game.name, g);
        Object.assign(g, { engine: game.engine, title: game.title, before: total(game.files), count: game.files.length, cost: Object.fromEntries(LEVELS.map(l => [l, costs(game, l)])) });
        if (game.packed) return this.set(g, 'failed', 'This game is already packed. Choose the original.');
        const storage = !this.canWrite && await this.store;
        if (reader.signal.aborted) return;
        if (storage && g.before > storage.limit) return this.set(g, 'failed', storage.disk ? 'Larger than 4 GB, the most a phone can pack. Use a computer for it.' :
          `Larger than ${sizeText(storage.limit)}, the most this browser can keep in memory. Use a normal window instead of a private one, or a Chromium browser on a computer.`);
        if (reader.signal.aborted || g.state !== 'reading') return;
        if (this.games.filter(x => x.state !== 'done').length === 1) g.game = game;     // about to be looked at
        this.set(g, 'waiting');
        if (this.chosen) await this.look(g);
      } catch (e) { if (!reader.signal.aborted && g.state === 'reading') this.set(g, 'failed', this.explain(e, 'read')); }
    });
  }
  async open(g, signal = g.state === 'reading' ? g.reader.signal : g.stop?.signal) {
    const first = g.state === 'reading';
    let shown = 0;
    const files = g.files || await readFolder(g.dir || g.handle, n => { g.found = n; this.onChange(g); }, signal);
    signal?.throwIfAborted();
    const game = await Game.open(g.folder, files, (n, of) => {
      if (first && g.state !== 'reading') throw new DOMException('stopped', 'AbortError');
      signal?.throwIfAborted();
      if (n < of && Date.now() - shown < 100) return;
      shown = Date.now();
      g.looked = [n, of];
      this.onChange(g);
    }, signal);
    if (g.manualKey && game.needsKey) game.key = g.manualKey.slice();
    if (game.danteDisk) {
      const card = list => list.reduce((n, f) => n + Math.ceil(f.size / 65536) * 65536, 0);
      g.cardHint = `With 64 KiB allocation units, the source takes about ${sizeText(card(game.files))} and the extracted copy takes about ${sizeText(card(game.loose) + 65536)}. Small files can use more card space.`;
      if (/^game$/i.test(game.name)) game.title = game.danteDisk.file.path.split('/').pop().replace(/\.[^.]+$/, '');
    }
    if (/^(www|game)$/i.test(game.name)) game.name = game.title.replace(/[\\/:*?"<>|\x00-\x1f]/g, ' ').replace(/[. ]+$/, '').trim() || game.name;
    game.custom = g.custom;
    return game;
  }
  // Two games may have folders of the same name.
  free(name, me) {
    const used = new Set(this.games.filter(g => g !== me && g.engine && g.state !== 'skipped').map(g => g.name.toLowerCase()));
    let n = 1, s = name;
    while (used.has(s.toLowerCase())) s = `${name} ${++n}`;
    return s;
  }

  // Is there already a copy where this one would go?
  async look(g) {
    if (!this.canWrite || g.state !== 'waiting' || g.keepBoth) return;
    const was = await FolderSink.look(this.chosen, g.name);
    if (g.state !== 'waiting' || !was) return;
    this.set(g, 'asks', (was === 'unfinished' ? 'An unfinished copy' : 'A folder with this name') +
      ' is already there. Keep both to write a new numbered folder. Nothing will be replaced.');
  }
  answer(g, keepBoth) {
    if (g.state !== 'asks') return;
    g.keepBoth = keepBoth;
    this.set(g, keepBoth ? 'waiting' : 'skipped', keepBoth ? '' : 'The copy that was there stays.');
  }

  // Returns the name of the game the folder lies in, when it cannot be used.
  async saveTo(chosen) {
    for (const g of this.games) if (g.handle && await FolderSink.within(g.handle, chosen)) return g.folder;
    // Standard directory inputs don't expose handles. Check matching path
    // components against a real input file before accepting the destination.
    for (const g of this.games) if (g.picked && g.files) {
      for (const f of g.files) {
        const parts = [g.folder, ...f.path.split('/')];
        const leaf = parts.pop(), at = parts.lastIndexOf(chosen.name);
        if (at < 0) continue;
        let dir = chosen;
        try {
          for (const part of parts.slice(at + 1)) dir = await dir.getDirectoryHandle(part);
          const file = await (await dir.getFileHandle(leaf)).getFile();
          if (file.size === f.size && file.lastModified === (await f.file()).lastModified) return g.folder;
        } catch (e) {
          if (e.name !== 'NotFoundError' && e.name !== 'TypeMismatchError') throw e;
        }
        break;
      }
    }
    this.chosen = chosen;
    for (const g of this.games) {
      if (g.state === 'asks') this.set(g, 'waiting');
      if (g.state === 'waiting') { g.keepBoth = false; await this.look(g); }
    }
    return null;
  }

  async run() {
    if (this.running) return;
    this.running = true;
    this.paused = false; this.why = '';
    this.changed(null);
    const lock = await navigator.wakeLock?.request('screen').catch(() => null);
    try {
      for (;;) {
        if (this.paused) { await this.next(); continue; }
        const g = this.games.find(g => g.state === 'waiting');
        if (g) await this.one(g);
        else if (this.count('reading')) await this.next();
        else break;
      }
    } finally {
      this.running = false;
      lock?.release();
      this.changed(null);
    }
  }
  next() { return new Promise(r => this.wake.push(r)); }

  async one(g) {
    Object.assign(g, { part: 0, seconds: 0, phase: 'pack', stop: new AbortController(), done: 0 });
    this.current = g;
    this.set(g, 'packing');
    // The speed is that of all games packed so far: a single one can be far quicker or slower than the rest.
    const level = this.levelOf(g), past = this.past[level] ||= { work: 0, seconds: 0 };
    let sink = null;
    try {
      if (!this.canWrite) {
        if ((await this.store).failure) this.store = this.openStore();
        const store = await this.store;
        if (g.before > store.limit) throw new Error('This game exceeds the storage limit in this window.');
        const need = Math.min(g.before, g.estimates?.[level] ?? g.before);
        const room = await this.room(need);
        g.stop.signal.throwIfAborted();
        if (!room) return this.hold(g, 'Not enough space for the next ZIP. Save and remove finished ZIPs or free disk space, then continue.');
      }
      const game = g.game || await this.open(g);
      g.game = null;
      g.stop.signal.throwIfAborted();
      const cost = costs(game, level);
      g.cost[level] = cost;
      if (this.canWrite) {
        const sources = this.games.map(x => x.handle).filter(Boolean);
        const reserved = new Set(this.games.filter(x => x !== g && x.state !== 'skipped' && x.engine).map(x => x.name.toLowerCase()));
        sink = await FolderSink.open(this.chosen, g.name, sources, g.keepBoth, reserved);
        g.name = sink.name;
      } else {
        sink = new ZipSink(g.name, await this.store);
      }
      g.stop.signal.throwIfAborted();
      this.pool = await Pool.start(this.workers, this.ahead);
      g.stop.signal.throwIfAborted();
      if (this.paused) this.pool.pause();
      const r = await pack(game, this.pool, sink, level, p => {
        Object.assign(g, { part: p.part, phase: p.phase, done: p.files, of: p.of });
        if (p.phase === 'pack') { g.seconds = p.seconds; if (p.seconds > 3) this.speed[level] = (past.work + p.part * cost) / (past.seconds + p.seconds); }
        this.onChange(g);
      }, g.stop.signal, this.packSpeed);
      past.work += cost; past.seconds += g.seconds;
      const { left_out_files, ...report } = r;
      Object.assign(g, { report: { ...report, skipped: r.skipped.length }, after: r.after, before: r.before, keepBoth: false, files: null, dir: null });
      if (sink.zip) Object.assign(g, { sink, zip: URL.createObjectURL(sink.zip), zipSize: sink.zip.size });
      g.manualKey = null;
      this.set(g, 'done');
    } catch (e) {
      this.pool?.stop(e);
      const stopped = g.stop.signal.aborted, gone = !sink || await sink.remove().then(() => true, () => false);
      const rest = !sink || !this.canWrite ? '' : gone ? ' The unfinished copy was deleted.' : ` Inspect the unfinished copy in “${PARENT}” yourself.`;
      g.keepBoth = false;
      if (stopped) return this.set(g, 'skipped', 'Cancelled.' + rest);
      if (diskTrouble(e) && !this.canWrite) return this.hold(g, 'There is no room left for the copy. Free some space on this device, or save and remove finished games, then continue.');
      if (diskTrouble(e)) return this.hold(g, 'The disk is full or was removed. Free some space or choose another place, then continue.' + rest);
      const place = this.canWrite && e.message !== 'inside the game' && await this.chosen.getDirectoryHandle(PARENT, { create: true }).then(() => null, x => x);
      if (place) return this.hold(g, this.explain(place, 'write') + rest);
      if (e.message === 'the folder exists') { this.set(g, 'waiting'); return await this.look(g); }
      this.set(g, 'failed', this.explain(e, 'pack') + rest);
    } finally {
      this.pool?.stop(new Error('finished'));   // a fresh set of workers for each game: their memory is given back
      this.pool = this.current = null;
      this.changed(g);
    }
  }
  // Trouble that the next game would have as well: everything waits.
  hold(g, why) {
    this.paused = true; this.why = why;
    this.set(g, 'waiting');
  }
  pause() { this.paused = true; this.why = ''; this.pool?.pause(); this.changed(null); }
  resume() { this.paused = false; this.why = ''; this.pool?.resume(); this.changed(null); }

  cancel(g) {
    if (g.state === 'packing') { g.stop.abort(); this.pool?.stop(new Error('stopped')); this.changed(g); }
    else if (['waiting', 'asks', 'reading'].includes(g.state)) {
      g.reader?.abort();
      this.set(g, 'skipped', 'Cancelled.');
    }
  }
  cancelAll() {
    for (const g of [...this.games].reverse()) this.cancel(g);
    if (this.paused) this.resume();
  }
  retry(g) {
    Object.assign(g, { keepBoth: false, game: null, stop: null });
    this.games.push(...this.games.splice(this.games.indexOf(g), 1));
    this.read(g);
  }
  remove(g) {
    if (g.state === 'packing' || !this.games.includes(g)) return;
    g.reader?.abort();
    this.release(g);
    g.manualKey = null;
    g.state = 'removed'; g.game = g.files = null;
    this.games.splice(this.games.indexOf(g), 1);
    this.changed(null);
  }
  // Only among the games that wait: what is finished or running keeps its place.
  move(g, by) {
    const i = this.games.indexOf(g), movable = x => ['waiting', 'asks', 'reading'].includes(x?.state);
    let j = i + by;
    while (this.games[j] && !movable(this.games[j])) j += by;
    if (!movable(g) || !this.games[j]) return false;
    [this.games[i], this.games[j]] = [this.games[j], this.games[i]];
    this.changed(null);
    return true;
  }
  release(g) {
    if (!g.zip) return;
    URL.revokeObjectURL(g.zip);
    g.sink.remove();
    g.zip = g.sink = null;
  }
  // Only explicit removal releases a download. A click cannot confirm a save.
  async room(need) {
    const store = await this.store;
    if (store.disk) return await store.free() >= need;
    const held = this.games.reduce((n, g) => n + (g.zip ? g.zipSize : 0), 0);
    return held + need <= store.limit;
  }

  // Part of all the work, and the seconds left when the speed of every level still to come was measured.
  progress() {
    let all = 0, done = 0, left = 0;
    for (const g of this.games) {
      if (g.old || ['failed', 'skipped', 'asks'].includes(g.state)) continue;
      if (!g.cost) { left = null; continue; }
      const l = this.levelOf(g), c = g.cost[l] ?? g.cost.balanced;
      // Leave room on the overall bar for verification and ZIP creation.
      const convert = this.canWrite ? 0.9 : 0.8, part = g.part || 0;
      const fraction = g.phase === 'zip' ? 0.9 + 0.1 * part : g.phase === 'check' ? convert + 0.1 * part : convert * part;
      const d = g.state === 'done' ? c : g.state === 'packing' ? fraction * c : 0;
      all += c; done += d;
      if (c > d && left !== null) left = this.speed[l] ? left + (c - d) / this.speed[l] : null;
    }
    return { part: all ? done / all : 0, left };
  }
}
