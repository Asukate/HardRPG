// What a game is and what may be done to each of its files: the rules of tools/packer/hrpack.py.
// Copyright (C) 2026 Asukate - GNU General Public License v3.
import { PC98_DISK_EXTS, PC98_DOS_JUNK, Pc98Fat, dxaMembers, isEncrypted, mvKeyMatches, mvOpen, rgssCrypt, rgssMembers } from './formats.js';
import { heads } from './zip.js';

export const PICTURES = new Set(['.png', '.png_', '.rpgmvp', '.jpg', '.jpeg', '.bmp', '.webp']);
const SOUNDS = new Set(['.ogg', '.ogg_', '.rpgmvo', '.wav', '.mp3', '.mp3_']);
const ALL_SOUNDS = new Set([...SOUNDS, '.mid', '.midi', '.wma', '.m4a', '.m4a_', '.rpgmvm']);
// Opened by other libraries than the runtimes' own file layer: these need a real file.
const VIDEOS = 'webm mp4 ogv avi wmv mpg mpeg mkv mov m4v';
const BY_PATH = new Set(('ttf otf ttc woff woff2 ' + VIDEOS).split(' ').map(ext => '.' + ext));
export const BIG = 256 * 2 ** 20;
// The PC player of an MV/MZ game, next to index.html or one folder above www.
const PLAYER = /(nw(_elf)?\.dll|node\.dll|ffmpeg(sumo)?\.dll|lib(egl|glesv2)\.dll|d3dcompiler_\d+\.dll|vk_swiftshader.*|vulkan-1\.dll|dxcompiler\.dll|dxil\.dll|(resources|nw_\w+)\.pak|icudtl\.dat|natives_blob\.bin|(v8_context_)?snapshot(_blob)?\.bin|v8_context_snapshot\.bin|notification_helper\.exe|credits\.html|debug\.log|pdf\.dll|libexif\.dll|natives_blob\.bin|chromedriver\.exe|nwjc\.exe|payload\.exe)$/i;
const PLAYER_DIRS = new Set(['locales', 'swiftshader', 'pnacl']);
const SHEETS = ['tilesets', 'autotiles', 'characters', 'system', 'animations', 'sv_actors', 'faces', 'face', 'icons', 'iconset',
  'windowskins', 'enemies', 'sv_enemies', 'battlers', 'sheet'];
// Pictures the game only draws may go to the Vita's graphics chip as GPU blocks (encode.cpp); scripts read or copy these.
const READ = ['characters', 'system', 'face', 'icon', 'windowskins'];
const RGSS_DRAWN = new Set(['pictures', 'battlebacks1', 'battlebacks2', 'battlebacks', 'battlers']);
const RGSS_CG_DIRS = new Set(['pictures', 'parallaxes', 'battlebacks1', 'battlebacks2', 'battlebacks', 'panoramas', 'fogs', 'picture']);
const KIND = {};
for (const [kind, list] of Object.entries({ sound: 'wav mp3 mid wma m4a', video: VIDEOS, data: 'json rvdata2 rxdata rvdata js txt lmu ldb lmt mps dat',
  picture: 'xyz', fonts: 'ttf otf', 'Windows files': 'exe dll' })) for (const e of list.split(' ')) KIND['.' + e] = kind;

export const baseName = p => p.slice(p.lastIndexOf('/') + 1);
export function suffix(p) {
  const n = baseName(p), i = n.lastIndexOf('.');
  return i > 0 && i < n.length - 1 ? n.slice(i).toLowerCase() : '';
}
export function kindOf(rel) {
  const e = suffix(rel);
  return PICTURES.has(e) ? 'picture' : SOUNDS.has(e) ? 'sound' : KIND[e] || 'other';
}
export const isMusic = rel => SOUNDS.has(suffix(rel));
export const isSfxPath = rel => ['se', 'sound', 'me'].some(d => ('/' + rel.toLowerCase().replaceAll('\\', '/')).includes('/' + d + '/'));

