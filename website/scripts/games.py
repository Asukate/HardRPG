#!/usr/bin/env python3
"""Makes the games list of the site. Every build runs it; it needs no network.

  scripts/games.py                                  data/known-games.json and public/catalogue.json, both not in git
  scripts/games.py --issues issues.json [--find-stores]    first renews data/from-the-web.json

Results and notes come from docs/COMPATIBILITY.md. data/known-games.tsv has the games that are not in that list yet, data/catalogue.tsv
the ones nobody has tried, and data/from-the-web.json what was found online: links to the games and the text of player reports.

issues.json: gh issue list -R Asukate/HardRPG --state all --limit 1000 --json number,title,state,labels,body
Download links come from the issue reports (the address the tester gave) and, with --find-stores, from Steam, only when the title is
exactly the same. Found links are kept between runs."""
import html, json, re, sys, time, unicodedata, urllib.parse, urllib.request
from pathlib import Path

root = Path(__file__).resolve().parents[1]
web = root / 'data/from-the-web.json'
STORES = {'store.steampowered.com': 'Steam', 'vgperson.com': 'vgperson', 'dlsite.com': 'DLsite', 'rpgmaker.net': 'RPGMaker.net', 'gamejolt.com': 'Game Jolt', 'freem.ne.jp': 'Freem', 'booth.pm': 'BOOTH', 'itch.io': 'itch.io'}
ENGINES = {'XP': 'xp', 'VX': 'vx', 'VX Ace': 'vx-ace', 'MV': 'mv', 'MZ': 'mz', '2000/2003': '2000-2003', 'Dante 98': 'dante98', 'XP (Essentials)': 'xp-essentials'}
ADULT = r'black souls|violated|keiko|princess of zeven|kodachi|noelle|bible violet|demoness litty|mysta|vitamin quest|last sovereign|orc strike|summer memories|changed special|harem'

# The Steam game of the same name is a remake or another game: use the original's page instead, if there is one.
ORIGINAL = {'Ib': 'https://vgperson.com/games/ib.htm', "The Witch's House": 'https://vgperson.com/games/witchhouse.htm', 'OFF': None, 'Corpse Party': None, 'Summer Memories+': None}
# The developer's or publisher's own page, opened and compared with the tested game by hand.
OFFICIAL = {'(Mario) The Music Box': 'https://teamari.itch.io/mario-the-music-box', 'Clinical Trial': 'https://homieshouse.itch.io/clinical-trial',
            'Cradle of Nightmare': 'https://store.steampowered.com/app/3469850/', 'Didnapper': 'https://didgames.itch.io/didnapper-1',
            'Idol of Fear': 'https://suspain.itch.io/idol-of-fear', 'LonaRPG': 'https://eccma417.itch.io/lonarpg',
            'Mogeko Castle': 'https://funamusea.itch.io/mogeko-castle', 'Pocket Mirror': 'https://astralshiftpro.itch.io/pocket-mirror',
            'The Black Guards of Odom': 'https://store.steampowered.com/app/2687990/'}
# Frame rates of today where the notes also give older or partial ones.
FPS = {'Ao Oni R': '55–60', 'Fear & Hunger': '50–60', 'Fear & Hunger 2: Termina': '50', 'Trench Face': '50–60', 'Idol of Fear': '28–60', "Mysta's Vore RPG": '36–40', 'Finding Paradise': '35–40'}
def slug(t): return re.sub(r'[^a-z0-9]+', '-', unicodedata.normalize('NFKD', t).encode('ascii', 'ignore').decode().lower().replace("'", '')).strip('-')
def key(t):
    t = re.sub(r'\(.*?\)|\bdemo\b|\d+(\.\d+)+\w*|^(the|a) ', ' ', t.lower().replace('&', 'and'))
    return re.sub(r'[^a-z0-9]', '', unicodedata.normalize('NFKD', t).encode('ascii', 'ignore').decode())
def store(url):
    host = urllib.parse.urlparse(url).netloc.removeprefix('www.')
    return next((n for h, n in STORES.items() if host == h or host.endswith('.' + h)), None)
def plain(md): return re.sub(r'\[(.*?)\]\((.*?)\)', r'\1', md).replace('`', '').replace('**', '').strip()

renew = '--issues' in sys.argv
issues = {i['number']: i for i in json.load(open(sys.argv[sys.argv.index('--issues') + 1]))} if renew else {}
old = json.loads(web.read_text())
def field(i, name):
    m = re.search(r'###\s*' + name + r'[^\n]*\n+(.*?)(?=\n###|\Z)', i['body'], re.S)
    v = m and re.sub(r'\s+', ' ', m[1]).strip()
    return v if v and v != '_No response_' else None
def links(n):
    out = []
    for url in re.findall(r'https?://[^\s)\]>"]+', issues[n]['body']) if n in issues else []:
        if store(url) and url not in [l['url'] for l in out]: out.append({'store': store(url), 'url': url.rstrip('.,')})
    return out

