// Finds the games in a folder. The same rules as find_games in ../hrpack.py.
// Copyright (C) 2026 Asukate - GNU General Public License v3.
import { PC98_DISK_EXTS, Pc98Fat } from './formats.js';

const DEEP = 4, OURS = 'hardrpg packed';
const PACKED = 'already packed for HardRPG', NOTHING = 'no supported RPG game in it';

// 'game', a reason why it cannot be packed, or null when the folder says nothing by itself. Looks at names and the ini only.
export async function identify(t) {
  const names = [...t.files.keys()], www = t.dirs.has('www') ? await t.dirs.get('www').open() : null;
  for (const d of [t, www]) if (d?.files.has('hardrpg.pak') || d?.files.has('hardrpg-packed.json')) return PACKED;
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