// A saved game or its settings, by the names the engines and games use.
export function isSave(rel) {
  const parts = rel.toLowerCase().split('/'), name = parts.at(-1), top = parts[0] === 'www' ? parts.slice(1) : parts;
  return /^(save.*\.r[xv]data2?|save\d+\.lsd|savedata\.\d+|.*\.(rpgsave|rmmzsave|sav))$/.test(name) ||
    (top.length === 1 && /^[^.]*save[^.]*(\.(r[xv]data2?|dat|sav|bak|lsd))?$/.test(top[0])) ||
    (top.length > 1 && /^(saves?(files?|_.*)?|userdata)$/.test(top[0])) ||
    (top.length > 2 && top[0] === 'data' && top[1] === 'save') ||
    (top.length === 2 && /^backups?$/.test(top[0]) && /\.r[xv]data2?$/.test(top[1]));
}
// The short texts in a Ruby data file, in lower case, up to their first dot.
function marshalStrings(data) {
  const out = new Set(), text = new TextDecoder('utf-8', { fatal: true });
  for (let i = 0; i + 1 < data.length; ++i) if (data[i] === 34 && data[i + 1] >= 6 && data[i + 1] < 128) {
    try { out.add(text.decode(data.subarray(i + 2, i + data[i + 1] - 3)).toLowerCase().split('.')[0]); } catch { /* other bytes */ }
    ++i;
  }
  out.delete('');
  return out;
}

export class NotAGame extends Error {}

async function readText(f) {
  if (!f) return null;
  return new TextDecoder().decode(await (await f.file()).arrayBuffer());   // drops a BOM
}
async function readJson(f) {
  try { return JSON.parse(await readText(f)); } catch { return null; }
}

