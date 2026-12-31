// The files a game is made of: MV/MZ encryption, RGSS archives, and HardRPG's container
// for small files (backends/mvmz/runtime/src/hpak.h). The same rules as tools/packer/hrpack.py.
// Copyright (C) 2026 Asukate - GNU General Public License v3.
export const VOLUME = 2 ** 31, CHUNK = 128 << 10, TABLE = 0x184D2A5E;
const text = new TextEncoder(), utf8 = new TextDecoder();
export const bytesOf = s => text.encode(s);

export function join(parts) {
  const out = new Uint8Array(parts.reduce((n, p) => n + p.length, 0));
  let at = 0;
  for (const p of parts) { out.set(p, at); at += p.length; }
  return out;
}
// Asks something of a file or folder handle. Chromium never answers when nothing else holds the handle and it is
// cleaned up before the answer, so it is held until then.
const asked = new Set();
export async function ask(handle, what, ...more) {
  const h = await handle, call = { h };
  asked.add(call);
  try { return await h[what](...more); } finally { asked.delete(call); }
}
export function words(...v) {
  const b = new Uint8Array(v.length * 4), d = new DataView(b.buffer);
  v.forEach((n, i) => d.setUint32(i * 4, n, true));
  return b;
}
export async function sha(data) {
  return Array.from(new Uint8Array(await crypto.subtle.digest('SHA-256', data)), b => b.toString(16).padStart(2, '0')).join('');
}
// Names in the order of their UTF-8 bytes.
export function byName(a, b) {
  const x = bytesOf(a), y = bytesOf(b), n = Math.min(x.length, y.length);
  for (let i = 0; i < n; ++i) if (x[i] !== y[i]) return x[i] - y[i];
  return x.length - y.length;
}

// ---- MV/MZ: only ever with the key the game ships ----
const starts = (d, s) => { for (let i = 0; i < s.length; ++i) if (d[i] !== s.charCodeAt(i)) return false; return true; };
export const isEncrypted = d => starts(d, 'RPGMV');
export function mvOpen(data, key) {
  if (!isEncrypted(data) || data.length < 32 || !key) return [data, null];
  const inner = data.slice(16);
  for (let i = 0; i < 16; ++i) inner[i] ^= key[i];
  return [inner, data.slice(0, 16)];
}
export function mvClose(data, header, key) {
  if (!header) return data;
  const out = join([header, data]);
  for (let i = 0; i < 16; ++i) out[16 + i] ^= key[i];
  return out;
}

// ---- RGSS archives ----
export function rgssCrypt(data, key) {   // in place
  const whole = data.length >> 2, d = new DataView(data.buffer, data.byteOffset, data.length);
  let k = key >>> 0;
  if (data.byteOffset % 4 === 0) {
    const w = new Uint32Array(data.buffer, data.byteOffset, whole);
    for (let i = 0; i < whole; ++i) { w[i] ^= k; k = (Math.imul(k, 7) + 3) >>> 0; }
  } else {
    for (let i = 0; i < whole; ++i) { d.setUint32(i * 4, d.getUint32(i * 4, true) ^ k, true); k = (Math.imul(k, 7) + 3) >>> 0; }
  }
  for (let i = whole * 4; i < data.length; ++i) data[i] ^= k >>> (8 * (i & 3));
  return data;
}
const step = k => (Math.imul(k, 7) + 3) >>> 0;

