// One packing worker: reads a file, converts it, and hands back the new bytes with their SHA-256.
// Copyright (C) 2026 Asukate - GNU General Public License v3.
import { Codec, KINDS } from './codec.js';
import { bmpToIndexedPng, containerBody, containerOpen, dxaDecodeMember, isEncrypted, minifyJson, mvClose, mvOpen, optimizeFont, rgssCrypt, sha } from './formats.js';
import { storedSize, zoomedPictures } from './rules.js';

let codec, most;
const read = async (file, crypt, wolf) => {
  const d = new Uint8Array(await file.arrayBuffer());
  if (d.length !== file.size) throw new Error('a file is cut off');
  if (wolf) return dxaDecodeMember(d, wolf.size, wolf.fkey, wolf.press, wolf.huff);
  return crypt == null ? d : rgssCrypt(d, crypt);
};

async function picture(t, data) {
  if (t.engine === '2000/2003') {
    if (t.canRenamePng) {
      const out = await bmpToIndexedPng(data);
      if (out) return ['lossless indexed PNG', out, '.png'];
    }
    return null;
  }
  const [inner, header] = mvOpen(data, t.gameKey);
  if (isEncrypted(data) && !header) return null;
  // JPEG decoders differ by a few levels, so no copy of one is the same picture everywhere. The name may say .png.
  if (inner[0] === 0xff && inner[1] === 0xd8 && inner[2] === 0xff && !t.mode) return null;
  const size = codec.size(inner);
  if (!size || size[0] * size[1] > 1 << 26) return null;
  if (!t.mode && size[0] * size[1] > 1 << 20) return null;   // no loss: larger ones stay PNG, see encode.cpp
  const r = codec.picture(inner, t.mode, !t.plain, storedSize(t.shrink, ...size), t.shown, t.drawn, t.speed ?? 0);
  if (!r || !r.kind) return null;
  return [KINDS[r.kind] + (r.storedW < r.width ? ' at Vita size' : ''), mvClose(r.data, header, t.gameKey)];
}
function music(t, data) {
  if (!t.audioMode) return null;
  const [inner, header] = mvOpen(data, t.gameKey);
  if (isEncrypted(data) && !header) return null;
  const out = codec.audio(inner, t.audioMode, t.isSfx);
  if (!out) return null;
  const label = t.audioMode === 3 ? 'Vorbis (small)' : 'Vorbis (balanced)';
  if (t.engine === '2000/2003' && t.canRenameOgg) return [label, out, '.ogg'];
  if (t.engine === '2000/2003' && !t.canRenameOgg && String.fromCharCode(...inner.subarray(0, 4)) !== 'OggS') return null;
  return [label, mvClose(out, header, t.gameKey)];
}

const jobs = {
  async convert(t) {
    const start = performance.now(), data = await read(t.file, t.crypt, t.wolf);
    if (t.previewAudio && isEncrypted(data)) return { reason: 'Encrypted audio cannot be previewed.' };
    let made = null, skipped = false;
    try {
      if (t.picture) made = await picture(t, data);
      else if (t.audioMode) made = music(t, data);
      else if (t.minifyJson) { const out = minifyJson(data); if (out) made = ['minified JSON', out]; }
      else if (t.optimizeFont) { const out = optimizeFont(data, t.optimizeFont === 2); if (out) made = ['trimmed font', out]; }
    } catch (e) {   // too large for this browser: the file stays as it is
      skipped = true;
      await codec.reset();
    }
    if (codec.used > most) await codec.reset();
    if (t.previewAudio) {
      if (!made) return { reason: skipped ? 'This track is too large to preview here.' :
        'The packer keeps this file unchanged. Try another track or stronger compression.' };
      return { original: new Blob([data], { type: t.previewAudio }), packed: new Blob([made[1]], { type: 'audio/ogg' }) };
    }
    const out = made ? made[1] : data, newExt = made?.[2] || '', digest = await sha(out);
    const body = t.container ? containerBody(out, t.picture || t.raw, d => codec.zstd(d, t.zstdLevel ?? 11)) : out;
    const locked = (t.picture || t.music) && !t.gameKey && isEncrypted(data);
    return { kind: t.kind, lockedPicture: locked, how: made ? made[0] : 'original', same: !made, newExt, sha: digest, size: out.length, skipped,
      data: made || t.container || t.crypt != null || t.wolf ? body : null, ms: performance.now() - start };
  },
  async hash(t) { return sha(await read(t.file, t.crypt, t.wolf)); },
  async check(t) {
    const d = await read(t.file, t.crypt, t.wolf);
    return sha(t.raw == null ? d : containerOpen(d, t.raw, (x, n) => codec.unzstd(x, n)));
  },
  async zoom(t) {
    const out = new Set();
    for (const f of t.files) {
      try { zoomedPictures(JSON.parse(new TextDecoder().decode(await f.arrayBuffer())), out); } catch { /* not readable: no pictures from it */ }
    }
    return out;
  },
  // A picture at the size the Vita shows it, straight RGBA.
  async view(t) {
    const [inner] = mvOpen(await read(t.file, t.crypt, t.wolf), t.gameKey);
    const size = codec.size(inner);
    const w = Math.max(1, Math.round(size[0] * t.scale)), h = Math.max(1, Math.round(size[1] * t.scale));
    return { data: codec.shown(inner, w, h), w, h, size };
  },
};
onmessage = async ({ data: { id, type, ...t } }) => {
  try {
    if (type === 'start') { most = t.most; codec = await Codec.load(t.module); return postMessage({ id }); }
    const result = await jobs[type](t), buffer = result?.data?.buffer;
    postMessage({ id, result }, buffer ? [buffer] : []);
  } catch (e) {
    postMessage({ id, error: { name: e.name, message: e.message } });
  }
};
