"""Static map dependency analyzer and BFS volume-locality ranker for HardRPG.

Analyzes MV/MZ JSON databases and RGSS (XP/VX/VX Ace) Marshal databases at pack
time to produce a compact optional ``hardrpg-manifest.json`` inside hardrpg.pak
and a co-access BFS file ordering for hardrpg.p00.
"""

import collections
import json
import re
import struct
from pathlib import Path

MAP_JSON_RE = re.compile(r'^data/map(\d{3,4})\.json$', re.I)
MAP_RGSS_RE = re.compile(r'^data/map(\d{3,4})\.(rvdata2|rvdata|rxdata)$', re.I)


# ---- Minimal pure-Python Ruby Marshal 4.8 reader (read-only, for RPG Maker DB) ----

class _MarshalReader:
    """Decodes Ruby Marshal 4.8 streams enough to inspect RPG::System,
    RPG::Tileset, RPG::Map, RPG::Event, and RPG::EventCommand."""

    def __init__(self, data: bytes):
        self.d = data
        self.n = len(data)
        self.pos = 0
        self.syms = []
        self.objs = []

    def _u8(self) -> int:
        b = self.d[self.pos]
        self.pos += 1
        return b

    def _bytes(self, n: int) -> bytes:
        out = self.d[self.pos:self.pos + n]
        if len(out) != n:
            raise ValueError('truncated marshal')
        self.pos += n
        return out

    def _int(self) -> int:
        c = self._u8()
        if c >= 128:
            c -= 256
        if c == 0:
            return 0
        if 5 <= c <= 127:
            return c - 5
        if -128 <= c <= -5:
            return c + 5
        if c > 0:
            v = 0
            for i in range(c):
                v |= self._u8() << (8 * i)
            return v
        n = -c
        v = -1
        for i in range(n):
            v = (v & ~(0xff << (8 * i))) | (self._u8() << (8 * i))
        return v

    def _sym(self) -> str:
        t = chr(self._u8())
        if t == ':':
            s = self._bytes(self._int()).decode('utf-8', 'replace')
            self.syms.append(s)
            return s
        if t == ';':
            return self.syms[self._int()]
        raise ValueError(f'expected symbol, got {t!r}')

    def read(self):
        t = chr(self._u8())
        if t == '0':
            return None
        if t == 'T':
            return True
        if t == 'F':
            return False
        if t == 'i':
            return self._int()
        if t == ':':
            s = self._bytes(self._int()).decode('utf-8', 'replace')
            self.syms.append(s)
            return s
        if t == ';':
            return self.syms[self._int()]
        if t == '@':
            idx = self._int()
            return self.objs[idx] if 0 <= idx < len(self.objs) else None
        if t == 'I':
            v = self.read()
            cnt = self._int()
            for _ in range(cnt):
                self._sym()
                self.read()
            return v
        if t == '"':
            raw = self._bytes(self._int())
            s = raw.decode('utf-8', 'replace')
            self.objs.append(s)
            return s
        if t == 'f':
            raw = self._bytes(self._int())
            try:
                v = float(raw.split(b'\0', 1)[0])
            except ValueError:
                v = 0.0
            self.objs.append(v)
            return v
        if t == 'l':
            sign = chr(self._u8())
            words = self._int()
            raw = self._bytes(words * 2)
            v = int.from_bytes(raw, 'little')
            if sign == '-':
                v = -v
            self.objs.append(v)
            return v
        if t == '/':
            raw = self._bytes(self._int())
            self._u8()
            s = raw.decode('utf-8', 'replace')
            self.objs.append(s)
            return s
        if t == '[':
            arr = []
            self.objs.append(arr)
            cnt = self._int()
            for _ in range(cnt):
                arr.append(self.read())
            return arr
        if t in ('{', '}'):
            d = {}
            self.objs.append(d)
            cnt = self._int()
            for _ in range(cnt):
                k = self.read()
                v = self.read()
                try:
                    d[k] = v
                except TypeError:
                    pass
            if t == '}':
                self.read()  # default value
            return d
        if t == 'o':
            cls = self._sym()
            obj = {'__class__': cls}
            self.objs.append(obj)
            cnt = self._int()
            for _ in range(cnt):
                k = self._sym()
                obj[k] = self.read()
            return obj
        if t == 'u':
            cls = self._sym()
            raw = self._bytes(self._int())
            v = ('__user__', cls, len(raw))
            self.objs.append(v)
            return v
        if t == 'U':
            cls = self._sym()
            idx = len(self.objs)
            self.objs.append(None)
            inner = self.read()
            self.objs[idx] = inner
            return inner
        if t == 'e':
            self._sym()
            return self.read()
        if t == 'C':
            self._sym()
            return self.read()
        if t in ('c', 'm', 'M'):
            s = self._bytes(self._int()).decode('utf-8', 'replace')
            self.objs.append(s)
            return s
        if t == 'S':
            cls = self._sym()
            obj = {'__struct__': cls}
            self.objs.append(obj)
            cnt = self._int()
            for _ in range(cnt):
                k = self._sym()
                obj[k] = self.read()
            return obj
        raise ValueError(f'unsupported marshal tag {t!r}')