class Reader {
  constructor(blob, ahead = 65536) { this.blob = blob; this.ahead = ahead; this.at = 0; this.buf = new Uint8Array(0); }
  async get(pos, n) {
    if (pos < this.at || pos + n > this.at + this.buf.length) {
      this.at = pos;
      this.buf = new Uint8Array(await this.blob.slice(pos, pos + Math.max(n, this.ahead)).arrayBuffer());
      if (this.buf.length < n) throw new Error('damaged archive');
    }
    return this.buf.slice(pos - this.at, pos - this.at + n);
  }
  async u32(pos, count = 1) {
    const d = new DataView((await this.get(pos, 4 * count)).buffer);
    return Array.from({ length: count }, (_, i) => d.getUint32(i * 4, true));
  }
}
// {version, members: [{raw, name, offset, size, key}]}
export async function rgssMembers(blob, ahead) {
  const r = new Reader(blob, ahead), head = await r.get(0, 8), out = [];
  if (!starts(head, 'RGSSAD\0') || (head[7] !== 1 && head[7] !== 3)) throw new Error('not an RGSS archive');
  const add = (raw, offset, size, key) => {
    if (offset + size > blob.size) throw new Error('damaged archive');
    out.push({ raw, name: utf8.decode(raw).replaceAll('\\', '/'), offset, size, key });
  };
  if (head[7] === 3) {
    const k = (Math.imul((await r.u32(8))[0], 9) + 3) >>> 0;
    for (let at = 12; ;) {
      const [off, n, key, len] = (await r.u32(at, 4)).map(x => (x ^ k) >>> 0);
      if (!off) break;
      if (len > 4096) throw new Error('damaged archive');
      const raw = await r.get(at + 16, len);
      for (let i = 0; i < len; ++i) raw[i] ^= k >>> (8 * (i & 3));
      add(raw, off, n, key);
      at += 16 + len;
    }
  } else {
    let k = 0xDEADCAFE;
    for (let at = 8; at + 8 < blob.size;) {
      const len = ((await r.u32(at))[0] ^ k) >>> 0; k = step(k);
      if (len > 4096) throw new Error('damaged archive');
      const raw = await r.get(at + 4, len);
      for (let i = 0; i < len; ++i) { raw[i] ^= k; k = step(k); }
      const n = ((await r.u32(at + 4 + len))[0] ^ k) >>> 0; k = step(k);
      add(raw, at + 8 + len, n, k);
      at += 8 + len + n;
    }
  }
  return { version: head[7], members: out };
}
// Writes the members in order. Version 3 stores equal contents once.
export class RgssWriter {
  constructor(file, version, members) { Object.assign(this, { file, version, members, i: 0, seen: new Map(), rows: [], k: 0xDEADCAFE }); }
  async start() {
    if (this.version === 1) return this.file.write(bytesOf('RGSSAD\0\x01'));
    this.seed = 0x48525047;
    this.at = 12 + this.members.reduce((n, m) => n + 16 + m.raw.length, 0) + 16;
    await this.file.write(new Uint8Array(this.at));
  }
  async add(data, digest) {
    const raw = this.members[this.i++].raw;
    if (this.version === 1) {
      let k = this.k;
      const a = words(raw.length ^ k), name = raw.slice(); k = step(k);
      for (let i = 0; i < name.length; ++i) { name[i] ^= k; k = step(k); }
      const b = words(data.length ^ k); k = step(k);
      this.k = k;
      return this.file.write(join([a, name, b, rgssCrypt(data.slice(), k)]));
    }
    if (!this.seen.has(digest)) {
      const key = (0x1234567 + Math.imul(this.seen.size, 0x9E3779B1)) >>> 0;
      this.seen.set(digest, [this.at, data.length, key]);
      this.at += data.length;
      if (this.at >= 2 ** 32) throw new Error('the archive would pass 4 GB');
      await this.file.write(rgssCrypt(data.slice(), key));
    }
    this.rows.push([raw, ...this.seen.get(digest)]);
  }
  async finish() {
    if (this.version === 1) return;
    const k = (Math.imul(this.seed, 9) + 3) >>> 0, parts = [bytesOf('RGSSAD\0\x03'), words(this.seed)];
    for (const [raw, off, n, key] of this.rows)
      parts.push(words(off ^ k, n ^ k, key ^ k, raw.length ^ k), raw.map((c, i) => c ^ (k >>> (8 * (i & 3)))));
    parts.push(words(k, k, k, k));
    await this.file.writeAt(0, join(parts));
  }
}

