// Precomputed MV/MZ map dependency manifest and BFS volume-locality ordering.
// Copyright (C) 2026 Asukate - GNU General Public License v3.

const IMG_EXTS = new Set(['.png', '.png_', '.rpgmvp', '.jpg', '.jpeg', '.bmp', '.webp']);
const AUD_EXTS = new Set(['.ogg', '.ogg_', '.rpgmvo', '.wav', '.mp3', '.mp3_', '.m4a', '.m4a_', '.rpgmvm', '.mid', '.midi']);
const MAP_JSON_RE = /^data\/map(\d{3,4})\.json$/i;

function stemOf(rel) {
  const low = rel.toLowerCase();
  const slash = low.lastIndexOf('/');
  const dot = low.lastIndexOf('.');
  const ext = dot > slash ? low.slice(dot) : '';
  return { stem: ext ? low.slice(0, dot) : low, ext };
}

function buildLookup(rels) {
  const map = new Map();
  for (const rel of rels) {
    const { stem, ext } = stemOf(rel);
    const kind = IMG_EXTS.has(ext) ? 'img' : AUD_EXTS.has(ext) ? 'aud' : null;
    if (!kind) continue;
    const key = kind + ':' + stem;
    if (!map.has(key)) map.set(key, rel);
  }
  return map;
}

function resolveRef(lookup, folder, name, kind = 'img') {
  if (!name || typeof name !== 'string') return null;
  const clean = name.trim().replaceAll('\\', '/').replace(/^\/+/, '');
  if (!clean) return null;
  const { stem } = stemOf(clean);
  return lookup.get(`${kind}:${folder.toLowerCase()}/${stem}`) || null;
}

function addUnique(list, seen, value) {
  if (value && !seen.has(value)) {
    seen.add(value);
    list.push(value);
  }
}

function walkCommands(cmds, lookup, imgs, imgSeen, bgms, bgmSeen, nextMaps) {
  if (!Array.isArray(cmds)) return;
  for (const cmd of cmds) {
    if (!cmd || typeof cmd !== 'object') continue;
    const code = cmd.code, params = cmd.parameters || [];
    if (code === 201 && params.length >= 2 && params[0] === 0 && Number.isInteger(params[1]) && params[1] > 0) {
      nextMaps.add(params[1]);
    } else if (code === 231 && params.length >= 2 && typeof params[1] === 'string') {
      addUnique(imgs, imgSeen, resolveRef(lookup, 'img/pictures', params[1]));
    } else if (code === 241 && params.length >= 1 && params[0] && typeof params[0] === 'object') {
      addUnique(bgms, bgmSeen, resolveRef(lookup, 'audio/bgm', params[0].name, 'aud'));
    } else if (code === 283 && params.length >= 2) {
      addUnique(imgs, imgSeen, resolveRef(lookup, 'img/battlebacks1', params[0]));
      addUnique(imgs, imgSeen, resolveRef(lookup, 'img/battlebacks2', params[1]));
    } else if (code === 284 && params.length >= 1) {
      addUnique(imgs, imgSeen, resolveRef(lookup, 'img/parallaxes', params[0]));
    }
  }
}