export class Game {
  // files: [{path, size, file()}]; name: the folder's name
  // onRead(files done, of): may throw to stop
  static async open(name, files, onRead = () => {}, signal) {
    const g = new Game();
    g.name = g.title = name;
    g.files = files;
    const have = new Map(files.map(f => [f.path.toLowerCase(), f])), dirs = new Set();
    g.have = have;
    for (const p of have.keys()) for (let i = p.indexOf('/'); i >= 0; i = p.indexOf('/', i + 1)) dirs.add(p.slice(0, i));
    const tops = [...new Set(files.filter(f => f.path.includes('/')).map(f => f.path.slice(0, f.path.indexOf('/'))))].sort();
    const at = (d, x) => (d ? d + '/' : '') + x;
    const page = ['www', '', ...tops.map(t => t + '/www'), ...tops].find(d => {
      const l = d.toLowerCase();
      return have.has(at(l, 'index.html')) && dirs.has(at(l, 'js')) && dirs.has(at(l, 'data'));
    });
    g.isWeb = page !== undefined;
    g.danteDisk = null;
    let home = page;
    if (!g.isWeb) {
      const bases = ['', ...tops];
      // 1. WolfRPG (checked before RGSS because WolfRPG games also ship a Game.ini)
      const wolfHome = bases.find(d => {
        const l = d.toLowerCase(), pref = l ? l + '/' : '';
        return [...have.keys()].some(p => p.startsWith(pref) && p.endsWith('.wolf') && p.slice(pref.length).split('/').length <= 2) ||
          dirs.has(at(l, 'data/basicdata'));
      });
      // 2. EasyRPG (2000/2003)
      const easyHome = wolfHome === undefined ? bases.find(d => {
        const l = d.toLowerCase();
        return have.has(at(l, 'rpg_rt.ldb')) && have.has(at(l, 'rpg_rt.lmt'));
      }) : undefined;
      if (wolfHome !== undefined) {
        home = wolfHome; g.engine = 'WolfRPG';
      } else if (easyHome !== undefined) {
        home = easyHome; g.engine = '2000/2003';
      } else {
        // 3. RGSS (XP / VX / VX Ace)
        for (const f of files.filter(f => suffix(f.path) === '.ini' && f.path.split('/').length <= 2).sort((a, b) => a.path.split('/').length - b.path.split('/').length)) {
          const raw = new Uint8Array(await (await f.file()).slice(0, 4096).arrayBuffer()).filter(b => b);
          const t = new TextDecoder('latin1').decode(raw).toLowerCase();
          if (baseName(f.path).toLowerCase() !== 'game.ini' && !(t.includes('[game]') && (t.includes('rgss') || t.includes('scripts=')))) continue;
          home = f.path.includes('/') ? f.path.slice(0, f.path.indexOf('/')) : '';
          g.engine = /rgss3|rvdata2/.test(t) ? 'VX Ace' : /rgss2|rvdata/.test(t) ? 'VX' : 'XP';
          break;
        }
      }
      // 4. OpenDT (Dante 98 loose folder or PC-98 FAT disk image)
      if (home === undefined) {
        const danteLoose = bases.find(d => {
          const l = d.toLowerCase();
          return (have.has(at(l, 'player.dat')) && have.has(at(l, 'mapchip.dat')) && have.has(at(l, 'palet.dat'))) ||
            (have.has(at(l, 'dat_rpg/player.dat')) && dirs.has(at(l, 'dat_map')));
        });
        if (danteLoose !== undefined) {
          home = danteLoose; g.engine = 'Dante 98';
        } else {
          const disks = files.filter(f => PC98_DISK_EXTS.has(suffix(f.path)) && f.path.split('/').length <= 2)
            .sort((a, b) => a.path.split('/').length - b.path.split('/').length);
          for (const df of disks) {
            const blob = await df.file(), fat = await Pc98Fat.open(blob);
            const found = fat && await fat.findDante();
            if (found) {
              home = ''; g.engine = 'Dante 98';
              g.danteDisk = { file: df, fat, ...found };
              break;
            }
          }
        }
      }
      if (home === undefined) throw new NotAGame();
    }
    g.isRgss = ['XP', 'VX', 'VX Ace'].includes(g.engine);
    g.prefix = home ? home + '/' : '';
    if (files.some(f => ['hardrpg.pak', 'hardrpg-packed.json'].includes(f.path.slice(g.prefix.length).toLowerCase()))) g.packed = true;
    g.shown = 1; g.decoded = new Set();
    if (g.isWeb) {
      const mine = p => have.get((g.prefix + p).toLowerCase());
      g.engine = mine('js/rmmz_core.js') ? 'MZ' : 'MV';
      const system = await readText(mine('data/System.json')) || '';
      const m = /"encryptionKey"\s*:\s*"([0-9a-fA-F]{32})"/.exec(system);
      g.key = m ? Uint8Array.from(m[1].match(/../g), h => parseInt(h, 16)) : null;
      let s = null;
      try { s = JSON.parse(system); } catch { /* the rules below have defaults */ }
      if (s?.gameTitle) g.title = String(s.gameTitle);
      const plugins = await readText(mine('js/plugins.js'));
      g.screen = Game.screenOf(s, plugins); g.decoded = Game.decodedOf(plugins);
      g.shown = Math.min(1, 960 / g.screen[0], 544 / g.screen[1]);
      g.events = files.filter(f => f.path.startsWith(g.prefix + 'data/') && /^(Map\d+|CommonEvents|Troops)\.json$/.test(f.path.slice(g.prefix.length + 5)));
      g.view = Math.min(960 / g.screen[0], 544 / g.screen[1]);
      g.needsKey = !g.key && files.some(f => ['.rpgmvp', '.rpgmvo', '.png_', '.ogg_'].includes(suffix(f.path)));
    } else {
      g.key = null; g.needsKey = false;
      g.screen = g.engine === 'XP' ? [640, 480] : g.engine === '2000/2003' ? [320, 240] : g.engine === 'Dante 98' ? [640, 400] : [544, 416];
      g.view = Math.min(960 / g.screen[0], 544 / g.screen[1]);
    }
    for (const f of files) {
      const local = f.path.toLowerCase();
      if (local === 'not finished.txt' || (local.startsWith(g.prefix.toLowerCase()) && /^hardrpg\.p\d+$/i.test(local.slice(g.prefix.length))))
        throw new Error(f.path + ' is reserved for packing. Rename it or select the original game.');
    }
    await g.sort(onRead, signal);
    return g;
  }

  // Validates and applies a user-provided 32-hex encryption key for encrypted MV/MZ games without readable System.json.
  async applyKey(hex) {
    const clean = String(hex || '').trim().replace(/\s+/g, '');
    if (!clean) { this.key = null; return { ok: true, cleared: true }; }
    if (!/^[0-9a-fA-F]{32}$/.test(clean)) return { ok: false, error: 'Key must be 32 hexadecimal characters (0-9, a-f).' };
    const candidate = Uint8Array.from(clean.match(/../g), h => parseInt(h, 16));
    const sample = this.files.find(f => ['.rpgmvp', '.rpgmvo', '.png_', '.ogg_'].includes(suffix(f.path)));
    if (sample) {
      const raw = new Uint8Array(await (await sample.file()).slice(0, 32).arrayBuffer());
      if (isEncrypted(raw) && !mvKeyMatches(raw, candidate))
        return { ok: false, error: `That key does not match ${sample.path}.` };
    }
    this.key = candidate;
    return { ok: true };
  }