// ---- the container ----
export function fnv(path) {
  let h = 1469598103934665603n;
  for (const c of bytesOf(path)) h = ((h ^ BigInt(c >= 65 && c <= 90 ? c + 32 : c)) * 1099511628211n) & 0xffffffffffffffffn;
  return h;
}
// How one file lies in the container: data above 128 KB in pieces behind a table of their sizes.
export function containerBody(data, isPicture, zstd) {
  if (data.length <= 64 || starts(data, 'HPIC') || isPicture) return data;
  const parts = [];
  for (let i = 0; i < data.length; i += CHUNK) parts.push(zstd(data.subarray(i, i + CHUNK)));
  if (parts.length > 1) parts.unshift(words(TABLE, 4 * parts.length, ...parts.map(p => p.length)));
  const n = parts.reduce((s, p) => s + p.length, 0);
  return n * 10 < data.length * 9 ? join(parts) : data;
}
export function containerOpen(data, raw, unzstd) {
  if (data.length === raw) return data;
  const n = Math.ceil(raw / CHUNK);
  if (n === 1) return unzstd(data, raw);
  const d = new DataView(data.buffer, data.byteOffset, data.length), out = [];
  if (d.getUint32(0, true) !== TABLE || d.getUint32(4, true) !== 4 * n) throw new Error('damaged container');
  let at = 8 + 4 * n;
  for (let i = 0; i < n; ++i) {
    const s = d.getUint32(8 + 4 * i, true);
    out.push(unzstd(data.subarray(at, at + s), Math.min(CHUNK, raw - i * CHUNK)));
    at += s;
  }
  if (at !== data.length) throw new Error('damaged container');
  return join(out);
}
export class ContainerWriter {
  constructor(create) { Object.assign(this, { create, seen: new Map(), rows: new Map(), dirs: new Map([['', new Set()]]), at: 0, volume: -1, inVolume: 0 }); }
  // Writes a piece to the volumes; the block it begins at.
  async append(body) {
    const v = n => Math.floor(n / VOLUME);
    if (v(this.at) !== v(this.at + body.length)) this.at = (v(this.at) + 1) * VOLUME;
    if (v(this.at) !== this.volume) {
      if (this.out) await this.out.close();
      this.volume = v(this.at);
      this.inVolume = 0;
      this.out = await this.create('hardrpg.p' + String(this.volume).padStart(2, '0'));
    }
    const gap = this.at % VOLUME - this.inVolume, block = this.at / 16;
    if (gap) await this.out.write(new Uint8Array(gap));
    await this.out.write(body);
    this.inVolume += gap + body.length;
    this.at = Math.ceil((this.at + body.length) / 16) * 16;
    return block;
  }
  // before: the size the file had in the game
  async add(path, digest, body, raw, before = raw) {
    if (!this.seen.has(digest)) {
      if (body.length >= VOLUME) throw new Error(`${path}: too large`);
      this.seen.set(digest, [await this.append(body), body.length, raw]);
    }
    const h = fnv(path);
    if (this.rows.has(h)) throw new Error(`${path}: two files with the same name`);
    this.rows.set(h, [...this.seen.get(digest), before]);
    const parts = path.split('/');
    parts.forEach((p, i) => {
      const d = parts.slice(0, i).join('/');
      if (!this.dirs.has(d)) this.dirs.set(d, new Set());
      this.dirs.get(d).add(p);
    });
  }
  // Closes the last volume and returns the index, hardrpg.pak. It is written last: without it a copy is no game.
  // loose: [path, size now, size before] of converted files next to the container. Some games compare the sizes of
  // their files, so the container notes what they were (hpak.h).
  async finish(loose = []) {
    const names = [], table = [], order = (a, b) => a[0] < b[0] ? -1 : a[0] > b[0] ? 1 : 0;
    const halves = h => [Number(h & 0xffffffffn), Number(h >> 32n)], others = loose.filter(l => l[1] !== l[2]).map(([p, ...r]) => [fnv(p), ...r]).sort(order);
    const sizesAt = await this.append(join([bytesOf('HPSZ0001'), words(this.rows.size, others.length), words(...[...this.rows].sort(order).map(([, r]) => r[3])),
      ...others.map(([h, ...r]) => words(...halves(h), ...r))]));
    await this.out.close();
    let at = 0;
    for (const d of [...this.dirs.keys()].sort(byName)) {
      const blob = bytesOf([...this.dirs.get(d)].sort(byName).map(n => n + '\0').join(''));
      table.push([fnv(d), at, blob.length]);
      names.push(blob);
      at += blob.length;
    }
    if (new Set(table.map(t => t[0])).size !== table.length) throw new Error('two folders with the same name');
    const hash = h => words(Number(h & 0xffffffffn), Number(h >> 32n));
    return join([bytesOf('HPAK0001'), words(this.rows.size, table.length, at, sizesAt),
      ...[...this.rows].sort(order).flatMap(([h, r]) => [hash(h), words(...r.slice(0, 3))]),
      ...table.sort(order).flatMap(([h, ...r]) => [hash(h), words(...r)]), ...names]);
  }
}
// {hash: [block, size, raw size]} of a finished container
export async function containerIndex(blob) {
  const d = new DataView(await blob.arrayBuffer()), n = d.getUint32(8, true), out = new Map();
  if (!starts(new Uint8Array(d.buffer), 'HPAK0001')) throw new Error('damaged container');
  for (let i = 0; i < n; ++i) out.set(d.getBigUint64(24 + 20 * i, true), [8, 12, 16].map(o => d.getUint32(24 + 20 * i + o, true)));
  return out;
}
