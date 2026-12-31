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
      signal?.throwIfAborted();
      const sizes = await Promise.all(files.slice(i, i + 64).map(async h => (await h.getFile()).size));
      sizes.forEach((size, j) => out.push({ path: prefix + files[i + j].name, size, file: () => files[i + j].getFile() }));
      onCount(out.length);
    }
    for (const s of dirs) await walk(s, prefix + s.name + '/');
  };
  await walk(dir, '');
  return out.sort((a, b) => a.path < b.path ? -1 : 1);
}
// Chromium can silently filter valid names (including U+200C) from
// FileSystemDirectoryHandle.values(). Read drops through the Entries API.
// Keep native handles only for comparing source and destination identities.
export function droppedFolder(entry, native) {
  return {
    kind: 'directory', name: entry.name, native, fromDrop: true,
    async *values() {
      const reader = entry.createReader();
      for (;;) {
        const batch = await new Promise((ok, bad) => reader.readEntries(ok, bad));
        if (!batch.length) return;
        for (const item of batch) {
          if (item.isDirectory) yield droppedFolder(item, native && (() => native().then(d => d.getDirectoryHandle(item.name))));
          else if (item.isFile) yield {
            kind: 'file', name: item.name,
            getFile: () => new Promise((ok, bad) => item.file(ok, bad)),
          };
        }
      }
    },
  };
}

// From <input webkitdirectory>.
export function readPicked(list) {
  const files = [...list], name = files[0]?.webkitRelativePath.split('/')[0] || '';
  if (files.length && !name) throw new Error('no folder');   // an old iPhone hands over single files instead
  return { name, picked: true, files: files.map(f => ({ path: f.webkitRelativePath.slice(name.length + 1), size: f.size, file: async () => f })).sort((a, b) => a.path < b.path ? -1 : 1) };
}

// The same as folders that can be walked through, for the game finder.
// Discovery must distinguish sibling games even when the Vita would fold their names.
function addDir(tree, entry) {
  (tree.children ||= new Map()).set(entry.name, entry);
  tree.dirs.set(entry.name.toLowerCase(), entry);
}
export function pickedTree({ name, files, picked }) {
  const root = { name, picked, files: new Map(), dirs: new Map(), list: files };
  for (const f of files) {
    const parts = f.path.split('/');
    let d = root;
    parts.slice(0, -1).forEach((p, i) => {
      const at = parts.slice(0, i + 1).join('/').length + 1;
      if (!d.children?.has(p)) { const n = { name: p, picked, files: new Map(), dirs: new Map(), list: [] }; addDir(d, { name: p, open: async () => n, n }); }
      d = d.children.get(p).n;
      d.list.push({ ...f, path: f.path.slice(at) });
    });
    d.files.set(parts.at(-1).toLowerCase(), f);
  }
  return root;
}
export async function folderTree(handle) {
  const t = { name: handle.name, handle, files: new Map(), dirs: new Map() };
  for await (const h of handle.values()) {
    if (h.kind === 'directory') addDir(t, { name: h.name, open: () => folderTree(h) });
    else t.files.set(h.name.toLowerCase(), { file: () => h.getFile() });
  }
  return t;
}

// ---- writing ----
export const PARENT = 'HardRPG packed', MARK = 'NOT FINISHED.txt';
const missing = e => { if (e.name === 'NotFoundError') return null; throw e; };

const notice = 'HardRPG Game Packer is still writing this copy, or it was interrupted. Do not use it.';

