// Reading a game folder and writing the new one: real folders (Chromium on a computer) or a ZIP (phones and other browsers).
// Copyright (C) 2026 Asukate - GNU General Public License v3.
import { ask, bytesOf, join, words } from './formats.js';
import { crc32 } from './zip.js';

// ---- reading ----
export async function readFolder(dir, onCount = () => {}, signal) {
  const out = [];
  const walk = async (d, prefix) => {
    const dirs = [], files = [];
    for await (const h of d.values()) (h.kind === 'directory' ? dirs : files).push(h);
    signal?.throwIfAborted();
    for (let i = 0; i < files.length; i += 64) {
      const sizes = await Promise.all(files.slice(i, i + 64).map(async h => (await h.getFile()).size));
      sizes.forEach((size, j) => out.push({ path: prefix + files[i + j].name, size, file: () => files[i + j].getFile() }));
      onCount(out.length);
    }
    for (const s of dirs) await walk(s, prefix + s.name + '/');
  };
  await walk(dir, '');
  return out.sort((a, b) => a.path < b.path ? -1 : 1);
}
// From <input webkitdirectory>.
export function readPicked(list) {
  const files = [...list], name = files[0]?.webkitRelativePath.split('/')[0] || '';
  if (files.length && !name) throw new Error('no folder');   // an old iPhone hands over single files instead
  return { name, files: files.map(f => ({ path: f.webkitRelativePath.slice(name.length + 1), size: f.size, file: async () => f })).sort((a, b) => a.path < b.path ? -1 : 1) };
}

// The same as folders that can be walked through, for the game finder.
export function pickedTree({ name, files }) {
  const root = { name, files: new Map(), dirs: new Map(), list: files };
  for (const f of files) {
    const parts = f.path.split('/');
    let d = root;
    parts.slice(0, -1).forEach((p, i) => {
      const low = p.toLowerCase(), at = parts.slice(0, i + 1).join('/').length + 1;
      if (!d.dirs.has(low)) { const n = { name: p, files: new Map(), dirs: new Map(), list: [] }; d.dirs.set(low, { name: p, open: async () => n, n }); }
      d = d.dirs.get(low).n;
      d.list.push({ ...f, path: f.path.slice(at) });
    });
    d.files.set(parts.at(-1).toLowerCase(), f);
  }
  return root;
}
export async function folderTree(handle) {
  const t = { name: handle.name, handle, files: new Map(), dirs: new Map() };
  for await (const h of handle.values()) {
    if (h.kind === 'directory') t.dirs.set(h.name.toLowerCase(), { name: h.name, open: () => folderTree(h) });
    else t.files.set(h.name.toLowerCase(), { file: () => h.getFile() });
  }
  return t;
}

// ---- writing ----
export const PARENT = 'HardRPG packed', MARK = 'NOT FINISHED.txt';
const missing = e => { if (e.name === 'NotFoundError') return null; throw e; };

export class FolderSink {
  // What <chosen>/HardRPG packed/<name> is now: null, 'unfinished', 'packed', or 'other' for anything not made here.
  static async look(chosen, name) {
    const parent = await chosen.getDirectoryHandle(PARENT).catch(missing), old = await parent?.getDirectoryHandle(name).catch(missing);
    if (!old) return null;
    if (await old.getFileHandle(MARK).catch(missing)) return 'unfinished';
    const packed = async (d, deep) => {
      if (await d.getFileHandle('hardrpg-packed.json').catch(missing)) return true;
      if (deep) for await (const h of d.values()) if (h.kind === 'directory' && await packed(h, deep - 1)) return true;
      return false;
    };
    return await packed(old, 2) ? 'packed' : 'other';
  }
  static async within(source, chosen) { return !!source && ((await source.isSameEntry(chosen)) || !!(await source.resolve(chosen))); }
  // Writes to <chosen>/HardRPG packed/<name>. The game folder itself is refused, and what is there is only replaced when asked to.
  static async open(chosen, name, source, replace) {
    if (await FolderSink.within(source, chosen)) throw new Error('inside the game');
    const was = await FolderSink.look(chosen, name);
    if (was && (!replace || was === 'other')) throw new Error('the folder exists');
    const s = new FolderSink();
    s.chosen = chosen; s.name = name;
    s.parentWasThere = !!await chosen.getDirectoryHandle(PARENT).catch(missing);
    s.parent = await chosen.getDirectoryHandle(PARENT, { create: true });
    if (was) await s.parent.removeEntry(name, { recursive: true });
    s.root = await s.parent.getDirectoryHandle(name, { create: true });
    s.dirs = new Map([['', s.root]]);
    s.writers = new Set();
    try {
      const f = await s.create(MARK);
      await f.write(bytesOf('HardRPG Game Packer is still writing this copy, or it was interrupted. Do not use it.\r\n'));
      await f.close();
    } catch (e) { await s.remove(); throw e; }
    return s;
  }
  async dir(path) {
    if (!this.dirs.has(path)) {
      const i = path.lastIndexOf('/');
      // The promise is kept, so that files written at the same time share one folder.
      this.dirs.set(path, (async () => (await this.dir(i < 0 ? '' : path.slice(0, i))).getDirectoryHandle(path.slice(i + 1), { create: true }))());
    }
    return this.dirs.get(path);
  }
  async handle(path, create) {
    const i = path.lastIndexOf('/');
    return ask(this.dir(i < 0 ? '' : path.slice(0, i)), 'getFileHandle', path.slice(i + 1), { create });
  }
  async create(path) {
    const out = await ask(this.handle(path, true), 'createWritable'), writers = this.writers;
    writers.add(out);
    let parts = [], waiting = 0, at = 0;
    const flush = async () => {
      if (!waiting) return;
      const data = parts.length === 1 ? parts[0] : join(parts);
      parts = []; waiting = 0;
      await out.write({ type: 'write', position: at, data });
      at += data.length;
    };
    return {
      async write(data) { parts.push(data); waiting += data.length; if (waiting >= 4 << 20) await flush(); },
      async copy(blob) { await flush(); await out.write({ type: 'write', position: at, data: blob }); at += blob.size; },
      async writeAt(position, data) { await flush(); await out.write({ type: 'write', position, data }); },
      async close() { await flush(); await out.close(); writers.delete(out); },
    };
  }
  async get(path) { return ask(this.handle(path), 'getFile'); }
  async finish() { await this.root.removeEntry(MARK); }
  // After an error or Cancel: takes away what was written, which is this copy only.
  async remove() {
    for (const w of this.writers || []) await w.abort().catch(() => {});
    for (let i = 0; ; ++i) {
      try { await this.parent.removeEntry(this.name, { recursive: true }); break; } catch (e) {
        if (e.name === 'NotFoundError') break;
        if (i === 9) throw e;
        await new Promise(r => setTimeout(r, 200));   // a file is still being closed
      }
    }
    if (!this.parentWasThere) await this.chosen.removeEntry(PARENT).catch(() => {});
  }
}

