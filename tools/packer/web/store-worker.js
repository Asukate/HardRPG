// Writes the files of store.js. Only a worker may write there in every browser.
// Copyright (C) 2026 Asukate - GNU General Public License v3.
import { ask } from './formats.js';
let dir;
const open = new Map();
const put = (f, data, at) => { if (f.write(data, { at }) !== data.byteLength) throw new DOMException('no room left', 'QuotaExceededError'); };
const jobs = {
  start(m) { dir = m.dir; },
  async open({ n }) { open.set(n, await ask(dir.getFileHandle(n, { create: true }), 'createSyncAccessHandle')); },
  async write({ n, data, position }) {
    const f = open.get(n);
    if (!(data instanceof Blob)) return put(f, data, position);
    for (let i = 0; i < data.size; i += 4 << 20) put(f, new Uint8Array(await data.slice(i, i + (4 << 20)).arrayBuffer()), position + i);
  },
  close({ n }) { const f = open.get(n); try { f.flush(); } finally { f.close(); open.delete(n); } },
  async remove({ n }) { open.get(n)?.close(); open.delete(n); await dir.removeEntry(n); },
};
onmessage = async ({ data }) => {
  try { postMessage({ id: data.id, result: await jobs[data.what](data) }); } catch (e) { postMessage({ id: data.id, error: { name: e.name, message: e.message } }); }
};
