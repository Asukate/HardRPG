// Where a copy is kept until it is saved as a ZIP: in the browser's own storage on the disk, or in memory when there is none.
// Copyright (C) 2026 Asukate - GNU General Public License v3.
import { ask } from './formats.js';

const FOLDER = 'packing';

export class Store {
  // most: bytes a game may have when everything has to stay in memory; onDisk: the same when there is a disk
  static async open(most, onDisk = Infinity) {
    const s = Object.assign(new Store(), { disk: false, limit: most, id: 0, waiting: new Map() });
    try {
      const root = await (await navigator.storage.getDirectory()).getDirectoryHandle(FOLDER, { create: true }), name = crypto.randomUUID();
      // What an earlier visit left behind goes away, unless another tab is still using it.
      await new Promise((ok, bad) => { navigator.locks.request(FOLDER + name, () => { ok(); return new Promise(() => {}); }).catch(bad); });
      for await (const old of root.keys()) if (old !== name)
        await navigator.locks.request(FOLDER + old, { ifAvailable: true }, lock => lock && root.removeEntry(old, { recursive: true })).catch(() => {});
      s.dir = await root.getDirectoryHandle(name, { create: true });
      s.worker = new Worker(new URL('store-worker.js', import.meta.url), { type: 'module' });
      s.worker.onmessage = ({ data }) => { const [ok, bad] = s.waiting.get(data.id); s.waiting.delete(data.id); data.error ? bad(Object.assign(new Error(data.error.message), { name: data.error.name })) : ok(data.result); };
      s.worker.onerror = e => { for (const [, bad] of s.waiting.values()) bad(new Error(e.message || 'the storage stopped')); s.waiting.clear(); };
      await s.call('start', { dir: s.dir });
      const f = await s.create();
      await f.write(new Uint8Array(1)); await f.close(); await f.remove();
      s.disk = true;
      s.limit = onDisk;
    } catch { s.worker?.terminate(); }   // private windows and old browsers
    return s;
  }
  call(what, more) { return new Promise((ok, bad) => { this.waiting.set(++this.id, [ok, bad]); this.worker.postMessage({ id: this.id, what, ...more }); }); }
  async free() { const e = await navigator.storage.estimate().catch(() => ({})); return this.disk && e.quota ? e.quota - e.usage : Infinity; }
  async create() {
    const n = String(++this.id);
    let at = 0;
    await this.call('open', { n });
    return {
      write: async data => { const position = at; at += data.length; await this.call('write', { n, data, position }); },
      copy: async blob => { const position = at; at += blob.size; await this.call('write', { n, data: blob, position }); },
      writeAt: (position, data) => this.call('write', { n, data, position }),
      close: () => this.call('close', { n }),
      get: async () => ask(this.dir.getFileHandle(n), 'getFile'),
      remove: () => this.call('remove', { n }),
    };
  }
}
