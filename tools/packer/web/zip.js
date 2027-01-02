// Reads a game out of a ZIP without unpacking the ZIP first: only the file that is needed is read and unpacked.
// Copyright (C) 2026 Asukate - GNU General Public License v3.
import { inflateRawWasm } from './codec.js';
const table = Uint32Array.from({ length: 256 }, (_, n) => { for (let i = 0; i < 8; ++i) n = n & 1 ? (n >>> 1) ^ 0xEDB88320 : n >>> 1; return n; });
// Start with 0xffffffff; the end value has to be turned over (^ 0xffffffff).
export function crc32(data, crc) {
  for (let i = 0; i < data.length; ++i) crc = table[(crc ^ data[i]) & 255] ^ (crc >>> 8);
  return crc >>> 0;
}
const LARGE = 32 << 20, PIECE = 8 << 20, view = async (file, at, size) => new DataView(await file.slice(at, at + size).arrayBuffer());
const big = (d, at) => Number(d.getBigUint64(at, true));
const damaged = why => Object.assign(new Error(`The ZIP is damaged or was not downloaded completely${why ? ': ' + why : ''}.`), { name: 'ZipError' });
const cannot = why => Object.assign(new Error(why), { name: 'ZipError' });

function names(utf8) {
  const strict = [new TextDecoder('utf-8', { fatal: true })], loose = new TextDecoder('windows-1252');
  if (!utf8) try { strict.push(new TextDecoder('shift_jis', { fatal: true })); } catch { /* limited browser */ }
  return raw => { for (const d of strict) try { return d.decode(raw); } catch { /* the next one */ } return loose.decode(raw); };
}
const marked = names(true), unmarked = names(false);

let inflate;
function canInflate() {
  if (inflate === undefined) {
    try { new DecompressionStream('deflate-raw'); inflate = true; } catch { inflate = false; }
  }
  return inflate;
}
async function directory(file) {
  const tail = Math.min(file.size, 65557), d = await view(file, file.size - tail, tail);
  let i = tail - 22;
  while (i >= 0 && !(d.getUint32(i, true) === 0x06054b50 && d.getUint16(i + 20, true) <= tail - i - 22)) --i;
  if (i < 0) throw damaged();
  let count = d.getUint16(i + 10, true), size = d.getUint32(i + 12, true), at = d.getUint32(i + 16, true);
  if (i >= 20 && d.getUint32(i - 20, true) === 0x07064b50) {   // ZIP64
    const e = await view(file, big(d, i - 12), 56);
    if (e.byteLength < 56 || e.getUint32(0, true) !== 0x06064b50) throw damaged();
    count = big(e, 32); size = big(e, 40); at = big(e, 48);
  }
  if (!Number.isSafeInteger(at + size) || at + size > file.size || count > size / 46) throw damaged();
  return { count, d: await view(file, at, size) };
}