export async function buildMvManifest(game, readRel) {
  if (!game.isWeb) return null;
  const pfx = game.prefix;
  const rels = game.items.filter(f => f.path.startsWith(pfx)).map(f => f.path.slice(pfx.length));
  const lookup = buildLookup(rels);
  const byLow = new Map(rels.map(r => [r.toLowerCase(), r]));

  const loadJson = async low => {
    const actual = byLow.get(low);
    if (!actual) return null;
    try {
      const raw = await readRel(actual);
      return JSON.parse(new TextDecoder().decode(raw));
    } catch { return null; }
  };

  const sys = await loadJson('data/system.json');
  if (!sys || typeof sys !== 'object') return null;
  const start = Number.isInteger(sys.startMapId) ? sys.startMapId : 1;
  const startup = [], stSeen = new Set();
  for (const [folder, key] of [['img/titles1', 'title1Name'], ['img/titles2', 'title2Name'],
    ['img/battlebacks1', 'battleback1Name'], ['img/battlebacks2', 'battleback2Name']]) {
    addUnique(startup, stSeen, resolveRef(lookup, folder, sys[key]));
  }
  for (const name of ['Window', 'IconSet', 'Shadow1', 'Shadow2', 'States', 'Balloon', 'Weapons1', 'Weapons2', 'Weapons3', 'ButtonSet']) {
    addUnique(startup, stSeen, resolveRef(lookup, 'img/system', name));
  }
  if (sys.titleBgm && typeof sys.titleBgm === 'object') {
    addUnique(startup, stSeen, resolveRef(lookup, 'audio/bgm', sys.titleBgm.name, 'aud'));
  }

  const tilesets = new Map();
  const tsRaw = await loadJson('data/tilesets.json');
  if (Array.isArray(tsRaw)) {
    for (const ts of tsRaw) {
      if (ts && Number.isInteger(ts.id) && Array.isArray(ts.tilesetNames)) {
        tilesets.set(ts.id, ts.tilesetNames.filter(n => typeof n === 'string' && n));
      }
    }
  }

  const maps = {};
  for (const low of [...byLow.keys()].sort()) {
    const m = MAP_JSON_RE.exec(low);
    if (!m) continue;
    const mapId = Number(m[1]);
    const mdata = await loadJson(low);
    if (!mdata || typeof mdata !== 'object') continue;
    const imgs = [], imgSeen = new Set(), bgms = [], bgmSeen = new Set(), nextMaps = new Set();
    if (Number.isInteger(mdata.tilesetId) && tilesets.has(mdata.tilesetId)) {
      for (const tn of tilesets.get(mdata.tilesetId)) addUnique(imgs, imgSeen, resolveRef(lookup, 'img/tilesets', tn));
    }
    addUnique(imgs, imgSeen, resolveRef(lookup, 'img/parallaxes', mdata.parallaxName));
    addUnique(imgs, imgSeen, resolveRef(lookup, 'img/battlebacks1', mdata.battleback1Name));
    addUnique(imgs, imgSeen, resolveRef(lookup, 'img/battlebacks2', mdata.battleback2Name));
    if (mdata.bgm && typeof mdata.bgm === 'object') addUnique(bgms, bgmSeen, resolveRef(lookup, 'audio/bgm', mdata.bgm.name, 'aud'));
    for (const ev of (mdata.events || [])) {
      if (!ev || typeof ev !== 'object') continue;
      for (const page of (ev.pages || [])) {
        if (!page || typeof page !== 'object') continue;
        if (page.image && typeof page.image === 'object') addUnique(imgs, imgSeen, resolveRef(lookup, 'img/characters', page.image.characterName));
        walkCommands(page.list, lookup, imgs, imgSeen, bgms, bgmSeen, nextMaps);
      }
    }
    nextMaps.delete(mapId);
    const entry = {};
    if (imgs.length) entry.img = imgs;
    if (bgms.length) entry.bgm = bgms;
    if (nextMaps.size) entry.next = [...nextMaps].sort((a, b) => a - b);
    if (Object.keys(entry).length) maps[String(mapId)] = entry;
  }

  if (!Object.keys(maps).length) return null;
  return { v: 1, engine: 'mv/mz', start, startup, maps };
}

export function bfsOrderRanks(manifest) {
  const ranks = new Map();
  if (!manifest || !manifest.maps) return ranks;
  ranks.set('hardrpg-manifest.json', [0, 0, 0]);
  (manifest.startup || []).forEach((rel, idx) => {
    const low = rel.toLowerCase();
    if (!ranks.has(low)) ranks.set(low, [1, 0, idx]);
  });
  const maps = manifest.maps;
  const allIds = Object.keys(maps).map(Number).sort((a, b) => a - b);
  const visited = new Set(), order = [];
  const bfsFrom = seed => {
    const q = [seed];
    visited.add(seed);
    while (q.length) {
      const cur = q.shift();
      order.push(cur);
      for (const nxt of (maps[String(cur)]?.next || [])) {
        if (!visited.has(nxt) && maps[String(nxt)]) {
          visited.add(nxt);
          q.push(nxt);
        }
      }
    }
  };
  if (Number.isInteger(manifest.start) && maps[String(manifest.start)]) bfsFrom(manifest.start);
  for (const id of allIds) if (!visited.has(id)) bfsFrom(id);
  order.forEach((id, step) => {
    const entry = maps[String(id)] || {};
    let sub = 0;
    for (const rel of [...(entry.img || []), ...(entry.bgm || [])]) {
      const low = rel.toLowerCase();
      if (!ranks.has(low)) ranks.set(low, [2, step, sub++]);
    }
  });
  return ranks;
}
