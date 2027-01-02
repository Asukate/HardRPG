// codec.wasm: the picture, data and music encoders (codec.cpp).
// Copyright (C) 2026 Asukate - GNU General Public License v3.
export const KINDS = ['original', 'lossless WebP', '16-bit', 'GPU blocks', 'lossy WebP'];

// Probe WASM SIMD support (iOS Safari < 16.4 lacks v128 and needs codec-nosimd.wasm).
let simdOk;
export function hasSimd() {
  if (simdOk === undefined) {
    try {
      // Minimal valid module containing one v128.const instruction
      simdOk = typeof WebAssembly === 'object' && WebAssembly.validate(new Uint8Array([
        0x00, 0x61, 0x73, 0x6d, 0x01, 0x00, 0x00, 0x00,
        0x01, 0x05, 0x01, 0x60, 0x00, 0x01, 0x7b,
        0x03, 0x02, 0x01, 0x00,
        0x0a, 0x16, 0x01, 0x14, 0x00, 0xfd, 0x0c,
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x0b
      ]));
    } catch { simdOk = false; }
  }
  return simdOk;
}
export const wasmUrl = () => new URL(hasSimd() ? 'codec.wasm' : 'codec-nosimd.wasm', import.meta.url);

export async function loadModule() {
  try {
    const response = await fetch(wasmUrl());
    if (!response.ok) throw new Error('HTTP ' + response.status);
    const module = await WebAssembly.compile(await response.arrayBuffer());
    // Older builds predate the four-argument hp_zstd and have no raw inflater.
    if (!WebAssembly.Module.exports(module).some(e => e.name === 'hp_inflate' && e.kind === 'function'))
      throw new Error('incompatible version, reload the page');
    return module;
  } catch (e) {
    throw new Error(`Could not load the packer codec (${e.message}). Check the connection and try again.`);
  }
}

let fallbackCodec;
export async function inflateRawWasm(data, outSize) {
  // Concurrent reads share one initialization. A failed download must be retryable.
  fallbackCodec ??= loadModule().then(module => Codec.load(module)).catch(error => {
    fallbackCodec = null;
    throw error;
  });
  const c = await fallbackCodec;
  const out = c.inflate(data, outSize);
  if (c.used > (32 << 20)) await c.reset();
  return out;
}

export class Codec {
  static async load(module) {
    const c = new Codec();
    c.module = module;
    await c.reset();
    return c;
  }
  async reset() {
    const none = () => 0;
    const env = { wasi_snapshot_preview1: { fd_close: none, fd_seek: none, fd_write: none, proc_exit() { throw new Error('codec stopped'); } } };
    this.x = (await WebAssembly.instantiate(this.module, env)).exports;
    if (this.x.hp_zstd?.length !== 4 || this.x.hp_inflate?.length !== 4)
      throw new Error('Incompatible packer codec. Reload the page.');
    this.x._initialize();
  }
  get used() { return this.x.memory.buffer.byteLength; }
  u8() { return new Uint8Array(this.x.memory.buffer); }
  view() { return new DataView(this.x.memory.buffer); }
  put(data) {
    const p = this.x.hp_alloc(data.length + 1) >>> 0;
    if (!p) throw new Error('out of memory');
    this.u8().set(data, p);
    return p;
  }
  take(p, n) { p >>>= 0; const r = this.u8().slice(p, p + n); this.x.hp_free(p); return r; }

  size(data) {
    if (String.fromCharCode(...data.subarray(0, 4)) === 'HPIC') {
      const d = new DataView(data.buffer, data.byteOffset);
      return [d.getUint32(8, true), d.getUint32(12, true)];
    }
    const p = this.put(data), o = this.x.hp_alloc(8) >>> 0;
    const ok = this.x.hp_probe(p, BigInt(data.length), o, o + 4), v = this.view();
    const r = ok ? [v.getInt32(o, true), v.getInt32(o + 4, true)] : null;
    this.x.hp_free(p); this.x.hp_free(o);
    return r;
  }
  // mode 0: no loss; 3: smallest. speed 0: standard, 1: fast, 2: max.
  picture(data, mode, webp, stored, shown, drawn, speed = 0) {
    const p = this.put(data), o = this.x.hp_alloc(144) >>> 0, r = o + 40;
    let v = this.view();
    [mode, +webp, stored[0], stored[1]].forEach((n, i) => v.setInt32(o + 4 * i, n, true));
    [shown, 33, 0.85].forEach((n, i) => v.setFloat32(o + 16 + 4 * i, n, true));
    v.setInt32(o + 28, +!!drawn, true);
    v.setInt32(o + 32, speed | 0, true);
    const ok = this.x.hp_picture(p, BigInt(data.length), o, r);
    this.x.hp_free(p);
    let out = null;
    if (ok) {
      v = this.view();
      const i = n => v.getInt32(r + n, true);
      out = { size: Number(v.getBigUint64(r + 8, true)), kind: i(16), width: i(20), height: i(24), storedW: i(28), storedH: i(32) };
      out.data = this.take(i(0), out.size);
    }
    this.x.hp_free(o);
    return out;
  }
  out(call) {   // for functions that hand back a buffer they made
    const o = this.x.hp_alloc(4) >>> 0;
    this.view().setUint32(o, 0, true);
    const n = call(o), q = this.view().getUint32(o, true);
    this.x.hp_free(o);
    return [n >>> 0, q];
  }
  shown(data, w, h) {
    const p = this.put(data);
    const [ok, q] = this.out(o => this.x.hp_shown(p, data.length, w, h, o));
    this.x.hp_free(p);
    return ok ? this.take(q, w * h * 4) : null;
  }
  zstd(data, level = 11) {
    const p = this.put(data);
    const [n, q] = this.out(o => this.x.hp_zstd(p, data.length, level | 0, o));
    this.x.hp_free(p);
    if (!n) throw new Error('compression failed');
    return this.take(q, n);
  }
  unzstd(data, size) {
    const p = this.put(data), q = this.x.hp_alloc(size + 1) >>> 0;
    const ok = this.x.hp_unzstd(p, data.length, q, size);
    this.x.hp_free(p);
    const r = this.take(q, size);
    if (!ok) throw new Error('damaged data');
    return r;
  }
  inflate(data, outSize) {
    const p = this.put(data), q = this.x.hp_alloc(outSize + 1) >>> 0;
    if (!q) { this.x.hp_free(p); throw new Error('out of memory'); }
    const n = this.x.hp_inflate(p, data.length, q, outSize);
    this.x.hp_free(p);
    if (n < 0) { this.x.hp_free(q); return null; }
    return this.take(q, n);
  }
  audio(data, mode, isSfx = false) {
    const p = this.put(data);
    const [n, q] = this.out(o => this.x.hp_audio(p, data.length, mode, +!!isSfx, o));
    this.x.hp_free(p);
    return n ? this.take(q, n) : null;
  }
  ogg(data) { return this.audio(data, 3, false); }
}