def load_marshal(data: bytes):
    if len(data) < 2 or data[0] != 4 or data[1] != 8:
        return None
    try:
        r = _MarshalReader(data)
        r.pos = 2
        return r.read()
    except Exception:
        return None


# ---- Path resolution against actual packed files ----

IMAGE_EXTS = {'.png', '.png_', '.rpgmvp', '.jpg', '.jpeg', '.bmp', '.webp'}
AUDIO_EXTS = {'.ogg', '.ogg_', '.rpgmvo', '.wav', '.mp3', '.mp3_', '.m4a', '.m4a_', '.rpgmvm', '.mid', '.midi'}


def _build_lookup(rels):
    """Maps (kind, lowercase path without extension) -> actual relative path in container."""
    by_stem = {}
    for rel in rels:
        low = rel.lower()
        p = Path(low)
        ext = p.suffix
        if ext in IMAGE_EXTS:
            kind = 'img'
        elif ext in AUDIO_EXTS:
            kind = 'aud'
        else:
            continue
        stem = str(p.with_suffix(''))
        key = (kind, stem)
        if key not in by_stem:
            by_stem[key] = rel
    return by_stem


def _resolve(lookup, folder, name, kind='img'):
    if not name or not isinstance(name, str):
        return None
    clean = name.strip().replace('\\', '/').lstrip('/')
    if not clean:
        return None
    p = Path(clean.lower())
    stem = str(p.with_suffix('')) if p.suffix else clean.lower()
    return lookup.get((kind, f'{folder.lower()}/{stem}'))


def _add(dst, seen, path):
    if path and path not in seen:
        seen.add(path)
        dst.append(path)


def _walk_mv_commands(cmds, lookup, imgs, img_seen, bgms, bgm_seen, next_maps):
    if not isinstance(cmds, list):
        return
    for cmd in cmds:
        if not isinstance(cmd, dict):
            continue
        code = cmd.get('code')
        params = cmd.get('parameters') or []
        if code == 201 and len(params) >= 2 and params[0] == 0 and isinstance(params[1], int) and params[1] > 0:
            next_maps.add(params[1])
        elif code == 231 and len(params) >= 2 and isinstance(params[1], str):
            _add(imgs, img_seen, _resolve(lookup, 'img/pictures', params[1]))
        elif code == 241 and len(params) >= 1 and isinstance(params[0], dict):
            _add(bgms, bgm_seen, _resolve(lookup, 'audio/bgm', params[0].get('name'), 'aud'))
        elif code == 283 and len(params) >= 2:
            _add(imgs, img_seen, _resolve(lookup, 'img/battlebacks1', params[0]))
            _add(imgs, img_seen, _resolve(lookup, 'img/battlebacks2', params[1]))
        elif code == 284 and len(params) >= 1:
            _add(imgs, img_seen, _resolve(lookup, 'img/parallaxes', params[0]))


