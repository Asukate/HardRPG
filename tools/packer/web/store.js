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
      // Safari 15-16 supports OPFS createSyncAccessHandle but lacks FileSystemDirectoryHandle.keys():
      // guard cleanup so older iPhones keep full OPFS disk storage instead of falling back to 300 MB RAM.
      if (navigator.locks) {
        await new Promise((ok, bad) => { navigator.locks.request(FOLDER + name, () => { ok(); return new Promise(() => {}); }).catch(bad); });
        try {
          if (typeof root.keys === 'function') {
            for await (const old of root.keys()) if (old !== name)
              await navigator.locks.request(FOLDER + old, { ifAvailable: true }, lock => lock && root.removeEntry(old, { recursive: true })).catch(() => {});
          }
        } catch { /* iOS Safari < 17 has no async directory iterator */ }
      }
      s.dir = await root.getDirectoryHandle(name, { create: true });
      s.worker = new Worker(new URL('store-worker.js', import.meta.url), { type: 'module' });
      s.worker.onmessage = ({ data }) => { const [ok, bad] = s.waiting.get(data.id); s.waiting.delete(data.id); data.error ? bad(Object.assign(new Error(data.error.message), { name: data.error.name })) : ok(data.result); };
      s.worker.onerror = s.worker.onmessageerror = e => {
        s.failure = new Error('Browser storage stopped. Try again to restart it. ' + (e.message || ''));
        s.worker.terminate();
        for (const [, bad] of s.waiting.values()) bad(s.failure);
        s.waiting.clear();
      };
      await s.call('start', { dir: s.dir });
      const f = await s.create();
      await f.write(new Uint8Array(1)); await f.close(); await f.remove();
      s.disk = true;
      s.limit = onDisk;
    } catch { s.worker?.terminate(); }   // private windows and old browsers
    return s;
  }
  call(what, more) {
    if (this.failure) return Promise.reject(this.failure);
    return new Promise((ok, bad) => {
      const id = ++this.id;
      this.waiting.set(id, [ok, bad]);
      try { this.worker.postMessage({ id, what, ...more }); }
      catch (e) { this.waiting.delete(id); bad(e); }
    });
  }
  async free() {
    try {
      const { quota, usage } = await navigator.storage.estimate();
      if (this.disk && Number.isFinite(quota - usage)) return Math.max(0, quota - usage);
    } catch { /* no estimate available */ }
    return Infinity;
  }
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