// The files of a ZIP in the form readPicked gives them. A large packed file has stream() as well, so that it never has to be in memory.
export async function readZip(file, signal) {
  signal?.throwIfAborted();
  const start = await view(file, 0, 4);
  if (start.byteLength < 4 || start.getUint16(0, true) !== 0x4b50) throw cannot('This is not a ZIP. RAR and 7z files have to be unpacked first.');
  const { count, d } = await directory(file), files = [], seen = new Set();
  for (let i = 0, at = 0; i < count; ++i) {
    if (signal && !(i % 2048)) {
      if (i) await new Promise(resolve => setTimeout(resolve, 0));
      signal.throwIfAborted();
    }
    if (at + 46 > d.byteLength || d.getUint32(at, true) !== 0x02014b50) throw damaged();
    const flags = d.getUint16(at + 8, true), method = d.getUint16(at + 10, true), crc = d.getUint32(at + 16, true), clock = d.getUint16(at + 12, true), day = d.getUint16(at + 14, true);
    let packed = d.getUint32(at + 20, true), size = d.getUint32(at + 24, true), offset = d.getUint32(at + 42, true);
    const n = d.getUint16(at + 28, true), extra = d.getUint16(at + 30, true), next = at + 46 + n + extra + d.getUint16(at + 32, true);
    if (next > d.byteLength) throw damaged();
    const path = (flags & 0x800 ? marked : unmarked)(new Uint8Array(d.buffer, at + 46, n)).replaceAll('\\', '/');
    for (let e = at + 46 + n, end = e + extra; e + 4 <= end; e += 4 + d.getUint16(e + 2, true)) if (d.getUint16(e, true) === 1) {
      let p = e + 4;
      if (size === 0xffffffff) { size = big(d, p); p += 8; }
      if (packed === 0xffffffff) { packed = big(d, p); p += 8; }
      if (offset === 0xffffffff) offset = big(d, p);
    }
    at = next;
    if (path.endsWith('/') || path.startsWith('__MACOSX/')) continue;
    if (seen.has(path)) throw cannot('Duplicate ZIP entry ' + path + '. Rebuild the ZIP from a single clean copy.');
    if (method === 8 && !canInflate() && size > LARGE)
      throw cannot('This browser cannot stream huge compressed ZIP files. Update Safari/iOS or pack this game on a computer.');
    if (path.includes('\0') || path.startsWith('/') || path.split('/').some(p => p === '..' || p === '.' || !p)) throw cannot(`The ZIP has a file with a name that cannot be used: ${path}`);
    if (flags & 1) throw cannot('This ZIP has a password. Unpack it first, then make a ZIP without one.');
    if (method && method !== 8) throw cannot('This ZIP was packed in a way browsers cannot read. Unpack it first, then make a normal ZIP.');
    if (!Number.isSafeInteger(offset + packed) || offset + packed > file.size || !Number.isSafeInteger(size)) throw damaged(path);
    seen.add(path);
    let good = false, from = 0;   // each file is checked once: broken downloads are common
    const begins = h => {
      if (h.byteLength < 30 || h.getUint32(0, true) !== 0x04034b50) throw damaged(path);
      return 30 + h.getUint16(26, true) + h.getUint16(28, true);
    };
    const part = async () => {
      from ||= offset + begins(await view(file, offset, 30));
      return file.slice(from, from + packed);
    };
    // A small file comes with its header in one read: on a phone every read is slow, however small.
    const whole = async () => {
      const guess = 30 + n + extra + 64, d = await view(file, offset, guess + packed), at = begins(d);
      from = offset + at;
      return at + packed <= d.byteLength ? new Uint8Array(d.buffer, at, packed) : new Uint8Array(await file.slice(from, from + packed).arrayBuffer());
    };
    const pieces = async function* (blob) {
      for (let i = 0; i < blob.size; i += PIECE) yield new Uint8Array(await blob.slice(i, i + PIECE).arrayBuffer());
    };
    const check = async function* () {
      let c = 0xffffffff, sum = 0;
      if (!method) {
        const blob = await part();
        for await (const p of pieces(blob)) { sum += p.length; if (!good) c = crc32(p, c); yield p; }
        if (sum !== size || (!good && (c ^ 0xffffffff) >>> 0 !== crc)) throw damaged(path);
        good = true;
        return;
      }
      if (!canInflate()) {
        const raw = packed <= LARGE ? await whole() : new Uint8Array(await (await part()).arrayBuffer());
        let out;
        try { out = await inflateRawWasm(raw, size); } catch (e) { throw cannot(e.message); }
        if (!out || out.length !== size || (!good && (crc32(out, 0xffffffff) ^ 0xffffffff) >>> 0 !== crc)) throw damaged(path);
        good = true;
        yield out;
        return;
      }
      const blob = packed <= LARGE ? new Blob([await whole()]) : await part();
      const r = blob.stream().pipeThrough(new DecompressionStream('deflate-raw')).getReader();
      for (;;) {
        const { value, done } = await r.read().catch(() => { throw damaged(path); });
        if (done) break;
        sum += value.length;
        if (sum > size) { r.cancel().catch(() => {}); throw damaged(path); }
        if (!good) c = crc32(value, c);
        yield value;
      }
      if (sum !== size || (!good && (c ^ 0xffffffff) >>> 0 !== crc)) throw damaged(path);
      good = true;
    };
    const f = { path, size, date: day * 65536 + clock, file: async () => {
      if (!method && good) return part();
      if (!method && packed <= LARGE) {
        const d = await whole();
        if (d.length !== size || (crc32(d, 0xffffffff) ^ 0xffffffff) >>> 0 !== crc) throw damaged(path);
        good = true;
        return new Blob([d]);
      }
      const parts = [];
      for await (const p of check()) if (method) parts.push(p);
      return method ? new Blob(parts) : part();
    } };
    if (method && size > LARGE) f.stream = check;
    if (!method) f.unchecked = part;   // to look around in a large file; file() has to follow before it is used
    f.lies = { file, at: offset, packed, method, begins, skip: 30 + n + extra + 64 };
    files.push(f);
  }
  if (!files.length) throw cannot('This ZIP is empty.');
  return { name: (file.name || 'Game').replace(/\.zip$/i, '').trim() || 'Game', files: files.sort((a, b) => a.path < b.path ? -1 : 1) };
}

// The first bytes of many files, not checked. Files that lie close together in a ZIP share a read. use(f, bytes) comes in any order.
const GAP = 256 << 10, SPAN = 4 << 20, FIRST = 4096;
export async function heads(files, size, use, count = 6) {
  const jobs = [];
  let g = null;
  for (const f of [...files].sort((a, b) => (a.lies?.at ?? 0) - (b.lies?.at ?? 0))) {
    if (!f.lies) { jobs.push([f]); continue; }
    const end = f.lies.at + f.lies.skip + Math.min(f.lies.packed, FIRST);
    if (g && g[0].lies.file === f.lies.file && f.lies.at - g.end <= GAP && end - g[0].lies.at <= SPAN) { g.push(f); g.end = Math.max(g.end, end); } else { jobs.push(g = [f]); g.end = end; }
  }
  const plain = async f => new Uint8Array(await (await f.file()).slice(0, size).arrayBuffer());
  const one = async (f, d, base) => {
    const { at, begins, packed, method } = f.lies, all = Math.min(packed, FIRST), h = at - base;
    if (h + 30 > d.length) return plain(f);
    const from = h + begins(new DataView(d.buffer, h, 30)), raw = d.subarray(from, from + all);
    if (raw.length < all) return plain(f);   // a longer header than the list of files says
    if (!method) return raw.slice(0, size);
    if (!canInflate()) return plain(f);
    const s = new DecompressionStream('deflate-raw'), w = s.writable.getWriter(), r = s.readable.getReader(), out = [];
    w.write(raw).then(() => w.close()).catch(() => {});
    let have = 0;
    try {
      while (have < Math.min(size, f.size)) { const { value, done } = await r.read(); if (done) break; out.push(value); have += value.length; }
    } catch { return plain(f); }   // says what is wrong with it
    r.cancel().catch(() => {});
    return new Uint8Array(await new Blob(out).slice(0, size).arrayBuffer());
  };
  let i = 0;
  await Promise.all(Array.from({ length: count }, async () => {
    while (i < jobs.length) {
      const j = jobs[i++];
      if (!j[0].lies) { use(j[0], await plain(j[0])); continue; }
      const base = j[0].lies.at, d = new Uint8Array(await j[0].lies.file.slice(base, j.end).arrayBuffer());
      for (const f of j) use(f, await one(f, d, base));
    }
  }));
}