// Makes an uncompressed ZIP of the copy. The files lie in the store (store.js), or in memory when it has no disk.
export class ZipSink {
  constructor(name, store) { Object.assign(this, { name, store, files: new Map(), kept: [] }); }
  async create(path) {
    const files = this.files;
    if (this.store.disk) {
      const f = await this.store.create();
      this.kept.push(f);
      return { ...f, close: async () => { await f.close(); files.set(path, await f.get()); } };
    }
    const parts = [];
    return {
      async write(d) { parts.push(d); },
      async copy(b) { parts.push(b); },
      async writeAt(at, d) {   // only used for the table at the start, which has its own part
        if (at || parts[0].length !== d.length) throw new Error('not possible');
        parts[0] = d;
      },
      async close() { files.set(path, new Blob(parts)); },
    };
  }
  async get(path) { return this.files.get(path); }
  async finish() {
    const out = [], central = [], now = new Date();
    const date = [(now.getHours() << 11) | (now.getMinutes() << 5) | (now.getSeconds() >> 1), ((now.getFullYear() - 1980) << 9) | ((now.getMonth() + 1) << 5) | now.getDate()];
    const short = (...v) => { const b = new Uint8Array(v.length * 2), d = new DataView(b.buffer); v.forEach((n, i) => d.setUint16(i * 2, n, true)); return b; };
    // Past 4 GB or 65535 files the ZIP64 fields take over; smaller copies stay plain ZIPs.
    const MAX = this.max || 0xffffffff, long = n => words(n % 2 ** 32, Math.floor(n / 2 ** 32));
    let at = 0, size = 0;
    for (const [path, blob] of this.files) {
      if (blob.size >= 0xffffffff) throw new Error(`${path}: too large for a ZIP`);
      let crc = 0xffffffff;
      for (let i = 0; i < blob.size; i += 4 << 20) crc = crc32(new Uint8Array(await blob.slice(i, i + (4 << 20)).arrayBuffer()), crc);
      const name = bytesOf(this.name + '/' + path);
      const common = join([short(20, 0x800, 0, ...date), words((crc ^ 0xffffffff) >>> 0, blob.size, blob.size), short(name.length, 0)]);
      const far = at >= MAX;
      if (far) common.set(short(45), 0);
      const c = join([words(0x02014b50), short(far ? 45 : 20), common.slice(0, 24), short(far ? 12 : 0), short(0, 0, 0), words(0, far ? 0xffffffff : at), name, ...(far ? [short(1, 8), long(at)] : [])]);
      out.push(words(0x04034b50), common, name, blob);
      at += 4 + common.length + name.length + blob.size;
      central.push(c); size += c.length;
    }
    const n = central.length, big = at >= MAX || n >= 0xffff;
    const end64 = big ? [words(0x06064b50), long(44), short(45, 45), words(0, 0), long(n), long(n), long(size), long(at), words(0x07064b50, 0), long(at + size), words(1)] : [];
    this.zip = new Blob([...out, ...central, ...end64, words(0x06054b50), short(0, 0, Math.min(n, 0xffff), Math.min(n, 0xffff)), words(size, big ? 0xffffffff : at), short(0)], { type: 'application/zip' });
  }
  async remove() { this.files.clear(); await Promise.all(this.kept.splice(0).map(f => f.remove().catch(() => {}))); }
}
