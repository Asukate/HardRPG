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
export function words(...v) { return wordArray(v); }
function wordArray(v) {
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
export function mvKeyMatches(sample, key) {
  if (!isEncrypted(sample) || sample.length < 32 || !key || key.length !== 16) return false;
  const d = sample.slice(16, 32);
  for (let i = 0; i < 16; ++i) d[i] ^= key[i];
  return (d[0] === 0x89 && d[1] === 0x50 && d[2] === 0x4e && d[3] === 0x47 && d[4] === 0x0d && d[5] === 0x0a && d[6] === 0x1a && d[7] === 0x0a) ||
    (d[0] === 0xff && d[1] === 0xd8 && d[2] === 0xff) ||
    (starts(d, 'RIFF') && starts(d.subarray(8), 'WEBP')) ||
    starts(d, 'OggS') || starts(d, 'ID3') || starts(d.subarray(4), 'ftyp');
}

// ---- EasyRPG: lossless 8-bit/4-bit paletted BMP -> 8-bit indexed PNG (preserving palette index 0) ----
const CRC_TABLE = (() => {
  const t = new Uint32Array(256);
  for (let i = 0; i < 256; ++i) {
    let c = i;
    for (let k = 0; k < 8; ++k) c = (c & 1) ? (0xedb88320 ^ (c >>> 1)) : (c >>> 1);
    t[i] = c >>> 0;
  }
  return t;
})();
export function crc32(data) {
  let c = 0xffffffff;
  for (let i = 0; i < data.length; ++i) c = CRC_TABLE[(c ^ data[i]) & 255] ^ (c >>> 8);
  return (c ^ 0xffffffff) >>> 0;
}
function pngChunk(tag, body) {
  const out = new Uint8Array(12 + body.length), dv = new DataView(out.buffer);
  dv.setUint32(0, body.length, false);
  for (let i = 0; i < 4; ++i) out[4 + i] = tag.charCodeAt(i);
  out.set(body, 8);
  dv.setUint32(8 + body.length, crc32(out.subarray(4, 8 + body.length)), false);
  return out;
}
export async function bmpToIndexedPng(data) {
  if (typeof CompressionStream === 'undefined' || data.length < 54 || data[0] !== 0x42 || data[1] !== 0x4d) return null;
  const dv = new DataView(data.buffer, data.byteOffset, data.byteLength);
  const pixelOff = dv.getUint32(10, true), dibSize = dv.getUint32(14, true);
  if (dibSize < 40 || 14 + dibSize > data.length) return null;
  const w = dv.getInt32(18, true), hRaw = dv.getInt32(22, true);
  const planes = dv.getUint16(26, true), bpp = dv.getUint16(28, true), comp = dv.getUint32(30, true);
  const colorsUsed = dv.getUint32(46, true);
  if (w <= 0 || hRaw === 0 || planes !== 1 || (bpp !== 4 && bpp !== 8) || comp !== 0) return null;
  const topDown = hRaw < 0, h = Math.abs(hRaw);
  if (w > 16384 || h > 16384) return null;
  const ncolors = (colorsUsed > 0 && colorsUsed <= (1 << bpp)) ? colorsUsed : (1 << bpp);
  const palOff = 14 + dibSize;
  if (palOff + ncolors * 4 > data.length) return null;
  const plte = new Uint8Array(ncolors * 3);
  for (let i = 0; i < ncolors; ++i) {
    plte[i * 3] = data[palOff + i * 4 + 2];
    plte[i * 3 + 1] = data[palOff + i * 4 + 1];
    plte[i * 3 + 2] = data[palOff + i * 4];
  }
  const stride = Math.floor((w * bpp + 31) / 32) * 4;
  if (pixelOff + stride * h > data.length) return null;
  const scan = new Uint8Array(h * (w + 1));
  for (let y = 0; y < h; ++y) {
    const sy = topDown ? y : (h - 1 - y), ro = pixelOff + sy * stride, dst = y * (w + 1);
    scan[dst] = 0;
    if (bpp === 8) scan.set(data.subarray(ro, ro + w), dst + 1);
    else for (let x = 0; x < w; ++x) {
      const b = data[ro + (x >> 1)];
      scan[dst + 1 + x] = (x & 1) === 0 ? (b >> 4) : (b & 15);
    }
  }
  const cs = new CompressionStream('deflate'), wr = cs.writable.getWriter();
  wr.write(scan); wr.close();
  const idat = new Uint8Array(await new Response(cs.readable).arrayBuffer());
  const ihdr = new Uint8Array(13), idv = new DataView(ihdr.buffer);
  idv.setUint32(0, w, false); idv.setUint32(4, h, false); ihdr[8] = 8; ihdr[9] = 3;
  const out = join([new Uint8Array([0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a]),
    pngChunk('IHDR', ihdr), pngChunk('PLTE', plte), pngChunk('IDAT', idat), pngChunk('IEND', new Uint8Array(0))]);
  return out.length < data.length ? out : null;
}

// ---- OpenDT (PC-98 FAT12/FAT16 disk reader, matching src/native_launcher/pc98_fat.h) ----
export const PC98_DISK_EXTS = new Set(['.hdi', '.nhd', '.hdd', '.thd', '.fdi', '.hdm']);
export const PC98_DOS_JUNK = new Set(['io.sys', 'msdos.sys', 'command.com', 'dblspace.bin', 'drvspace.bin',
  'autoexec.bat', 'config.sys', 'himem.sys', 'emm386.exe', 'xmz.sys', 'xmzenv.bat', 'msdos.bak', 'config.bak', 'autoexec.bak']);
export class Pc98Fat {
  static async open(blob) {
    const head = new Uint8Array(await blob.slice(0, Math.min(blob.size, 2 << 20)).arrayBuffer());
    const dv = new DataView(head.buffer, head.byteOffset, head.byteLength);
    for (let at = 0; at + 512 <= head.length; at += 256) {
      const b0 = head[at];
      if (b0 !== 0xeb && b0 !== 0xe9) continue;
      const bps = dv.getUint16(at + 11, true), spc = head[at + 13], res = dv.getUint16(at + 14, true), nfats = head[at + 16];
      const nroot = dv.getUint16(at + 17, true), media = head[at + 21], spf = dv.getUint16(at + 22, true);
      const total = dv.getUint16(at + 19, true) || dv.getUint32(at + 32, true);
      if (![256, 512, 1024, 2048].includes(bps) || !spc || (spc & (spc - 1)) || spc > 64 || !res || res > 64 || !nfats || nfats > 2) continue;
      if (!nroot || nroot > 4096 || (nroot * 32) % bps || !spf || spf > 256 || media < 0xf0) continue;
      const first = res + nfats * spf + (nroot * 32) / bps;
      if (total <= first) continue;
      const fatOff = at + res * bps, fat = new Uint8Array(await blob.slice(fatOff, fatOff + spf * bps).arrayBuffer());
      if (fat.length < spf * bps || fat[0] < 0xf0 || fat[1] !== 0xff) continue;
      const f = new Pc98Fat();
      Object.assign(f, { blob, bps, spc, cbytes: spc * bps, nroot, fat, rootOff: fatOff + nfats * spf * bps,
        dataOff: fatOff + nfats * spf * bps + nroot * 32, clusters: Math.floor((total - first) / spc), fat16: Math.floor((total - first) / spc) >= 4085 });
      return f;
    }
    return null;
  }
  next(c) {
    if (this.fat16) return c * 2 + 1 < this.fat.length ? (this.fat[c * 2] | (this.fat[c * 2 + 1] << 8)) : 0xffff;
    const i = (c * 3) >> 1;
    if (i + 1 >= this.fat.length) return 0xfff;
    const v = this.fat[i] | (this.fat[i + 1] << 8);
    return (c & 1) ? (v >> 4) : (v & 0xfff);
  }
  async readChain(c, limit) {
    const end = this.fat16 ? 0xfff8 : 0xff8, parts = [];
    let got = 0, guard = this.clusters + 2;
    while (c >= 2 && c < end && got < limit && guard-- > 0) {
      if (c >= this.clusters + 2) return null;
      const n = Math.min(this.cbytes, limit - got), off = this.dataOff + (c - 2) * this.cbytes;
      const chunk = new Uint8Array(await this.blob.slice(off, off + n).arrayBuffer());
      if (chunk.length !== n) return null;
      parts.push(chunk); got += n; c = this.next(c);
    }
    if (limit !== 0xffffffff && got !== limit) return null;
    return join(parts);
  }
  static part(e, off, len) {
    let s = '';
    for (let i = 0; i < len; ++i) {
      let c = e[off + i];
      if (i === 0 && c === 0x05) c = 0xe5;
      if (c >= 0x21 && c < 0x7f && ![0x25, 0x2f, 0x5c, 0x3a].includes(c)) s += String.fromCharCode(c);
      else if (c !== 0x20) s += '%' + c.toString(16).toUpperCase().padStart(2, '0');
      else s += ' ';
    }
    return s.replace(/ +$/, '');
  }
  async list(cluster = 0) {
    const raw = cluster === 0 ? new Uint8Array(await this.blob.slice(this.rootOff, this.rootOff + this.nroot * 32).arrayBuffer())
      : await this.readChain(cluster, 0xffffffff);
    if (!raw) return [];
    const out = [], dv = new DataView(raw.buffer, raw.byteOffset, raw.byteLength);
    for (let i = 0; i + 32 <= raw.length; i += 32) {
      if (raw[i] === 0) break;
      if (raw[i] === 0xe5 || raw[i + 11] === 0x0f || (raw[i + 11] & 8)) continue;
      let name = Pc98Fat.part(raw, i, 8);
      const ext = Pc98Fat.part(raw, i + 8, 3);
      if (ext) name += '.' + ext;
      if (!name || name === '.' || name === '..') continue;
      out.push({ name, dir: !!(raw[i + 11] & 0x10), cluster: dv.getUint16(i + 26, true), size: dv.getUint32(i + 28, true) });
    }
    return out;
  }
  async findDante() {
    const todo = [{ cluster: 0, path: '', depth: 0 }];
    for (let i = 0; i < todo.length && i < 256; ++i) {
      const { cluster, path, depth } = todo[i], entries = await this.list(cluster);
      const by = new Map(entries.map(e => [e.name.toLowerCase(), e]));
      let eng = 0;
      if (by.get('dat_rpg')?.dir && by.get('dat_map')?.dir) {
        if ((await this.list(by.get('dat_rpg').cluster)).some(e => !e.dir && e.name.toLowerCase() === 'player.dat')) eng = 2;
      } else if (['player.dat', 'mapchip.dat', 'palet.dat'].every(k => by.has(k) && !by.get(k).dir)) eng = 1;
      if (eng) return { folder: path, cluster, engine: eng };
      if (depth < 3) for (const e of entries) if (e.dir && e.cluster) todo.push({ cluster: e.cluster, path: path ? `${path}/${e.name}` : e.name, depth: depth + 1 });
    }
    return null;
  }
  async walkFiles(cluster, prefix = '') {
    const out = [];
    for (const e of await this.list(cluster)) {
      if (!prefix && PC98_DOS_JUNK.has(e.name.toLowerCase())) continue;
      const rel = prefix ? `${prefix}/${e.name}` : e.name;
      if (e.dir && e.cluster) out.push(...await this.walkFiles(e.cluster, rel));
      else if (!e.dir) out.push({ path: rel, size: e.size, cluster: e.cluster });
    }
    return out;
  }
}

// ---- WOLF RPG Editor: DXArchive v8 (.wolf) reader & writer (matching tools/packer/engines_extra.py) ----
const DXA_DEFAULT_KEY = bytesOf('DXBDXARC'), DXA_SENTINEL64 = 0xffffffffffffffffn;
const DXA_KNOWN_KEYS = [
  bytesOf('WLFRPrO!p(;s5((8P@((UFWlu$#5(='),
  new Uint8Array([0x0f, 0x53, 0xe1, 0x3e, 0x8e, 0xb5, 0x41, 0x91, 0x52, 0x16, 0x55, 0xae, 0x34, 0xc9,
    0x8f, 0x79, 0x59, 0x2f, 0x59, 0x6b, 0x95, 0x19, 0x9b, 0x1b, 0x35, 0x9a, 0x2f, 0xde,
    0xc9, 0x7c, 0x12, 0x96, 0xc3, 0x14, 0xb5, 0x0f, 0x53, 0xe1, 0x3e, 0x8e]),
  new Uint8Array([0x31, 0xf9, 0x01, 0x36, 0xa3, 0xe3, 0x8d, 0x3c, 0x7b, 0xc3, 0x7d, 0x25, 0xad, 0x63,
    0x28, 0x19, 0x1b, 0xf7, 0x8e, 0x6c, 0xc4, 0xe5, 0xe2, 0x76, 0x82, 0xea, 0x4f, 0xed,
    0x61, 0xda, 0xe0, 0x44, 0x5b, 0xb6, 0x46, 0x3b, 0x06, 0xd5, 0xce, 0xb6, 0x78, 0x58, 0xd0, 0x7c, 0x82]),
  bytesOf("nGui9('&1=@3#a"),
  bytesOf('Ph=X3^]o2A(,1=@3#a'),
];
function dxaKeyCreate(source) {
  const src = source.length < 4 ? join([source, DXA_DEFAULT_KEY]) : source;
  const even = new Uint8Array((src.length + 1) >> 1), odd = new Uint8Array(src.length >> 1);
  for (let i = 0; i < src.length; ++i) (i & 1 ? odd : even)[i >> 1] = src[i];
  const c0 = crc32(even), c1 = crc32(odd);
  return new Uint8Array([c0 & 255, (c0 >>> 8) & 255, (c0 >>> 16) & 255, (c0 >>> 24) & 255, c1 & 255, (c1 >>> 8) & 255, (c1 >>> 16) & 255]);
}
export function dxaXorCycle(data, key, startPos) {
  if (!key || !data.length) return data;
  const out = new Uint8Array(data.length);
  let pos = Number(BigInt(startPos) % 7n);
  for (let i = 0; i < data.length; ++i) { out[i] = data[i] ^ key[pos]; if (++pos === 7) pos = 0; }
  return out;
}
function dxaUpperBytes(name) {
  const out = new Uint8Array(name.length);
  for (let i = 0; i < name.length;) {
    const b = name[i];
    if ((b >= 0x81 && b <= 0x9f) || (b >= 0xe0 && b <= 0xfc)) { out[i] = b; if (i + 1 < name.length) out[i + 1] = name[i + 1]; i += 2; }
    else { out[i] = (b >= 97 && b <= 122) ? b - 32 : b; ++i; }
  }
  return out;
}
function dxaBitsRead(d, pos, n) {
  let v = 0n;
  for (let i = 0; i < n; ++i) {
    const bp = pos + i, b = (bp >> 3) < d.length ? d[bp >> 3] : 0;
    v = (v << 1n) | BigInt((b >> (7 - (bp & 7))) & 1);
  }
  return [v, pos + n];
}
function dxaHuffmanSize(d) { const [sb, p1] = dxaBitsRead(d, 0, 6); return Number(dxaBitsRead(d, p1, Number(sb) + 1)[0]); }
export function dxaHuffmanDecode(d) {
  let [sb, pos] = dxaBitsRead(d, 0, 6), orig; [orig, pos] = dxaBitsRead(d, pos, Number(sb) + 1);
  const origSize = Number(orig);
  let pb; [pb, pos] = dxaBitsRead(d, pos, 6); [, pos] = dxaBitsRead(d, pos, Number(pb) + 1);
  const nw = new Int32Array(511), cl = new Int32Array(511).fill(-1), cr = new Int32Array(511).fill(-1), pa = new Int32Array(511).fill(-1);
  let prev = 0;
  for (let i = 0; i < 256; ++i) {
    let db, minus, diff;
    [db, pos] = dxaBitsRead(d, pos, 3); const bits = (Number(db) + 1) * 2;
    [minus, pos] = dxaBitsRead(d, pos, 1); [diff, pos] = dxaBitsRead(d, pos, bits);
    prev = (minus === 1n ? (prev - Number(diff)) : (prev + Number(diff))) & 0xffff;
    nw[i] = prev;
  }
  let dataNum = 256, nodeNum = 256;
  while (dataNum > 1) {
    let m1 = -1, m2 = -1, idx = 0, seen = 0;
    while (seen < dataNum) {
      if (pa[idx] === -1) {
        ++seen;
        if (m1 === -1 || nw[m1] > nw[idx]) { m2 = m1; m1 = idx; }
        else if (m2 === -1 || nw[m2] > nw[idx]) m2 = idx;
      }
      ++idx;
    }
    nw[nodeNum] = nw[m1] + nw[m2]; cl[nodeNum] = m1; cr[nodeNum] = m2; pa[m1] = pa[m2] = nodeNum;
    ++nodeNum; --dataNum;
  }
  const out = new Uint8Array(origSize);
  let bp = (pos + 7) >> 3, cur = bp < d.length ? d[bp] : 0, bc = 0;
  for (let n = 0; n < origSize; ++n) {
    let node = 510;
    while (node > 255) {
      if (bc === 8) { ++bp; cur = bp < d.length ? d[bp] : 0; bc = 0; }
      const bit = cur & 1; cur >>= 1; ++bc;
      node = bit ? cr[node] : cl[node];
    }
    out[n] = node;
  }
  return out;
}
export function dxaLzDecode(d) {
  const dv = new DataView(d.buffer, d.byteOffset, d.byteLength);
  const destSize = dv.getUint32(0, true); let srcLeft = dv.getUint32(4, true) - 9;
  const keycode = d[8], out = new Uint8Array(destSize);
  let sp = 9, dp = 0;
  while (srcLeft > 0) {
    const b = d[sp];
    if (b !== keycode) { out[dp++] = b; ++sp; --srcLeft; continue; }
    if (d[sp + 1] === keycode) { out[dp++] = keycode; sp += 2; srcLeft -= 2; continue; }
    let code = d[sp + 1]; if (code > keycode) --code;
    sp += 2; srcLeft -= 2;
    let conbo = code >> 3;
    if (code & 4) { conbo |= d[sp++] << 5; --srcLeft; }
    conbo += 4;
    const isz = code & 3;
    let idx;
    if (isz === 0) { idx = d[sp++]; --srcLeft; }
    else if (isz === 1) { idx = d[sp] | (d[sp + 1] << 8); sp += 2; srcLeft -= 2; }
    else { idx = d[sp] | (d[sp + 1] << 8) | (d[sp + 2] << 16); sp += 3; srcLeft -= 3; }
    ++idx;
    if (idx < conbo) {
      let num = idx;
      while (conbo > num) { out.copyWithin(dp, dp - num, dp); dp += num; conbo -= num; num += num; }
      if (conbo) { out.copyWithin(dp, dp - num, dp - num + conbo); dp += conbo; }
    } else {
      for (let i = 0; i < conbo; ++i) out[dp + i] = out[dp - idx + i];
      dp += conbo;
    }
  }
  return out;
}
export function dxaDecodeMember(raw, uncompSize, fkey, press, huff) {
  let data = fkey ? dxaXorCycle(raw, fkey, uncompSize) : raw;
  if (huff !== null) {
    const preHuff = press !== null ? press : uncompSize;
    const headDec = dxaHuffmanDecode(data.subarray(0, huff));
    const midNeed = preHuff - headDec.length;
    if (midNeed > 0) {
      const half = headDec.length >> 1;
      data = join([headDec.subarray(0, half), data.subarray(huff, huff + midNeed), headDec.subarray(half)]);
    } else data = headDec;
  }
  if (press !== null) data = dxaLzDecode(data);
  return data;
}
export async function dxaMembers(blob) {
  if (blob.size < 64) return null;
  const head = new Uint8Array(await blob.slice(0, 64).arrayBuffer()), hdv = new DataView(head.buffer);
  if (head[0] !== 0x44 || head[1] !== 0x58 || hdv.getUint16(2, true) !== 8) return null;
  const headSize = hdv.getUint32(4, true), dataStart = Number(hdv.getBigUint64(8, true));
  const nameStart = Number(hdv.getBigUint64(16, true)), fileStart = Number(hdv.getBigUint64(24, true)), dirStart = Number(hdv.getBigUint64(32, true));
  const flags = hdv.getUint32(44, true), noKey = !!(flags & 1), noHeadPress = !!(flags & 2);
  if (nameStart > 2 ** 48 || nameStart >= blob.size) return null;
  const rawTable = new Uint8Array(await (noHeadPress ? blob.slice(nameStart, nameStart + headSize) : blob.slice(nameStart)).arrayBuffer());
  if (!rawTable.length || (noHeadPress && rawTable.length < headSize)) return null;
  const plausible = b => {
    if (dirStart + 32 > b.length) return false;
    const dv = new DataView(b.buffer, b.byteOffset, b.byteLength);
    const fnum = Number(dv.getBigUint64(dirStart + 16, true)), faddr = Number(dv.getBigUint64(dirStart + 24, true));
    if (fnum > 200000 || fileStart + faddr + fnum * 72 > b.length) return false;
    if (fnum === 0) return b.length <= 128;
    const first = fileStart + faddr, na = Number(dv.getBigUint64(first, true)), attrs = Number(dv.getBigUint64(first + 8, true));
    if (na + 4 > b.length || attrs >= 0x10000) return false;
    return dv.getUint16(na, true) <= b.length / 4;
  };
  const tryKey = ks => {
    const dec = ks ? dxaXorCycle(rawTable, dxaKeyCreate(ks.subarray(0, 63)), 0) : rawTable;
    let b = dec;
    if (!noHeadPress) {
      try {
        const hsz = dxaHuffmanSize(dec);
        if (hsz <= 9 || hsz > headSize * 4 + 4096) return null;
        const lz = dxaHuffmanDecode(dec);
        if (lz.length < 9 || new DataView(lz.buffer, lz.byteOffset).getUint32(0, true) !== headSize) return null;
        b = dxaLzDecode(lz);
      } catch { return null; }
    }
    return b.length >= headSize && plausible(b) ? b : null;
  };
  let blobTbl = null, usedKs = null;
  if (noKey) blobTbl = tryKey(null);
  else for (const ks of DXA_KNOWN_KEYS) { const b = tryKey(ks); if (b) { blobTbl = b; usedKs = ks.subarray(0, 63); break; } }
  if (!blobTbl) return null;
  const dv = new DataView(blobTbl.buffer, blobTbl.byteOffset, blobTbl.byteLength);
  let sjis = null; try { sjis = new TextDecoder('shift-jis'); } catch { sjis = utf8; }
  const readName = addr => {
    const pn = dv.getUint16(addr, true);
    if (!pn) return [new Uint8Array(0), new Uint8Array(0)];
    let ue = addr + 4; while (ue < blobTbl.length && blobTbl[ue] !== 0) ++ue;
    const os = addr + 4 + pn * 4; let oe = os; while (oe < blobTbl.length && blobTbl[oe] !== 0) ++oe;
    return [blobTbl.subarray(addr + 4, ue), blobTbl.subarray(os, oe)];
  };
  const members = [];
  const walk = (dirOff, prefRaw, ancs) => {
    const fnum = Number(dv.getBigUint64(dirStart + dirOff + 16, true)), faddr = Number(dv.getBigUint64(dirStart + dirOff + 24, true));
    for (let i = 0; i < fnum; ++i) {
      const fh = fileStart + faddr + i * 72;
      const na = Number(dv.getBigUint64(fh, true)), attrs = Number(dv.getBigUint64(fh + 8, true));
      const daddr = Number(dv.getBigUint64(fh + 40, true)), dsize = Number(dv.getBigUint64(fh + 48, true));
      const pr64 = dv.getBigUint64(fh + 56, true), hf64 = dv.getBigUint64(fh + 64, true);
      const [upper, orig] = readName(na);
      const rawPath = prefRaw.length ? join([prefRaw, new Uint8Array([47]), orig]) : orig.slice();
      if (attrs & 0x10) {
        if (!walk(daddr, rawPath, [upper, ...ancs])) return false;
      } else {
        const press = pr64 === DXA_SENTINEL64 ? null : Number(pr64);
        const huff = hf64 === DXA_SENTINEL64 ? null : Number(hf64);
        const preHuff = press !== null ? press : dsize;
        const storedSize = huff !== null ? huff + Math.max(0, preHuff - 24576) : preHuff;
        if (dataStart + daddr + storedSize > blob.size) return false;
        const fkey = noKey ? null : dxaKeyCreate(join([usedKs, upper, ...ancs]));
        members.push({ raw: rawPath, name: sjis.decode(rawPath), offset: dataStart + daddr, size: dsize, storedSize, fkey, press, huff });
      }
    }
    return true;
  };
  return walk(0, new Uint8Array(0), []) ? { members } : null;
}
function u64Bytes(v) { const b = new Uint8Array(8); new DataView(b.buffer).setBigUint64(0, BigInt(v), true); return b; }
function dxaEncodeName(name) {
  if (!name.length) return new Uint8Array(4);
  const up = dxaUpperBytes(name), pn = Math.floor((name.length + 4) / 4), pad = pn * 4;
  const out = new Uint8Array(4 + pad * 2);
  new DataView(out.buffer).setUint16(0, pn, true);
  out.set(up, 4); out.set(name, 4 + pad);
  return out;
}
export class DxaWriter {
  constructor(file, members) { Object.assign(this, { file, members, i: 0, seen: new Map(), cursor: 0 }); }
  async start() {
    const root = { name: new Uint8Array(0), dirs: [], files: [], parent: null };
    const eq = (a, b) => a.length === b.length && a.every((c, i) => c === b[i]);
    for (let idx = 0; idx < this.members.length; ++idx) {
      const raw = this.members[idx].raw, parts = [];
      let s = 0;
      for (let i = 0; i <= raw.length; ++i) if (i === raw.length || raw[i] === 47) { parts.push(raw.subarray(s, i)); s = i + 1; }
      let node = root;
      for (let p = 0; p < parts.length - 1; ++p) {
        let ch = node.dirs.find(d => eq(d.name, parts[p]));
        if (!ch) { ch = { name: parts[p], dirs: [], files: [], parent: node }; node.dirs.push(ch); }
        node = ch;
      }
      node.files.push({ name: parts.at(-1), idx });
    }
    const dirList = [root];
    for (let i = 0; i < dirList.length; ++i) dirList.push(...dirList[i].dirs);
    dirList.forEach((d, i) => { d.id = i; });
    const nameParts = [], fileParts = []; let nameLen = 0, fileLen = 0;
    this.ftOff = new Array(this.members.length);
    for (const d of dirList) {
      d.faddr = fileLen; d.fnum = d.dirs.length + d.files.length;
      for (const c of d.dirs) {
        const enc = dxaEncodeName(c.name), na = nameLen; nameParts.push(enc); nameLen += enc.length;
        fileParts.push(join([u64Bytes(na), u64Bytes(0x10), new Uint8Array(24), u64Bytes(c.id * 32), u64Bytes(0), u64Bytes(DXA_SENTINEL64), u64Bytes(DXA_SENTINEL64)]));
        fileLen += 72;
      }
      for (const f of d.files) {
        const enc = dxaEncodeName(f.name), na = nameLen; nameParts.push(enc); nameLen += enc.length;
        this.ftOff[f.idx] = fileLen;
        fileParts.push(join([u64Bytes(na), u64Bytes(0), new Uint8Array(24), u64Bytes(0), u64Bytes(0), u64Bytes(DXA_SENTINEL64), u64Bytes(DXA_SENTINEL64)]));
        fileLen += 72;
      }
    }
    const dirParts = dirList.map(d => join([u64Bytes(0), u64Bytes(d.parent ? d.parent.id * 32 : DXA_SENTINEL64), u64Bytes(d.fnum), u64Bytes(d.faddr)]));
    this.nameTbl = join(nameParts); this.fileTbl = join(fileParts); this.dirTbl = join(dirParts);
    this.headSize = this.nameTbl.length + this.fileTbl.length + this.dirTbl.length;
    this.dataStart = 64 + this.headSize;
    await this.file.write(new Uint8Array(this.dataStart));
  }
  async add(data, digest) {
    const idx = this.i++;
    // A duplicate is passed by digest alone. Both its address and its
    // stored length belong to the first copy, even across directories.
    if (!this.seen.has(digest)) {
      this.seen.set(digest, [this.cursor, data.length]);
      this.cursor += data.length;
      await this.file.write(data);
    }
    const [offset, length] = this.seen.get(digest);
    const dv = new DataView(this.fileTbl.buffer, this.fileTbl.byteOffset);
    dv.setBigUint64(this.ftOff[idx] + 40, BigInt(offset), true);
    dv.setBigUint64(this.ftOff[idx] + 48, BigInt(length), true);
  }
  async finish() {
    const head = new Uint8Array(64), dv = new DataView(head.buffer);
    head[0] = 0x44; head[1] = 0x58; dv.setUint16(2, 8, true); dv.setUint32(4, this.headSize, true);
    dv.setBigUint64(8, BigInt(this.dataStart), true); dv.setBigUint64(16, 64n, true);
    dv.setBigUint64(24, BigInt(this.nameTbl.length), true); dv.setBigUint64(32, BigInt(this.nameTbl.length + this.fileTbl.length), true);
    dv.setUint32(44, 3, true); // FLAG_NO_KEY | FLAG_NO_HEAD_PRESS
    await this.file.writeAt(0, join([head, this.nameTbl, this.fileTbl, this.dirTbl]));
  }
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
    const sizesAt = await this.append(join([bytesOf('HPSZ0001'), words(this.rows.size, others.length), wordArray([...this.rows].sort(order).map(([, r]) => r[3])),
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

// ---- Phase 1 offline optimizations (identical rules to hrpack.py) ----
const MAP_DATA_RE = /^map(\d+)\./;
function containerRank(rel) {
  const low = rel.toLowerCase();
  if (low.startsWith('js/')) return [0, 0, 0];
  if (low.startsWith('data/')) {
    const name = low.slice(5), m = MAP_DATA_RE.exec(name);
    if (m) return [2, parseInt(m[1], 10), 0];
    if (name.startsWith('system') || name.startsWith('scripts') || name.startsWith('mapinfos')) return [0, 1, 0];
    return [0, 2, 0];
  }
  if (low.startsWith('img/system/') || low.startsWith('graphics/system/') || low.startsWith('graphics/windowskins/') || low.startsWith('graphics/icons/')) return [1, 0, 0];
  if (low.startsWith('img/faces/') || low.startsWith('graphics/faces/')) return [1, 1, 0];
  if (low.startsWith('img/characters/') || low.startsWith('graphics/characters/')) return [1, 2, 0];
  if (low.startsWith('img/tilesets/') || low.startsWith('graphics/tilesets/') || low.startsWith('graphics/autotiles/')) return [1, 3, 0];
  if (low.startsWith('audio/se/')) return [1, 4, 0];
  if (low.startsWith('img/') || low.startsWith('graphics/')) return [3, 0, 0];
  if (low.startsWith('audio/me/')) return [4, 0, 0];
  if (low.startsWith('audio/bgs/')) return [4, 1, 0];
  if (low.startsWith('audio/bgm/')) return [4, 2, 0];
  if (low.startsWith('audio/')) return [4, 3, 0];
  return [3, 1, 0];
}
export function containerOrder(a, b) {
  const ra = containerRank(a), rb = containerRank(b);
  for (let i = 0; i < 3; ++i) if (ra[i] !== rb[i]) return ra[i] - rb[i];
  return byName(a, b);
}

// Pure lexical whitespace removal outside JSON strings. Preserves numbers, key order, escapes, and BOM verbatim.
export function minifyJson(data) {
  if (!data || !data.length || data.length > 256 * 2 ** 20) return null;
  const start = data.length >= 3 && data[0] === 0xef && data[1] === 0xbb && data[2] === 0xbf ? 3 : 0;
  try { JSON.parse(new TextDecoder('utf-8', { fatal: true }).decode(start ? data.subarray(3) : data)); } catch { return null; }
  const out = new Uint8Array(data.length);
  let w = 0;
  if (start) { out.set(data.subarray(0, 3), 0); w = 3; }
  let inStr = false, esc = false;
  for (let i = start; i < data.length; ++i) {
    const c = data[i];
    if (inStr) {
      out[w++] = c;
      if (esc) esc = false;
      else if (c === 92) esc = true;
      else if (c === 34) inStr = false;
    } else if (c === 34) {
      inStr = true;
      out[w++] = c;
    } else if (c !== 32 && c !== 9 && c !== 10 && c !== 13) {
      out[w++] = c;
    }
  }
  if (inStr || w >= data.length) return null;
  return out.subarray(0, w);
}

const FONT_DROP_ALWAYS = new Set([
  'DSIG', 'FFTM', 'PfEd', 'EBDT', 'EBLC', 'EBSC', 'CBDT', 'CBLC',
  'bdat', 'bloc', 'sbix', 'mort', 'morx', 'meta',
]);
const FONT_DROP_HINT = new Set([
  'fpgm', 'prep', 'cvt ', 'VDMX', 'hdmx', 'LTSH', 'PCLT', 'feat',
  'JSTF', 'BASE', 'GDEF', 'GSUB', 'GPOS', 'vhea', 'vmtx', 'VORG', 'gasp',
]);

function sfntChecksum(buf) {
  let sum = 0;
  const full = buf.length & ~3;
  for (let i = 0; i < full; i += 4)
    sum = (sum + (((buf[i] << 24) | (buf[i + 1] << 16) | (buf[i + 2] << 8) | buf[i + 3]) >>> 0)) >>> 0;
  if (full < buf.length) {
    let tail = 0;
    for (let i = 0; i < buf.length - full; ++i) tail |= buf[full + i] << (24 - 8 * i);
    sum = (sum + (tail >>> 0)) >>> 0;
  }
  return sum;
}

function cmapUsedGlyphs(cmap, numGlyphs) {
  const n = cmap.length;
  if (n < 4) return [null, false];
  const dv = new DataView(cmap.buffer, cmap.byteOffset, n);
  const numSub = dv.getUint16(2, false);
  if (4 + numSub * 8 > n) return [null, false];
  const used = new Uint8Array(numGlyphs);
  used[0] = 1;
  let allSupported = true;
  for (let i = 0; i < numSub; ++i) {
    const subOff = dv.getUint32(4 + i * 8 + 4, false);
    if (subOff + 2 > n) return [null, false];
    const fmt = dv.getUint16(subOff, false);
    if (fmt === 0) {
      if (subOff + 262 > n) return [null, false];
      for (let k = 0; k < 256; ++k) {
        const g = cmap[subOff + 6 + k];
        if (g < numGlyphs) used[g] = 1;
      }
    } else if (fmt === 4) {
      if (subOff + 14 > n) return [null, false];
      const segX2 = dv.getUint16(subOff + 6, false);
      if (segX2 & 1) return [null, false];
      const segCnt = segX2 >>> 1;
      const endOff = subOff + 14, startOff = endOff + segX2 + 2;
      const deltaOff = startOff + segX2, rangeOff = deltaOff + segX2;
      if (rangeOff + segX2 > n) return [null, false];
      for (let s = 0; s < segCnt; ++s) {
        const endC = dv.getUint16(endOff + 2 * s, false);
        const startC = dv.getUint16(startOff + 2 * s, false);
        if (startC > endC) return [null, false];
        if (startC === 0xffff && endC === 0xffff) continue;
        const delta = dv.getUint16(deltaOff + 2 * s, false);
        const ro = dv.getUint16(rangeOff + 2 * s, false);
        if (ro === 0) {
          for (let cp = startC; cp <= endC; ++cp) {
            const g = (cp + delta) & 0xffff;
            if (g < numGlyphs) used[g] = 1;
          }
        } else {
          const base = rangeOff + 2 * s + ro;
          if (base + 2 * (endC - startC + 1) > n) return [null, false];
          for (let k = 0; k <= endC - startC; ++k) {
            let g = dv.getUint16(base + 2 * k, false);
            if (g) {
              g = (g + delta) & 0xffff;
              if (g < numGlyphs) used[g] = 1;
            }
          }
        }
      }
    } else if (fmt === 6) {
      if (subOff + 10 > n) return [null, false];
      const cnt = dv.getUint16(subOff + 8, false);
      if (subOff + 10 + 2 * cnt > n) return [null, false];
      for (let k = 0; k < cnt; ++k) {
        const g = dv.getUint16(subOff + 10 + 2 * k, false);
        if (g < numGlyphs) used[g] = 1;
      }
    } else if (fmt === 12) {
      if (subOff + 16 > n) return [null, false];
      const ng = dv.getUint32(subOff + 12, false);
      if (subOff + 16 + 12 * ng > n) return [null, false];
      for (let k = 0; k < ng; ++k) {
        const p = subOff + 16 + 12 * k;
        const sc = dv.getUint32(p, false), ec = dv.getUint32(p + 4, false), sg = dv.getUint32(p + 8, false);
        if (sc > ec) return [null, false];
        const endG = Math.min(numGlyphs, sg + (ec - sc) + 1);
        for (let g = sg; g < endG; ++g) used[g] = 1;
      }
    } else if (fmt === 13) {
      if (subOff + 16 > n) return [null, false];
      const ng = dv.getUint32(subOff + 12, false);
      if (subOff + 16 + 12 * ng > n) return [null, false];
      for (let k = 0; k < ng; ++k) {
        const p = subOff + 16 + 12 * k;
        const sc = dv.getUint32(p, false), ec = dv.getUint32(p + 4, false), g = dv.getUint32(p + 8, false);
        if (sc > ec) return [null, false];
        if (g < numGlyphs) used[g] = 1;
      }
    } else if (fmt === 14) {
      if (subOff + 10 > n) return [null, false];
      const nrec = dv.getUint32(subOff + 6, false);
      if (subOff + 10 + 11 * nrec > n) return [null, false];
      for (let k = 0; k < nrec; ++k) {
        const ndOff = dv.getUint32(subOff + 10 + 11 * k + 7, false);
        if (ndOff) {
          const p = subOff + ndOff;
          if (p + 4 > n) return [null, false];
          const nmap = dv.getUint32(p, false);
          if (p + 4 + 5 * nmap > n) return [null, false];
          for (let m = 0; m < nmap; ++m) {
            const g = dv.getUint16(p + 4 + 5 * m + 3, false);
            if (g < numGlyphs) used[g] = 1;
          }
        }
      }
    } else {
      allSupported = false;
    }
  }
  return [used, allSupported];
}

// Losslessly strips unused SFNT tables (and for MV/MZ stb_truetype, per-glyph hinting + unmapped glyphs).
export function optimizeFont(data, stripHinting = false) {
  const n = data.length;
  if (n < 12) return null;
  const dv = new DataView(data.buffer, data.byteOffset, n);
  const sfnt = dv.getUint32(0, false), ntab = dv.getUint16(4, false);
  if ((sfnt !== 0x00010000 && sfnt !== 0x74727565) || ntab < 4 || ntab > 256 || 12 + ntab * 16 > n) return null;
  const tables = new Map();
  for (let i = 0; i < ntab; ++i) {
    const rec = 12 + i * 16;
    const tag = String.fromCharCode(data[rec], data[rec + 1], data[rec + 2], data[rec + 3]);
    const off = dv.getUint32(rec + 8, false), length = dv.getUint32(rec + 12, false);
    if (tables.has(tag) || off + length > n) return null;
    tables.set(tag, data.subarray(off, off + length));
  }
  for (const req of ['head', 'hhea', 'maxp', 'cmap', 'loca', 'glyf']) if (!tables.has(req)) return null;
  const head = tables.get('head'), maxp = tables.get('maxp');
  if (head.length < 54 || maxp.length < 6) return null;
  const headDv = new DataView(head.buffer, head.byteOffset, head.length);
  const maxpDv = new DataView(maxp.buffer, maxp.byteOffset, maxp.length);
  const numGlyphs = maxpDv.getUint16(4, false), idxFmt = headDv.getInt16(50, false);
  if (numGlyphs === 0 || (idxFmt !== 0 && idxFmt !== 1)) return null;

  const kept = new Map();
  for (const [tag, body] of tables)
    if (!FONT_DROP_ALWAYS.has(tag) && (!stripHinting || !FONT_DROP_HINT.has(tag))) kept.set(tag, body);

  if (stripHinting) {
    const loca = kept.get('loca'), glyf = kept.get('glyf');
    const locaDv = new DataView(loca.buffer, loca.byteOffset, loca.length);
    const glyfDv = new DataView(glyf.buffer, glyf.byteOffset, glyf.length);
    const offs = new Uint32Array(numGlyphs + 1);
    if (idxFmt === 0) {
      if (loca.length < (numGlyphs + 1) * 2) return null;
      for (let i = 0; i <= numGlyphs; ++i) offs[i] = locaDv.getUint16(2 * i, false) * 2;
    } else {
      if (loca.length < (numGlyphs + 1) * 4) return null;
      for (let i = 0; i <= numGlyphs; ++i) offs[i] = locaDv.getUint32(4 * i, false);
    }
    for (let i = 0; i < numGlyphs; ++i) if (offs[i] > offs[i + 1]) return null;
    if (offs[numGlyphs] > glyf.length) return null;

    let [used, allCmap] = cmapUsedGlyphs(kept.get('cmap'), numGlyphs);
    if (!used) allCmap = false;
    if (allCmap) {
      const queue = [];
      for (let gid = 0; gid < numGlyphs; ++gid) if (used[gid]) queue.push(gid);
      for (let qi = 0; qi < queue.length; ++qi) {
        const gid = queue[qi], g0 = offs[gid], g1 = offs[gid + 1];
        if (g1 - g0 < 10 || glyfDv.getInt16(g0, false) >= 0) continue;
        let pos = g0 + 10;
        for (;;) {
          if (pos + 4 > g1) return null;
          const flags = glyfDv.getUint16(pos, false), cgid = glyfDv.getUint16(pos + 2, false);
          const rec = 4 + ((flags & 1) ? 4 : 2) + ((flags & 8) ? 2 : (flags & 64) ? 4 : (flags & 128) ? 8 : 0);
          if (pos + rec > g1) return null;
          if (cgid < numGlyphs && !used[cgid]) { used[cgid] = 1; queue.push(cgid); }
          pos += rec;
          if (!(flags & 0x0020)) break;
        }
      }
    }

    const newGlyf = new Uint8Array(glyf.length + numGlyphs * 4);
    const newOffs = new Uint32Array(numGlyphs + 1);
    let gw = 0;
    for (let gid = 0; gid < numGlyphs; ++gid) {
      newOffs[gid] = gw;
      const g0 = offs[gid], g1 = offs[gid + 1];
      if (g0 === g1 || (allCmap && !used[gid])) continue;
      if (g1 - g0 < 10) return null;
      const nc = glyfDv.getInt16(g0, false);
      if (nc >= 0) {
        const endPtsEnd = g0 + 10 + 2 * nc;
        if (endPtsEnd + 2 > g1) return null;
        const ilen = glyfDv.getUint16(endPtsEnd, false);
        if (endPtsEnd + 2 + ilen > g1) return null;
        newGlyf.set(glyf.subarray(g0, endPtsEnd), gw); gw += endPtsEnd - g0;
        newGlyf[gw++] = 0; newGlyf[gw++] = 0;
        const restStart = endPtsEnd + 2 + ilen;
        newGlyf.set(glyf.subarray(restStart, g1), gw); gw += g1 - restStart;
      } else {
        newGlyf.set(glyf.subarray(g0, g0 + 10), gw); gw += 10;
        let pos = g0 + 10;
        for (;;) {
          if (pos + 4 > g1) return null;
          const flags = glyfDv.getUint16(pos, false), cgid = glyfDv.getUint16(pos + 2, false);
          const rec = 4 + ((flags & 1) ? 4 : 2) + ((flags & 8) ? 2 : (flags & 64) ? 4 : (flags & 128) ? 8 : 0);
          if (pos + rec > g1) return null;
          const nf = flags & ~0x0100;
          newGlyf[gw++] = nf >>> 8; newGlyf[gw++] = nf & 255;
          newGlyf[gw++] = cgid >>> 8; newGlyf[gw++] = cgid & 255;
          newGlyf.set(glyf.subarray(pos + 4, pos + rec), gw); gw += rec - 4;
          pos += rec;
          if (!(flags & 0x0020)) break;
        }
      }
      const pad = (-gw) & 3;
      gw += pad;
    }
    newOffs[numGlyphs] = gw;

    const newIdxFmt = (gw <= 0x1fffc && (gw & 1) === 0) ? 0 : 1;
    const newLoca = new Uint8Array((numGlyphs + 1) * (newIdxFmt === 0 ? 2 : 4));
    const nlDv = new DataView(newLoca.buffer);
    if (newIdxFmt === 0) for (let i = 0; i <= numGlyphs; ++i) nlDv.setUint16(2 * i, newOffs[i] >>> 1, false);
    else for (let i = 0; i <= numGlyphs; ++i) nlDv.setUint32(4 * i, newOffs[i], false);

    const newHead = head.slice();
    new DataView(newHead.buffer).setInt16(50, newIdxFmt, false);
    kept.set('head', newHead);
    kept.set('glyf', newGlyf.subarray(0, gw));
    kept.set('loca', newLoca);
    if (maxp.length >= 32 && maxpDv.getUint32(0, false) === 0x00010000) {
      const newMaxp = maxp.slice(), mdv = new DataView(newMaxp.buffer);
      mdv.setUint16(14, 2, false);
      for (let off = 16; off <= 26; off += 2) mdv.setUint16(off, 0, false);
      kept.set('maxp', newMaxp);
    }
  }

  const hmut = kept.get('head').slice();
  hmut[8] = hmut[9] = hmut[10] = hmut[11] = 0;
  kept.set('head', hmut);

  const tags = [...kept.keys()].sort((a, b) => a < b ? -1 : a > b ? 1 : 0);
  const k = tags.length;
  let sr = 1, es = 0;
  while (sr * 2 <= k) { sr *= 2; ++es; }
  let totalSize = 12 + k * 16;
  for (const tag of tags) totalSize += (kept.get(tag).length + 3) & ~3;
  if (totalSize + 4096 > n) return null;

  const out = new Uint8Array(totalSize), odv = new DataView(out.buffer);
  odv.setUint32(0, sfnt, false);
  odv.setUint16(4, k, false);
  odv.setUint16(6, sr * 16, false);
  odv.setUint16(8, es, false);
  odv.setUint16(10, (k - sr) * 16, false);
  let bodyOff = 12 + k * 16, headFileOff = 0;
  for (let i = 0; i < k; ++i) {
    const tag = tags[i], body = kept.get(tag), rec = 12 + i * 16;
    for (let j = 0; j < 4; ++j) out[rec + j] = tag.charCodeAt(j);
    odv.setUint32(rec + 4, sfntChecksum(body), false);
    odv.setUint32(rec + 8, bodyOff, false);
    odv.setUint32(rec + 12, body.length, false);
    if (tag === 'head') headFileOff = bodyOff;
    out.set(body, bodyOff);
    bodyOff += (body.length + 3) & ~3;
  }
  odv.setUint32(headFileOff + 8, (0xb1b0afba - sfntChecksum(out)) >>> 0, false);
  return out;
}