def _build_mv_manifest(engine, rels, read_rel):
    lookup = _build_lookup(rels)
    by_low = {r.lower(): r for r in rels}

    def load_json(low_name):
        actual = by_low.get(low_name)
        if not actual:
            return None
        try:
            raw = read_rel(actual)
            return json.loads(raw.decode('utf-8-sig'))
        except Exception:
            return None

    sys_data = load_json('data/system.json')
    if not isinstance(sys_data, dict):
        return None
    start_map = int(sys_data.get('startMapId') or 1)
    startup, st_seen = [], set()
    for folder, key in (('img/titles1', 'title1Name'), ('img/titles2', 'title2Name'),
                        ('img/battlebacks1', 'battleback1Name'), ('img/battlebacks2', 'battleback2Name')):
        _add(startup, st_seen, _resolve(lookup, folder, sys_data.get(key)))
    for sys_img in ('Window', 'IconSet', 'Shadow1', 'Shadow2', 'States', 'Balloon', 'Weapons1', 'Weapons2', 'Weapons3', 'ButtonSet'):
        _add(startup, st_seen, _resolve(lookup, 'img/system', sys_img))
    if isinstance(sys_data.get('titleBgm'), dict):
        _add(startup, st_seen, _resolve(lookup, 'audio/bgm', sys_data['titleBgm'].get('name'), 'aud'))

    tilesets_raw = load_json('data/tilesets.json')
    tileset_imgs = {}
    if isinstance(tilesets_raw, list):
        for ts in tilesets_raw:
            if isinstance(ts, dict) and isinstance(ts.get('id'), int):
                names = [n for n in (ts.get('tilesetNames') or []) if isinstance(n, str) and n]
                tileset_imgs[ts['id']] = names

    maps_out = {}
    for low, actual in sorted(by_low.items()):
        m = MAP_JSON_RE.match(low)
        if not m:
            continue
        map_id = int(m.group(1))
        mdata = load_json(low)
        if not isinstance(mdata, dict):
            continue
        imgs, img_seen = [], set()
        bgms, bgm_seen = [], set()
        next_maps = set()

        ts_id = mdata.get('tilesetId')
        if isinstance(ts_id, int) and ts_id in tileset_imgs:
            for tn in tileset_imgs[ts_id]:
                _add(imgs, img_seen, _resolve(lookup, 'img/tilesets', tn))
        _add(imgs, img_seen, _resolve(lookup, 'img/parallaxes', mdata.get('parallaxName')))
        _add(imgs, img_seen, _resolve(lookup, 'img/battlebacks1', mdata.get('battleback1Name')))
        _add(imgs, img_seen, _resolve(lookup, 'img/battlebacks2', mdata.get('battleback2Name')))
        if isinstance(mdata.get('bgm'), dict):
            _add(bgms, bgm_seen, _resolve(lookup, 'audio/bgm', mdata['bgm'].get('name'), 'aud'))

        for ev in (mdata.get('events') or []):
            if not isinstance(ev, dict):
                continue
            for page in (ev.get('pages') or []):
                if not isinstance(page, dict):
                    continue
                img = page.get('image')
                if isinstance(img, dict):
                    _add(imgs, img_seen, _resolve(lookup, 'img/characters', img.get('characterName')))
                _walk_mv_commands(page.get('list'), lookup, imgs, img_seen, bgms, bgm_seen, next_maps)

        next_maps.discard(map_id)
        entry = {}
        if imgs:
            entry['img'] = imgs
        if bgms:
            entry['bgm'] = bgms
        if next_maps:
            entry['next'] = sorted(next_maps)
        if entry:
            maps_out[str(map_id)] = entry

    if not maps_out:
        return None
    return {
        'v': 1,
        'engine': 'mv/mz',
        'start': start_map,
        'startup': startup,
        'maps': maps_out,
    }