// Never replace an existing folder, including an interrupted job. The lock covers
// discovery and reservation across tabs. The marker identifies this job at cleanup.
export class FolderSink {
  // What <chosen>/HardRPG packed/<name> is now: null, 'unfinished', 'packed', or 'other' for anything not made here.
  static async look(chosen, name) {
    const parent = await chosen.getDirectoryHandle(PARENT).catch(missing), old = await parent?.getDirectoryHandle(name).catch(missing);
    if (!old) return null;
    const marker = await old.getFileHandle(MARK).catch(missing);
    if (marker && (await (await marker.getFile()).slice(0, 256).text()).startsWith(notice)) return 'unfinished';
    return 'existing';
  }
  static async within(source, chosen) { return !!source && ((await source.isSameEntry(chosen)) || !!(await source.resolve(chosen))); }
  static async open(chosen, name, sources, keepBoth = false, reserved = new Set()) {
    for (const src of [sources].flat()) if (await FolderSink.within(src, chosen)) throw new Error('inside the game');
    if (!navigator.locks) throw new Error('Folder locking is unavailable. Use ZIP output.');
    return navigator.locks.request('hardrpg-create-folder', async () => {
      const s = new FolderSink();
      s.chosen = chosen;
      s.name = name;
      for (let n = 2; reserved.has(s.name.toLowerCase()) || await FolderSink.look(chosen, s.name); ++n) {
        if (!keepBoth) throw new Error('the folder exists');
        s.name = name + ' ' + n;
      }
      s.parentWasThere = !!await chosen.getDirectoryHandle(PARENT).catch(missing);
      s.parent = await chosen.getDirectoryHandle(PARENT, { create: true });
      s.root = await s.parent.getDirectoryHandle(s.name, { create: true });
      for await (const entry of s.root.keys()) throw new Error('the folder exists');
      s.dirs = new Map([['', s.root]]);
      s.writers = new Set();
      s.created = new Set();
      s.token = notice + '\r\n' + crypto.randomUUID();
      try {
        const f = await s.create(MARK);
        await f.write(bytesOf(s.token));
        await f.close();
      } catch (e) {
        for (const w of s.writers) await w.abort().catch(() => {});
        await s.root.removeEntry(MARK).catch(() => {});
        await s.parent.removeEntry(s.name).catch(() => {});
        throw e;
      }
      return s;
    });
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
    const file = await this.handle(path, true);
    this.created.add(path);
    const out = await ask(file, 'createWritable'), writers = this.writers;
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
  async finish(signal) {
    signal?.throwIfAborted();
    await this.root.removeEntry(MARK);
  }
  // After an error or Cancel: takes away what was written, which is this copy only.
  async remove() {
    for (const w of this.writers || []) await w.abort().catch(() => {});
    const current = await this.parent.getDirectoryHandle(this.name);
    if (!await current.isSameEntry(this.root) || await (await this.get(MARK)).text() !== this.token)
      throw new Error('The output folder changed.');
    // A user may have put a save or another game here while we were writing.
    // Remove only paths this job created and let non-empty directories survive.
    const remove = async path => {
      const i = path.lastIndexOf('/');
      const parent = await this.dirs.get(i < 0 ? '' : path.slice(0, i));
      await parent.removeEntry(path.slice(i + 1)).catch(missing);
    };
    for (const path of this.created) if (path !== MARK) await remove(path);
    for (const path of [...this.dirs.keys()].sort((a, b) => b.length - a.length)) if (path) await remove(path);
    await remove(MARK);
    await this.parent.removeEntry(this.name);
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
  async finish(signal, progress = () => {}, pool) {
    const total = [...this.files.values()].reduce((n, b) => n + b.size, 0);
    let done = 0;
    const update = () => {
      signal?.throwIfAborted();
      progress({ phase: 'zip', part: done / (total || 1), files: done, of: total });
    };
    update();
    const out = [], central = [], now = new Date();
    const date = [(now.getHours() << 11) | (now.getMinutes() << 5) | (now.getSeconds() >> 1), ((now.getFullYear() - 1980) << 9) | ((now.getMonth() + 1) << 5) | now.getDate()];
    const short = (...v) => { const b = new Uint8Array(v.length * 2), d = new DataView(b.buffer); v.forEach((n, i) => d.setUint16(i * 2, n, true)); return b; };
    // Past 4 GB or 65535 files the ZIP64 fields take over; smaller copies stay plain ZIPs.
    const MAX = this.max || 0xffffffff, long = n => words(n % 2 ** 32, Math.floor(n / 2 ** 32));
    let at = 0, size = 0;
    for (const [path, blob] of this.files) {
      if (central.length && !(central.length % 2048)) await new Promise(resolve => setTimeout(resolve, 0));
      signal?.throwIfAborted();
      let crc = 0xffffffff;
      for (let i = 0; i < blob.size; i += 4 << 20) {
        await pool?.checkpoint?.();
        const bytes = new Uint8Array(await blob.slice(i, i + (4 << 20)).arrayBuffer());
        crc = crc32(bytes, crc);
        done += bytes.length;
        update();
      }
      const name = bytesOf(this.name + '/' + path);
      if (name.length > 65535) throw new Error(path + ' is too long for ZIP.');
      // ZIP64 extra fields follow the order of the saturated fields. Only the
      // central header includes an offset, and either header can have sizes.
      const large = blob.size >= MAX, far = at >= MAX, version = large || far ? 45 : 20;
      const length = large ? 0xffffffff : blob.size;
      const data = large ? [long(blob.size), long(blob.size)] : [];
      const extra = values => values.length ? join([short(1, 8 * values.length), ...values]) : new Uint8Array();
      const local = extra(data), directory = extra(far ? [...data, long(at)] : data);
      const common = join([short(version, 0x800, 0, ...date), words((crc ^ 0xffffffff) >>> 0, length, length), short(name.length)]);
      const c = join([words(0x02014b50), short(version), common, short(directory.length, 0, 0, 0),
        words(0, far ? 0xffffffff : at), name, directory]);
      out.push(words(0x04034b50), common, short(local.length), name, local, blob);
      at += 30 + name.length + local.length + blob.size;
      central.push(c); size += c.length;
    }
    const n = central.length, big = at >= MAX || size >= MAX || n >= 0xffff;
    const end64 = big ? [words(0x06064b50), long(44), short(45, 45), words(0, 0), long(n), long(n), long(size), long(at), words(0x07064b50, 0), long(at + size), words(1)] : [];
    signal?.throwIfAborted();
    this.zip = new Blob([...out, ...central, ...end64, words(0x06054b50), short(0, 0, Math.min(n, 0xffff), Math.min(n, 0xffff)), words(size >= MAX ? 0xffffffff : size, big ? 0xffffffff : at), short(0)], { type: 'application/zip' });
  }
  async remove() { this.files.clear(); await Promise.all(this.kept.splice(0).map(f => f.remove().catch(() => {}))); }
}