  // Pictures that an animated PNG plugin is told to open: it decodes them itself, still ones too, and stops at anything but a PNG.
  static decodedOf(plugins) {
    const out = new Set();
    try {
      for (const p of JSON.parse(plugins.slice(plugins.indexOf('['), plugins.lastIndexOf(']') + 1))) if (p.status && /apng/i.test(p.name))
        for (const v of Object.values(p.parameters || {})) for (const m of String(v).matchAll(/FileName[\\"]*\s*:[\\"\s]*([^\\"]+)/g)) out.add(m[1].split('/').at(-1).toLowerCase());
    } catch { /* no readable plugin list */ }
    return out;
  }

  static screenOf(system, plugins) {
    const int = v => typeof v === 'number' ? Math.trunc(v) : /^\s*[+-]?\d+\s*$/.test(v) ? parseInt(v, 10) : NaN;
    let [w, h] = [816, 624];
    const a = system?.advanced || {}, x = int(a.screenWidth ?? w), y = int(a.screenHeight ?? h);
    if (x > 0 && y > 0) [w, h] = [x, y];
    try {
      for (const p of JSON.parse(plugins.slice(plugins.indexOf('['), plugins.lastIndexOf(']') + 1))) {
        if (!p.status) continue;
        const q = Object.fromEntries(Object.entries(p.parameters || {}).map(([k, v]) => [k.toLowerCase().replaceAll(' ', ''), v]));
        for (const [i, j] of [['screenwidth', 'screenheight'], ['gamewidth', 'gameheight'], ['画面宽度', '画面高度']]) {
          const [x, y] = [int(q[i]), int(q[j])];
          if (x >= 320 && y >= 240) [w, h] = [x, y];
        }
      }
    } catch { /* no readable plugin list */ }
    return [w, h];
  }

  // Why the game never opens this file on the Vita, or null.
  dropped(rel) {
    const parts = rel.split('/'), name = parts.at(-1), low = name.toLowerCase();
    if (parts.slice(0, -1).includes('.git')) return 'version control';
    if (parts.includes('__MACOSX') || ['thumbs.db', 'desktop.ini', '.ds_store'].includes(low) || low.endsWith('.pdb')) return 'system leftovers';
    if (name.startsWith('._') && name.length > 2) {
      const parent = rel.includes('/') ? rel.slice(0, rel.lastIndexOf('/') + 1) : '';
      if (this.have.has((parent + name.slice(2)).toLowerCase())) return 'system leftovers';
    }
    if (/\.(lnk|url|scf|local)$/i.test(name)) return 'Windows shortcuts';   // a browser may not write these
    if (this.isWeb) {
      const home = this.prefix.slice(0, -1), bases = home ? [home, home.includes('/') ? home.slice(0, home.lastIndexOf('/')) : ''] : [''];
      for (const b of bases) {
        if (b && !rel.startsWith(b + '/')) continue;
        const p = rel.slice(b ? b.length + 1 : 0).split('/');
        if ((p.length === 1 && (PLAYER.test(name) || /\.exe(\.bak)?$/.test(low))) || (p.length > 1 && PLAYER_DIRS.has(p[0].toLowerCase()))) return 'PC player';
      }
      const m = /^(.*)\.(m4a|rpgmvm|m4a_)$/i.exec(rel);
      if (m && ['.ogg', '.rpgmvo', '.ogg_'].some(e => this.have.has((m[1] + e).toLowerCase()))) return 'second copy of the sound';
    } else if (this.isRgss && /\.rgss(ad|2a|3a)\.(old|bak|orig)$/i.test(name)) return 'old archive';
    else if (this.engine === '2000/2003' && ['rpg_rt.exe', 'harmony.dll', 'oldharmony.dll', 'ultimate_rt_eb.dll'].includes(low)) return 'Windows player';
    else if (this.engine === 'WolfRPG' && /\.(exe|dll|msi|bak)$/i.test(low)) return 'Windows player';
    else if (this.engine === 'Dante 98') {
      if (this.danteDisk) return 'PC emulator / disk image';
      if (low !== 'rpg.exe' && /\.(exe|dll|pdf|chm)$/i.test(low)) return 'PC emulator / docs';
      if (PC98_DOS_JUNK.has(low)) return 'MS-DOS system file';
    }
    return null;
  }

  // Files only the runtime's own file layer reads; the launcher and the players read the rest. null: goes by the first bytes, see soundInContainer.
  inContainer(f) {
    if (!this.isWeb && !this.isRgss) return false;
    if (!f.path.startsWith(this.prefix)) return false;
    const local = f.path.slice(this.prefix.length), p = local.toLowerCase().split('/'), e = suffix(local), stem = p.at(-1).split('.')[0];
    if (p.length < 2 || isSave(local) || BY_PATH.has(e) || (p.length === 2 && ['.exe', '.dll', '.ini', '.bat', '.so'].includes(e)) || f.size >= BIG) return false;
    const bgm = p[0] === 'audio' && p[1] === 'bgm' && (this.music.has(stem) || stem.includes('title'));   // the launcher plays the title music
    if (!this.isWeb)
      // The launcher tells the games apart by their system data, and shows their title pictures.
      return !(bgm || ['mkxp', 'steam_settings'].includes(p[0]) || (p[0] === 'data' && p.length === 2 && ['system', 'scripts'].includes(stem)) ||
        (p[0] === 'graphics' && ((p[1].startsWith('titles') && p.length === 3) || p.at(-1).startsWith('title'))));
    if (ALL_SOUNDS.has(e)) {
      if (bgm) return false;
      return null;
    }
    return p.at(-1) !== 'system.json' && !['fonts', 'movies', 'icon'].includes(p[0]) && (p[0] !== 'js' || (p[1] === 'plugins' && p.length > 2)) &&
      !(p[0] === 'img' && ['titles1', 'titles2'].includes(p[1]) && (!this.titles.size || this.titles.has(stem)));
  }

  soundInContainer(f, raw) {
    const h = mvOpen(raw, this.key)[0], is = (s, d = h) => [...s].every((c, i) => d[i] === c.charCodeAt(0));
    if (is('RPGMV') && is('\x01vorbis', raw.subarray(44))) return true;   // the runtime finds the key, this tool does not
    // What plays a sound goes by its contents, and only these two can start in the middle of a container.
    return is('OggS') || (['.mp3', '.mp3_'].includes(suffix(f.path)) && (is('ID3') || (h[0] === 255 && h[1] >= 224)));
  }

  // The music the system data names (title, battle and so on), by the start of its file name.
  async systemMusic() {
    if (this.isWeb) {
      const name = (await readJson(this.have.get((this.prefix + 'data/System.json').toLowerCase())))?.titleBgm?.name;
      return new Set(name == null ? [] : [String(name).toLowerCase().split('.')[0]]);
    }
    const system = /^data\/system\.r[xv]data2?$/i;
    const loose = this.files.filter(f => f.path.startsWith(this.prefix) && system.test(f.path.slice(this.prefix.length))).sort((a, b) => a.path < b.path ? -1 : 1)[0];
    if (loose) return marshalStrings(new Uint8Array(await (await loose.file()).arrayBuffer()));
    for (const a of this.archives) for (const f of a.items) if (system.test(f.path))
      return marshalStrings(rgssCrypt(new Uint8Array(await (await f.file()).arrayBuffer()), f.member.key));
    return new Set();
  }

  // A file beside www that is there once more inside it.
  async twin(f) {
    if (!this.isWeb || !this.prefix || f.path.startsWith(this.prefix)) return false;
    const home = this.prefix.slice(0, -1), top = home.includes('/') ? home.slice(0, home.lastIndexOf('/') + 1) : '';
    const other = f.path.startsWith(top) && this.byPath.get(this.prefix + f.path.slice(top.length));
    if (!other || other.size !== f.size || f.size >= BIG) return false;
    const [a, b] = await Promise.all([f, other].map(async x => new Uint8Array(await (await x.file()).arrayBuffer())));
    return a.every((c, i) => c === b[i]);
  }

  // items: what gets packed, {path, size, file(), from?: {archive, member}}; drop: what is left out
  async sort(onRead, signal) {
    this.loose = []; this.inside = []; this.archives = []; this.drop = [];
    this.byPath = new Map(this.files.map(f => [f.path, f]));
    if (this.danteDisk) {
      const { fat, cluster } = this.danteDisk;
      for (const f of this.files) this.drop.push({ ...f, why: this.dropped(f.path) || 'PC emulator / disk image' });
      const extracted = await fat.walkFiles(cluster);
      this.loose = extracted.map(e => ({ path: e.path, size: e.size, fat: { fat, cluster: e.cluster },
        file: async () => new Blob([e.size ? await fat.readChain(e.cluster, e.size) : new Uint8Array(0)]) }));
      this.items = [...this.loose];
      onRead(this.files.length, this.files.length);
      return;
    }
    // Linux can hold Tilesets.rxdata next to tilesets.rxdata; Windows and the Vita have one file for both: the newest.
    const names = new Map();
    for (const f of this.files) names.set(f.path.toLowerCase(), [...names.get(f.path.toLowerCase()) || [], f]);
    const older = new Set();
    for (const same of names.values()) if (same.length > 1) {
      const dates = await Promise.all(same.map(async f => f.date ?? (await f.file()).lastModified ?? 0));
      const last = dates.indexOf(Math.max(...dates));
      same.forEach((f, i) => { if (i !== last) older.add(f); });
    }
    const rest = [];
    for (const f of this.files) {
      signal?.throwIfAborted();
      const why = this.dropped(f.path) || (older.has(f) ? 'older file of the same name' : null) || (await this.twin(f) ? 'second copy beside www' : null);
      if (why) this.drop.push({ ...f, why });
      else if (this.isRgss && /\.rgss(ad|2a|3a)$/i.test(f.path)) {
        const blob = await (f.unchecked || f.file)();   // packing checks it: reading all of it here takes minutes on a phone
        let a;
        try { a = await rgssMembers(blob, f.unchecked ? 1 << 20 : undefined); } catch (e) { throw new Error(`${f.path}: ${e.message}`); }
        this.archives.push({ kind: 'rgss', path: f.path, size: f.size, check: f.unchecked && f.file, version: a.version, members: a.members, items: a.members.map(m => ({
          path: m.name, size: m.size, member: m, file: async () => blob.slice(m.offset, m.offset + m.size) })) });
      } else if (this.engine === 'WolfRPG' && suffix(f.path) === '.wolf') {
        const blob = await (f.unchecked || f.file)();
        const a = await dxaMembers(blob);
        if (a?.members.length) {
          this.archives.push({ kind: 'wolf', path: f.path, size: f.size, check: f.unchecked && f.file, members: a.members, items: a.members.map(m => ({
            path: m.name, size: m.size, wolf: m, file: async () => blob.slice(m.offset, m.offset + m.storedSize) })) });
        } else rest.push(f);
      } else rest.push(f);
    }
    signal?.throwIfAborted();
    this.music = (this.isWeb || this.isRgss) ? await this.systemMusic() : new Set();
    const s = this.isWeb && await readJson(this.have.get((this.prefix + 'data/System.json').toLowerCase()));
    this.titles = new Set(s ? ['title1Name', 'title2Name'].map(k => String(s[k] || '').toLowerCase().split('.')[0]) : []);
    const goes = new Map(rest.map(f => [f, this.inContainer(f)])), sounds = rest.filter(f => goes.get(f) === null);
    let done = this.files.length - sounds.length;
    onRead(done, this.files.length);
    await heads(sounds, 64, (f, raw) => { goes.set(f, this.soundInContainer(f, raw)); onRead(++done, this.files.length); });
    for (const f of rest) (goes.get(f) ? this.inside : this.loose).push(f);
    this.items = [...this.loose, ...this.inside, ...this.archives.flatMap(a => a.items)];
  }

  audioAllowed(ext) {
    if (!SOUNDS.has(ext)) return false;
    if (this.isWeb && (ext === '.mp3' || ext === '.mp3_')) return false;
    return true;
  }

  // What a worker needs to know to convert one file.
  task(f, level) {
    const sound = level === 'custom' ? this.custom.sound : level;
    if (level === 'custom') level = this.custom.pictures;
    const small = level === 'small', ext = suffix(f.path);
    const low = f.path.toLowerCase(), folders = low.split('/').slice(0, -1), stem = baseName(f.path).split('.')[0];
    // Read by the launcher, or by the Essentials natives straight from the PNG.
    const plain = low.includes('/titles') || low.startsWith('icon/') || low.includes('/icon/') || (this.isRgss && low.includes('/tilesets/')) ||
      this.decoded.has(baseName(low).replace(/\.[^.]*$/, ''));
    let shrink = null;
    const nonSheet = !folders.some(d => SHEETS.some(s => d.includes(s))) && !/^[$!]/.test(stem) && !/sheet|_\d+x\d+$|\[\d+[x,-]\d+\]/i.test(stem);
    if (small && nonSheet) {
      if (this.isWeb && this.shown < 0.96 && !this.zoomed?.has(stem.toLowerCase()))
        shrink = { shown: this.shown, screen: this.screen,
          known: folders.some(d => ['pictures', 'parallaxes', 'battlebacks1', 'battlebacks2', 'titles1', 'titles2'].includes(d)) };
      else if ((this.isRgss || this.engine === 'WolfRPG') && folders.some(d => RGSS_CG_DIRS.has(d)))
        shrink = { vitaCap: true };
    }
    const audioMode = this.audioAllowed(ext) ? MODES[sound] : 0;
    const isEasy = this.engine === '2000/2003';
    const baseNoExt = ext ? f.path.slice(0, -ext.length) : f.path;
    const canRenameOgg = isEasy && ext !== '.ogg' && !this.have.has((baseNoExt + '.ogg').toLowerCase());
    const canRenamePng = isEasy && ext === '.bmp' && !this.have.has((baseNoExt + '.png').toLowerCase());
    const localLow = f.path.startsWith(this.prefix) ? f.path.slice(this.prefix.length).toLowerCase() : '';
    const minifyJson = this.isWeb && ext === '.json' && localLow.startsWith('data/') && localLow !== 'data/system.json';
    const optimizeFont = ext === '.ttf' ? (this.isWeb ? 2 : 1) : 0;
    const drawn = (this.isWeb && folders.includes('img') && !folders.some(d => READ.some(s => d.includes(s)))) ||
      (this.isRgss && folders.includes('graphics') && folders.some(d => RGSS_DRAWN.has(d)));
    return { type: 'convert', engine: this.engine, kind: kindOf(f.path), picture: PICTURES.has(ext), raw: !this.isWeb || ALL_SOUNDS.has(ext),
      music: this.audioAllowed(ext), audioMode, isSfx: isSfxPath(f.path), small, plain, shrink, canRenameOgg, canRenamePng,
      minifyJson, optimizeFont,
      mode: plain ? 0 : MODES[level], drawn,
      gameKey: this.key, shown: this.shown, crypt: f.member ? f.member.key : null,
      wolf: f.wolf ? { size: f.wolf.size, fkey: f.wolf.fkey, press: f.wolf.press, huff: f.wolf.huff } : null };
  }
}

// How far pictures may go (encode.cpp): untouched, the fine detail kept, or as small as possible.
export const MODES = { lossless: 0, balanced: 4, small: 3 };
export const LEVELS = Object.keys(MODES);

// The size a large picture has on the Vita, or [0, 0] to keep it full size.
export function storedSize(r, w, h) {
  if (!r || w * h < 262144 || Math.max(w, h) < 512) return [0, 0];
  if (r.vitaCap) {
    if (w <= 960 && h <= 544) return [0, 0];
    const s = Math.min(960 / w, 544 / h);
    return [Math.max(1, Math.ceil(w * s)), Math.max(1, Math.ceil(h * s))];
  }
  const [sw, sh] = r.screen;
  if (!r.known && !(0.9 * sw <= w && 0.9 * sh <= h && w <= 2 * sw && h <= 2 * sh)) return [0, 0];
  const s = Math.min(r.shown, 2048 / w, 2048 / h);
  return [Math.max(1, Math.ceil(w * s)), Math.max(1, Math.ceil(h * s))];
}
// Pictures an event shows larger than 100%: these keep their full size.
export function zoomedPictures(json, out) {
  const isObject = x => x !== null && typeof x === 'object' && !Array.isArray(x);
  const walk = (node, shown) => {
    if (Array.isArray(node)) {
      const here = node.length && isObject(node[0]) && 'code' in node[0] ? new Map() : shown;
      for (const x of node) walk(x, here);
    } else if (isObject(node)) {
      const p = node.parameters;
      if ((node.code === 231 || node.code === 232) && Array.isArray(p) && p.length >= 8) {
        if (node.code === 231) shown.set(p[0], String(p[1]).toLowerCase());
        if ([p[6], p[7]].some(v => typeof v === 'number' && Math.abs(v) > 100) && shown.has(p[0])) out.add(shown.get(p[0]));
      } else for (const x of Object.values(node)) if (x !== null && typeof x === 'object') walk(x, shown);
    }
  };
  walk(json, new Map());
}