def _walk_rgss_commands(cmds, lookup, imgs, img_seen, bgms, bgm_seen, next_maps):
    if not isinstance(cmds, list):
        return
    for cmd in cmds:
        if not isinstance(cmd, dict):
            continue
        code = cmd.get('@code')
        params = cmd.get('@parameters') or []
        if code == 201 and len(params) >= 2 and params[0] == 0 and isinstance(params[1], int) and params[1] > 0:
            next_maps.add(params[1])
        elif code == 231 and len(params) >= 2 and isinstance(params[1], str):
            _add(imgs, img_seen, _resolve(lookup, 'Graphics/Pictures', params[1]))
        elif code == 241 and len(params) >= 1 and isinstance(params[0], dict):
            _add(bgms, bgm_seen, _resolve(lookup, 'Audio/BGM', params[0].get('@name'), 'aud'))
        elif code == 283 and len(params) >= 2:
            _add(imgs, img_seen, _resolve(lookup, 'Graphics/Battlebacks1', params[0]))
            _add(imgs, img_seen, _resolve(lookup, 'Graphics/Battlebacks2', params[1]))
        elif code == 284 and len(params) >= 1:
            _add(imgs, img_seen, _resolve(lookup, 'Graphics/Parallaxes', params[0]))


def _build_rgss_manifest(rels, read_rel):
    lookup = _build_lookup(rels)
    by_low = {r.lower(): r for r in rels}

    def load_rb(low_name):
        actual = by_low.get(low_name)
        if not actual:
            return None
        try:
            return load_marshal(read_rel(actual))
        except Exception:
            return None

    ext = None
    for cand in ('rvdata2', 'rvdata', 'rxdata'):
        if f'data/system.{cand}' in by_low:
            ext = cand
            break
    if not ext:
        return None

    sys_data = load_rb(f'data/system.{ext}')
    if not isinstance(sys_data, dict):
        return None
    start_map = int(sys_data.get('@start_map_id') or 1)
    startup, st_seen = [], set()
    for folder, key in (('Graphics/Titles1', '@title1_name'), ('Graphics/Titles2', '@title2_name'),
                        ('Graphics/Titles', '@title_name'), ('Graphics/System', '@windowskin_name'),
                        ('Graphics/Battlebacks1', '@battleback1_name'), ('Graphics/Battlebacks2', '@battleback2_name')):
        _add(startup, st_seen, _resolve(lookup, folder, sys_data.get(key)))
    for sys_img in ('Window', 'IconSet', 'Shadow', 'Balloon'):
        _add(startup, st_seen, _resolve(lookup, 'Graphics/System', sys_img))
    if isinstance(sys_data.get('@title_bgm'), dict):
        _add(startup, st_seen, _resolve(lookup, 'Audio/BGM', sys_data['@title_bgm'].get('@name'), 'aud'))

    tileset_imgs = {}
    ts_list = load_rb(f'data/tilesets.{ext}')
    if isinstance(ts_list, list):
        for ts in ts_list:
            if not isinstance(ts, dict):
                continue
            tid = ts.get('@id')
            if not isinstance(tid, int):
                continue
            names = []
            if isinstance(ts.get('@tileset_names'), list):
                names.extend(n for n in ts['@tileset_names'] if isinstance(n, str) and n)
            if isinstance(ts.get('@tileset_name'), str) and ts['@tileset_name']:
                names.append(ts['@tileset_name'])
            tileset_imgs[tid] = names

    maps_out = {}
    for low, actual in sorted(by_low.items()):
        m = MAP_RGSS_RE.match(low)
        if not m:
            continue
        map_id = int(m.group(1))
        mdata = load_rb(low)
        if not isinstance(mdata, dict):
            continue
        imgs, img_seen = [], set()
        bgms, bgm_seen = [], set()
        next_maps = set()

        ts_id = mdata.get('@tileset_id')
        if isinstance(ts_id, int) and ts_id in tileset_imgs:
            for tn in tileset_imgs[ts_id]:
                _add(imgs, img_seen, _resolve(lookup, 'Graphics/Tilesets', tn))
        _add(imgs, img_seen, _resolve(lookup, 'Graphics/Parallaxes', mdata.get('@parallax_name')))
        _add(imgs, img_seen, _resolve(lookup, 'Graphics/Battlebacks1', mdata.get('@battleback1_name')))
        _add(imgs, img_seen, _resolve(lookup, 'Graphics/Battlebacks2', mdata.get('@battleback2_name')))
        if isinstance(mdata.get('@bgm'), dict):
            _add(bgms, bgm_seen, _resolve(lookup, 'Audio/BGM', mdata['@bgm'].get('@name'), 'aud'))

        events = mdata.get('@events')
        if isinstance(events, dict):
            for ev in events.values():
                if not isinstance(ev, dict):
                    continue
                for page in (ev.get('@pages') or []):
                    if not isinstance(page, dict):
                        continue
                    gr = page.get('@graphic')
                    if isinstance(gr, dict):
                        _add(imgs, img_seen, _resolve(lookup, 'Graphics/Characters', gr.get('@character_name')))
                    _walk_rgss_commands(page.get('@list'), lookup, imgs, img_seen, bgms, bgm_seen, next_maps)

        next_maps.discard(map_id)
        entry = {}
        if imgs:
            entry['img'] = imgs
        if bgms:
            entry['bgm'] = bgms
        if next_maps:
            entry['next'] = sorted(next_maps)
        if entry:
            maps_out[str(map_id)] = entry

    if not maps_out:
        return None
    return {
        'v': 1,
        'engine': 'rgss',
        'start': start_map,
        'startup': startup,
        'maps': maps_out,
    }