games = {}
# 1. The compatibility list
section = ''
for line in open(root.parent / 'docs/COMPATIBILITY.md', encoding='utf-8'):
    if line.startswith('## '): section = line[3:].strip()
    c = [x.strip() for x in line.strip().strip('|').split(' | ')]
    if not line.startswith('| ') or len(c) < 3 or c[1] not in ENGINES: continue
    title, notes = plain(c[0]), c[3].rstrip('| ') if len(c) > 3 else ''
    edition = '; '.join(re.findall(r'\(([^)]*)\)', re.sub(r'^\(Mario\)', '', title)))
    name = re.sub(r'(?<=.)\s*\([^)]*\)', '', title).strip()
    name = re.sub(r'\s+\d+(\.\d+)+\w*$', '', name)
    fps = re.findall(r'(\d\d)(?:\s*[-–]\s*(\d\d))?\s*fps', notes)
    latest = re.findall(r'\b0\.\d\.\d\b', notes)
    nums = sorted({int(n) for n in re.findall(r'issues/(\d+)', notes)})
    status = 'runs' if 'Runs' in c[2] else 'partial' if 'Partial' in c[2] else 'broken'
    g = games.setdefault(key(name) + ENGINES[c[1]], {'id': slug(name), 'title': name, 'engine': ENGINES[c[1]]})
    g.update(status=status, notes=plain(notes), issues=nums, listed=True, completed=bool(re.search(r'start to finish|true ending', notes, re.I)) or name in ('Exit Fate',))
    if edition: g['edition'] = edition
    if name in FPS or fps: g['fpsText'] = (FPS.get(name) or '–'.join(x for x in fps[-1] if x)) + ' fps'
    if latest: g['version'] = max(latest)
    if re.search(ADULT, name, re.I): g['adult'] = True
# 2. Games known from issues and our own library
for line in open(root / 'data/known-games.tsv', encoding='utf-8'):
    if line.startswith('#') or not line.strip(): continue
    title, engine, adult, issue, status = (line.rstrip('\n').split('\t') + [''] * 5)[:5]
    at = next((k for k, x in games.items() if x['id'] == slug(title)), key(title) + engine)
    g = games.setdefault(at, {'id': slug(title), 'title': title, 'engine': engine})
    if adult: g['adult'] = True
    if g.get('listed'): continue
    g.update(status=status or 'untested', issues=[int(issue)] if issue else [], completed=False)
    if issue and not renew: g.update({k: v for k, v in old.get(g['id'], {}).items() if k != 'links'})
    elif issue:
        i = issues[int(issue)]
        text = field(i, 'What happened') or field(i, 'How far did you play') or ''
        text = text if len(text) < 320 else text[:320].rsplit(' ', 1)[0] + ' …'
        g['notes'] = 'Player report: ' + text[:1].upper() + text[1:]
        v = re.search(r'0\.\d\.\d', field(i, 'HardRPG version') or ''); 
        if v: g['version'] = v[0]
        g['completed'] = 'start to finish' in text or 'Completed the game' in text
# 3. Links
catalogue = {}
rows = [l.rstrip('\n').split('\t') for l in open(root / 'data/catalogue.tsv', encoding='utf-8') if not l.startswith('#')]
for row in rows: catalogue.setdefault(key(row[0]) + row[1], row)
tried = set()
for k, g in games.items():
    g['links'] = [l for n in g['issues'] for l in links(n)][:2] or old.get(g['id'], {}).get('links', [])
    if not g['links'] and g['title'] in OFFICIAL: g['links'] = [{'store': store(OFFICIAL[g['title']]), 'url': OFFICIAL[g['title']]}]
    d = catalogue.get(k)
    if d:
        tried.add(tuple(d))
        if d[3]: g['developer'] = d[3]
        if not g['links'] and d[2]: g['links'] = [{'store': 'RPGMaker.net', 'url': f'https://rpgmaker.net/games/{d[2]}/'}]
    if g['title'] in ORIGINAL:
        u = ORIGINAL[g['title']]; g['links'] = [{'store': store(u), 'url': u}] if u else [l for l in g['links'] if l['store'] != 'Steam']
        continue
    if '--find-stores' in sys.argv and not any(l['store'] == 'Steam' for l in g['links']):
        q = urllib.parse.urlencode({'term': g['title'], 'cc': 'us', 'l': 'english'})
        try:
            with urllib.request.urlopen(urllib.request.Request('https://store.steampowered.com/api/storesearch/?' + q, headers={'User-Agent': 'Mozilla/5.0'}), timeout=20) as r: found = json.load(r)['items']
        except Exception as e: print('steam:', g['title'], e); found = []
        hit = next((x for x in found if key(html.unescape(x['name'])) == key(g['title'])), None)
        if hit: g['links'].append({'store': 'Steam', 'url': f"https://store.steampowered.com/app/{hit['id']}/"}); print('steam', g['title'], '=', hit['name'])
        time.sleep(1.2)
out = sorted(games.values(), key=lambda g: g['title'].lower())
ids = [g['id'] for g in out]
assert len(set(ids)) == len(ids), [i for i in ids if ids.count(i) > 1]
for g in out: g.pop('listed', None); g.update({k: v for k, v in list(g.items()) if v not in (None, False)}); [g.pop(k) for k in [k for k, v in g.items() if v in (None, False)]]
(root / 'data/known-games.json').write_text(json.dumps(out, ensure_ascii=False) + '\n')
if renew:
    keep = {g['id']: {k: g[k] for k in ('links', 'notes', 'version', 'completed') if g.get(k) and (k == 'links' or g.get('notes', '').startswith('Player report: '))} for g in out}
    web.write_text(json.dumps({k: v for k, v in keep.items() if v}, ensure_ascii=False, indent=1, sort_keys=True) + '\n')
engines = ['xp', 'vx', 'vx-ace']
rest = [[r[0], engines.index(r[1]), int(r[2] or 0)] for r in rows if tuple(r) not in tried]
(root / 'public/catalogue.json').write_text(json.dumps({'engines': engines, 'games': rest}, ensure_ascii=False, separators=(',', ':')))
import collections
print(len(out), 'games', dict(collections.Counter(g['status'] for g in out)), 'and', len(rest), 'nobody has tried')
if renew: print('no link:', [g['title'] for g in out if not g['links']])
