// Finds the games in a folder. The same rules as find_games in ../hrpack.py.
// Copyright (C) 2026 Asukate - GNU General Public License v3.
import { PC98_DISK_EXTS, Pc98Fat } from './formats.js';

const DEEP = 4, OURS = 'hardrpg packed';
export const PACKED = 'already packed for HardRPG · ';
const NOTHING = 'no supported RPG game in it';

// Only show known settings from an imported report. Never infer its version from the current app.
export function packingDetails(report) {
  const version = report?.packer_version;
  const known = typeof version === 'string' && /^[0-9]{1,6}(?:\.[0-9]{1,6}){2}$/.test(version);
  const quality = new Map([['keep', 'No loss'], ['lossless', 'No loss'], ['balanced', 'Balanced'], ['small', 'Smallest']]);
  const preset = new Map([['lossless', 'No loss'], ['balanced', 'Balanced'], ['small', 'Smallest'], ['custom', 'Custom']])
    .get(report?.settings?.preset);
  const speed = new Map([['standard', 'Standard'], ['fast', 'Fast'], ['max', 'Maximum compression']])
    .get(report?.settings?.pack_speed);
  const manual = report?.settings?.manual_key_used;
  const pictures = quality.get(report?.settings?.pictures), sound = quality.get(report?.settings?.sound);
  return [known ? 'Game Packer v' + version : 'Game Packer version unknown',
    preset, speed && `Speed ${speed}`, pictures && 'Pictures ' + pictures, sound && 'Audio ' + sound,
    typeof manual === 'boolean' && (manual ? 'Manual key used' : 'No manual key')].filter(Boolean).join(' · ');
}

// 'game', a reason why it cannot be packed, or null when the folder says nothing by itself. Reads only metadata for packed copies.
export async function identify(t) {
  const names = [...t.files.keys()], www = t.dirs.has('www') ? await t.dirs.get('www').open() : null;
  let packed = false;
  for (const d of [t, www]) {
    const entry = d?.files.get('hardrpg-packed.json');
    if (entry || d?.files.has('hardrpg.pak')) packed = true;
    // Check the declared size before inflating a ZIP entry and the actual file for folder handles.
    const limit = 8 << 20;
    if (!entry || entry.size > limit) continue;
    try {
      const file = await entry.file();
      if (file.size > limit) continue;
      return PACKED + packingDetails(JSON.parse(await file.text()));
    } catch { /* An unreadable report still marks a packed game. */ }
  }
  if (packed) return PACKED + packingDetails(null);
  for (const d of [www, t]) {
    if (!d?.files.has('index.html')) continue;
    const js = d.dirs.has('js'), data = d.dirs.has('data');
    if (js && data) return 'game';
    const part = js ? await d.dirs.get('js').open() : data ? await d.dirs.get('data').open() : null;
    if (part && ['rpg_core.js', 'rmmz_core.js', 'system.json'].some(n => part.files.has(n))) return `not complete: the ${js ? 'data' : 'js'} folder is missing`;
  }
  const data = t.dirs.has('data') ? await t.dirs.get('data').open() : null;
  if (names.some(n => n.endsWith('.wolf')) || data?.dirs.has('basicdata') || [...data?.files.keys() || []].some(n => n.endsWith('.wolf'))) return 'game';
  if (names.includes('rpg_rt.ldb')) return names.includes('rpg_rt.lmt') ? 'game' : 'not complete: RPG_RT.lmt is missing';
  if (['player.dat', 'mapchip.dat', 'palet.dat'].every(n => names.includes(n))) return 'game';
  if (t.dirs.has('dat_rpg') && t.dirs.has('dat_map') && (await t.dirs.get('dat_rpg').open()).files.has('player.dat')) return 'game';
  for (const n of names) {
    const ext = n.includes('.') ? n.slice(n.lastIndexOf('.')) : '';
    if (PC98_DISK_EXTS.has(ext)) {
      const fat = await Pc98Fat.open(await t.files.get(n).file());
      if (fat && await fat.findDante()) return 'game';
    }
  }
  for (const n of names.filter(n => n.endsWith('.ini'))) {
    const raw = new Uint8Array(await (await t.files.get(n).file()).slice(0, 4096).arrayBuffer()).filter(b => b);
    const s = new TextDecoder('latin1').decode(raw).toLowerCase(), rgss = s.includes('[game]') && (s.includes('rgss') || s.includes('scripts='));
    const has = names.some(n => /\.rgss(ad|2a|3a)$/.test(n)) || [...data?.files.keys() || []].some(n => /\.r[xv]data2?$/.test(n));
    if (rgss || n === 'game.ini' && has) return has ? 'game' : 'not complete: the game data is missing';
  }
  if (t.dirs.has('renpy')) return 'Ren’Py, which cannot be packed';
  if (names.some(n => n.endsWith('.xp3'))) return 'Kirikiri, which cannot be packed';
  if (names.includes('unityplayer.dll')) return 'Unity, which cannot be packed';
  if (names.includes('package.nw')) return 'not possible: its files are inside package.nw';
  if (t.dirs.has('resources') && (await t.dirs.get('resources').open()).files.has('app.asar')) return 'not possible: its files are inside resources/app.asar';
  return null;
}

// Returns {games: [{tree, path}], others: [{path, why}]}. A folder with nothing in it is named when its neighbours hold games.
export async function findGames(tree, onLook = () => {}, signal) {
  const games = [], others = [];
  const walk = async (t, path, depth) => {
    signal?.throwIfAborted();
    onLook();
    const what = await identify(t);
    if (what === 'game') return games.push({ tree: t, path });
    if (what) return others.push({ path, why: what });
    if (depth === DEEP) return 0;
    let n = 0;
    const empty = [];
    for (const [name, d] of [...(t.children || t.dirs)].sort((a, b) => a[0] < b[0] ? -1 : 1)) {
      const low = name.toLowerCase();
      if (low === OURS || low.startsWith('.') || low === 'node_modules') continue;
      const p = `${path}/${d.name}`, before = games.length + others.length;
      await walk(await d.open(), p, depth + 1);
      const found = games.length + others.length - before;
      if (!found) empty.push({ path: p, why: NOTHING });
      n += found;
    }
    if (n) others.push(...empty);
    return n;
  };
  await walk(tree, tree.name, 0);
  if (!games.length && !others.length) others.push({ path: tree.name, why: NOTHING });
  return { games, others };
}