def build_manifest(engine: str, rels, read_rel):
    """Build a compact versioned map-dependency manifest, or None if not applicable."""
    if engine in ('MV', 'MZ', 'MV/MZ'):
        return _build_mv_manifest(engine, rels, read_rel)
    if engine == 'RGSS':
        return _build_rgss_manifest(rels, read_rel)
    return None


def bfs_order_ranks(manifest):
    """Returns dict[lowercase_rel, (bucket, step, sub_order)] placing startup
    and co-accessed map assets contiguously in BFS order from startMapId."""
    if not manifest or not manifest.get('maps'):
        return {}
    ranks = {'hardrpg-manifest.json': (0, 0, 0)}
    for idx, rel in enumerate(manifest.get('startup') or []):
        low = rel.lower()
        if low not in ranks:
            ranks[low] = (1, 0, idx)

    maps = manifest['maps']
    all_ids = sorted(int(k) for k in maps)
    start = manifest.get('start')
    visited = set()
    order = []

    def bfs_from(seed):
        q = collections.deque([seed])
        visited.add(seed)
        while q:
            cur = q.popleft()
            order.append(cur)
            entry = maps.get(str(cur)) or {}
            for nxt in entry.get('next') or []:
                if nxt not in visited and str(nxt) in maps:
                    visited.add(nxt)
                    q.append(nxt)

    if isinstance(start, int) and str(start) in maps:
        bfs_from(start)
    for mid in all_ids:
        if mid not in visited:
            bfs_from(mid)

    for step, mid in enumerate(order):
        entry = maps.get(str(mid)) or {}
        sub = 0
        for rel in (entry.get('img') or []) + (entry.get('bgm') or []):
            low = rel.lower()
            if low not in ranks:
                ranks[low] = (2, step, sub)
                sub += 1
    return ranks
