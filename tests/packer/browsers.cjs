// Cross-engine checks for the static packer. See tools/packer/web/README.md.
const assert = require('node:assert/strict');
const { execFileSync } = require('node:child_process');
const fs = require('node:fs');
const path = require('node:path');
const pw = require('playwright');
const [url, destination, only] = process.argv.slice(2);
if (!/^http:\/\/(localhost|127\.0\.0\.1):\d+\/$/.test(url) || !destination) throw Error('Expected local packer URL and output directory');
const work = fs.mkdtempSync(path.join(destination, 'browser-test-'));
const file = name => path.join(work, name);
const python = (script, ...args) => execFileSync('python3', ['-c', script, ...args], { cwd: work });
fs.copyFileSync(path.resolve(__dirname, '../../tools/packer/web/rajdhani.ttf'), file('original.ttf'));
python(`
import zipfile,warnings,math,struct,io,wave
warnings.simplefilter('ignore',UserWarning)
for game in ['First','Next','Third','Marker','Volume','Duplicate','Cases','Huge','Locked','Plain','Mix','Listen']:
 with zipfile.ZipFile(game+'.zip','w',8) as z:
  for d in (['RPG/','rpg/'] if game=='Cases' else ['']):
   z.writestr(d+'index.html','start')
   z.writestr(d+'js/rpg_core.js','// MV')
   z.writestr(d+'data/System.json','{"gameTitle":"Sample"}')
   z.writestr(d+'data/Map001.json','{}')
   z.writestr(d+'日本語.txt','original')
   z.writestr(d+'audio/se/test.ogg',b'OggS'+bytes(range(256))*(800 if game=='Next' else 100))
   if d:z.writestr(d+('first.txt' if d=='RPG/' else 'second.txt'),'x')
  if game in ('Locked','Plain'):
   z.writestr('img/pictures/title.rpgmvp',(b'RPGMV' if game=='Locked' else b'plain')+bytes(4096))
  if game=='Listen':
   b=io.BytesIO()
   with wave.open(b,'wb') as w:
    w.setparams((1,2,44100,0,'NONE','NONE'))
    w.writeframes(b''.join(struct.pack('<h',int(2000*math.sin(2*math.pi*i*620/44100))) for i in range(132300)))
   for folder in ('bgm','se'): z.writestr('audio/'+folder+'/tone.wav',b.getvalue())
  if game=='Mix':
   z.write('original.ttf','fonts/game.ttf')
   z.writestr('movies/test.webm',bytes(10000001))
   b=io.BytesIO()
   with wave.open(b,'wb') as w:
    w.setparams((1,2,96000,0,'NONE','NONE'))
    w.writeframes(b''.join(struct.pack('<h',int(12000*math.sin(2*math.pi*i*40000/96000))) for i in range(96000)))
   z.writestr('audio/se/high.wav',b.getvalue())
   z.writestr('img/pictures/sample.rpgmvp',b'plain'+bytes(128))
  if game=='Duplicate':z.writestr('日本語.txt','changed')
  if game=='Marker':z.writestr('NOT FINISHED.txt','notes')
  if game=='Volume':z.writestr('hardrpg.p00','notes')
  if game=='Huge':
   with z.open('clip.bin','w') as stream:
    for _ in range(257):stream.write(bytes(1048576))
`);
function checkZip(name) {
  python(`
import sys,zipfile,json
with zipfile.ZipFile(sys.argv[1]) as z:
 assert z.testzip() is None
 report=json.loads(z.read(next(p for p in z.namelist() if p.endswith('hardrpg-packed.json'))))
 assert report['after']==sum(f.file_size for f in z.infolist())
 assert report['files_after']==len(z.infolist())
 assert z.read(next(p for p in z.namelist() if p.endswith('日本語.txt')))==b'original'
 assert any(p.endswith('hardrpg.pak') for p in z.namelist())
`, name);
}
async function test(type) {
  const browser = await pw[type].launch(type === 'chromium' ? { executablePath: process.env.CHROMIUM || '/usr/bin/chromium' } : {});
  const log = (...args) => console.log(type, ...args);
  log(browser.version());
  const errors = [];
  try {
    const p = await browser.newPage({ viewport: { width: 375, height: 812 } });
    p.setDefaultTimeout(30000);
    p.on('pageerror', e => errors.push(e.message));
    await p.addInitScript(() => { delete window.showDirectoryPicker; });
    const open = async () => {
      await p.goto(url);
      await p.waitForSelector('#pickZip:enabled');
    };
    const add = (...names) => p.setInputFiles('#zips', names.map(n => file(n + '.zip')));
    const click = s => p.locator(s).first().click();
    const until = fn => p.waitForFunction(fn);
    const download = async (selector, name) => {
      const pending = p.waitForEvent('download', { timeout: 120000 });
      await click(selector);
      const d = await pending;
      await d.saveAs(file(name));
      await d.delete();
    };
    let release;
    const hold = new Promise(r => { release = r; });
    await p.route('**/app.js', async route => { await hold; await route.continue(); }, { times: 1 });
    await p.goto(url, { waitUntil: 'commit' });
    await p.waitForSelector('#pickZip:disabled');
    release();
    await p.waitForSelector('#pickZip:enabled');
    log('cold startup OK');
    for (const name of ['Locked','Plain']) {
      await add(name);
      await p.waitForSelector('#size-small:has-text("about")');
      assert.equal(await p.isVisible('#encryptedHint'), name === 'Locked');
      if (name === 'Locked') assert.match(await p.innerText('#encryptedHint'), /1 picture .*round to the same size/);
      assert.equal(await p.isVisible('#compare'), name === 'Plain');
      assert.equal(await p.isVisible('#dragHint'), false);
      assert.equal(await p.isVisible('#prev'), false);
      assert.equal(await p.locator('.fileCount').count(), 3);
      assert.match(await p.innerText('#size-small'), /7 → about [0-9]+ files/);
      assert.match(await p.innerText('#savingHint'), /fewer/);
      assert.doesNotMatch(await p.innerText('#game'), /much smaller|compare below|0% smaller/i);
      await p.locator('[name=gameLevel][value=small]').check();
      assert.equal(await p.isVisible('.pair'), false);
      assert.equal(await p.isVisible('#encryptedHint'), name === 'Locked');
      await open();
    }
    await add('Listen');
    await p.waitForSelector('#audioPrepare:visible');
    assert.equal(await p.locator('#audioTrack optgroup').count(), 2);
    await p.evaluate(() => {
      window.media = [];
      const Original = window.Audio;
      window.Audio = class extends Original { constructor() { super(); window.media.push(this); } };
    });
    await click('#audioPrepare');
    await p.waitForSelector('#audioPlayer:visible, #audioStatus:has-text("cannot play")', {timeout: 8000});
    if (await p.isVisible('#audioPlayer')) {
      assert.match(await p.innerText('#audioPacked'), /Balanced/);
      // Simulate a media backend restoring one track's initial volume after input.
      await p.evaluate(() => {
        const slider = document.getElementById('audioVolume');
        slider.value = '0.35';
        slider.dispatchEvent(new Event('input'));
        media[0].volume = 0.7;
      });
      await p.waitForFunction(() => media.every(a => Math.abs(a.volume - 0.35) < 0.01), null, {timeout: 2500});
      assert(await p.evaluate(() => media.every(a => a.paused)));
      await p.locator('#audioSeek').fill('1');
      await click('#audioPacked');
      assert(await p.evaluate(() => Math.abs(media[1].currentTime - 1) < 0.1));
      await click('#audioPlay');
      await until(() => !media[1].paused && media[1].currentTime > 1.05);
      await click('#audioOriginal');
      await until(() => media[1].paused && !media[0].paused && media[0].currentTime > 1);
      assert(await p.evaluate(() => document.documentElement.scrollWidth <= innerWidth));
      log('audio comparison, seeking and live switch OK');
    } else log('audio format unsupported, fallback OK');
    await click('[name=gameLevel][value=lossless]');
    assert(await p.evaluate(() => media.length === 2 && media.every(a => a.paused && !a.hasAttribute('src'))));
    assert.match(await p.innerText('#audioStatus'), /keeps the original/);
    await click('[name=gameLevel][value=small]');
    await p.selectOption('#audioTrack', { label: 'audio/se/test.ogg' });
    await click('#audioPrepare');
    await p.waitForSelector('#audioStatus:has-text("unchanged")');
    await p.selectOption('#audioTrack', { label: 'audio/se/tone.wav' });
    await click('#audioPrepare');
    await p.waitForSelector('#audioPacked:visible:has-text("Smallest"), #audioStatus:has-text("cannot play")');
    await click('[name=gameLevel][value=custom]');
    await click('#soundCompress');
    await click('#soundStrong');
    await click('#audioPrepare');
    await click('#toList');
    assert(await p.evaluate(() => media.every(a => a.paused && !a.hasAttribute('src'))));
    await open();
    await add('Mix');
    await p.waitForSelector('#size-custom:has-text("about")');
    const fakeKey = 'ab'.repeat(16);
    await p.fill('#keyInput',fakeKey);
    await click('#keyApply');
    await p.waitForSelector('#keyStatus:has-text("will be packed")');
    await click('[name=gameLevel][value=custom]');
    assert.match(await p.innerText('#savingHint'), /Videos keep their original format and size/);
    assert.doesNotMatch(await p.innerText('#savingHint'), /FFmpeg|hrpack/);
    assert(await p.isVisible('#game #packSpeed') && await p.isVisible('#game #cpuUsage'));
    await p.selectOption('#packSpeed','max');
    await p.selectOption('#cpuUsage','low');
    await p.waitForSelector('#size-custom:has-text("about")');
    assert(await p.evaluate(() => document.documentElement.scrollWidth <= innerWidth));
    const keep = await p.innerText('#size-custom');
    await click('#soundCompress');
    await click('#soundStrong');
    await click('#picturesCompress');
    assert.notEqual(await p.innerText('#size-custom'),keep);
    assert.match(await p.innerText('#customSummary'), /No loss.*Smallest/);
    // Capture the preview Blob locally and compare it with the actual downloaded audio.
    await p.evaluate(() => {
      const create = URL.createObjectURL;
      URL.createObjectURL = blob => {
        if (blob.type === 'audio/ogg') {
          window.previewAudio = blob;
          URL.createObjectURL = create;
        }
        return create(blob);
      };
    });
    await p.selectOption('#audioTrack', { label: 'audio/se/high.wav' });
    await click('#audioPrepare');
    await until(() => window.previewAudio != null);
    const previewHash = await p.evaluate(async () => Array.from(
      new Uint8Array(await crypto.subtle.digest('SHA-256', await window.previewAudio.arrayBuffer())),
      b => b.toString(16).padStart(2, '0')).join(''));
    await click('#toList');
    assert.equal(await p.inputValue('#keyInput'),'');
    assert.equal(await p.inputValue('#queue #packSpeed'),'max');
    assert.equal(await p.inputValue('#queue #cpuUsage'),'low');
    await p.selectOption('#packSpeed','fast');
    await click('[data-do=look]');
    assert.equal(await p.inputValue('#game #packSpeed'),'fast');
    await p.waitForSelector('#size-custom:has-text("about")');
    assert.equal(await p.inputValue('#keyInput'),fakeKey);
    assert(await p.isChecked('#soundStrong'));
    assert(!await p.isChecked('#picturesCompress'));
    await click('#toList');
    assert.equal(await p.locator('[data-do=level]').inputValue(),'custom');
    await click('#start');
    await p.waitForSelector('.s-done');
    const summary = (await p.innerText('#packerVersion')) + ' · Custom · Speed Fast · Pictures No loss · Audio Smallest · Manual key used';
    await click('.s-done summary');
    await p.evaluate(() => Object.defineProperty(navigator, 'clipboard', {
      configurable: true, value: { writeText: async text => { window.copied = text; } }
    }));
    await click('.copyDiagnostics');
    assert.equal(await p.evaluate(() => window.copied), summary);
    await download('[data-do=zip]',type+'-mix.zip');
    assert(!await p.evaluate(k => JSON.stringify([sessionStorage,localStorage]).includes(k),fakeKey));
    python(`
import sys,zipfile,json,subprocess,array
with zipfile.ZipFile(sys.argv[1]) as z:
 r=z.read('Mix/hardrpg-packed.json')
 assert sys.argv[2].encode() not in r
 report=json.loads(r)
 assert report['settings']['pack_speed']=='fast'
 assert z.read('Mix/fonts/game.ttf')==open('original.ttf','rb').read()
 assert len(z.read('Mix/movies/test.webm'))==10000001
 assert report['settings']['preset']=='custom' and report['settings']['manual_key_used'] is True
 assert report['settings']['pictures']=='lossless' and report['settings']['sound']=='small'
 assert report['files_after']==len(z.infolist())
 data=z.read('Mix/audio/se/high.wav')
 import hashlib
 assert hashlib.sha256(data).hexdigest()==sys.argv[3]
 assert data[:4]==b'OggS'
 pcm=subprocess.check_output(['ffmpeg','-v','error','-i','pipe:0','-f','f32le','pipe:1'],input=data)
 y=array.array('f',pcm)[4000:-4000]
 assert len(y)>35000 and sum(v*v for v in y)/len(y)<1e-6
`,type+'-mix.zip',fakeKey,previewHash);
    await open();
    await add(type + '-mix');
    await p.waitForSelector('#message .packingDetails');
    assert.equal(await p.innerText('#message .packingDetails'), summary);
    await p.evaluate(() => Object.defineProperty(navigator, 'clipboard', { value: undefined }));
    await click('#message .copyDiagnostics');
    await p.waitForSelector('#message :text("Clipboard unavailable")');
    assert.equal(await p.evaluate(() => window.getSelection().toString()), summary);
    await open();
    log('custom estimates, queued settings, private key state and anti-aliasing OK');
    log('encrypted samples and empty comparisons OK');
    // Synthetic drag payload with both a directory handle and a ZIP. Both
    // items have to be obtained inside the drop handler's first event turn.
    await p.evaluate(async bytes => {
      const zip = new File([new Uint8Array(bytes)], 'Dropped.zip');
      const handle = { kind: 'directory', name: 'Folder', async *values() {
        yield {kind:'file',name:'Game.ini', getFile: async () => new File(['[Game]\\nScripts=Data/Scripts.rxdata'],'Game.ini')};
        yield {kind:'directory',name:'Data',async *values() {
          yield {kind:'file',name:'Scripts.rxdata',getFile: async () => new File(['test'],'Scripts.rxdata')};
        }};
      }};
      const drop = new Event('drop', {cancelable:true});
      Object.defineProperty(drop,'dataTransfer',{value:{files:[zip],items:[{getAsFileSystemHandle:async()=>handle},{}]}});
      dispatchEvent(drop);
    }, [...fs.readFileSync(file('First.zip'))]);
    await until(() => document.querySelectorAll('.s-waiting').length === 2);
    assert.deepEqual(await p.locator('#list b').allTextContents(), ['Folder','Dropped']);
    await open();
    log('mixed ZIP and folder drop OK');
    await add('Duplicate');
    await p.waitForSelector('#message:has-text("Duplicate ZIP entry")');
    for (const bad of ['Marker','Volume']) {
      await open();
      await add(bad);
      await p.waitForSelector('.s-failed:has-text("reserved")');
    }
    await open();
    await add('Cases');
    await p.waitForSelector('#found');
    assert.equal(await p.locator('#foundList input').count(), 2);
    await click('#addFound');
    await until(() => document.querySelectorAll('.s-waiting').length === 2);
    assert.equal(new Set((await p.locator('#list b').allTextContents()).map(n => n.toLowerCase())).size, 2);
    log('duplicates, reserved paths, case-distinct games OK');
    await open();
    await p.evaluate(() => {
      const read = Blob.prototype.arrayBuffer;
      Blob.prototype.arrayBuffer = async function () {
        if (!window.resumeRead) await new Promise(r => { window.resumeRead = r; });
        return read.call(this);
      };
    });
    await add('First');
    await click('#stopReading');
    await p.evaluate(() => window.resumeRead());
    await p.waitForSelector('#choose');
    assert.equal(await p.locator('#list li').count(), 0);
    await open();
    await add('First');
    await p.waitForSelector('#size-small:has-text("about")');
    await click('#toList');
    await add('Next','Third');
    await until(() => document.querySelectorAll('.s-waiting').length === 3 &&
      [...document.querySelectorAll('.estimates')].every(e => e.textContent.split('≈').length === 4));
    const expectedFiles = await p.locator('.s-waiting .who').allInnerTexts();
    assert(expectedFiles.every(t => /6 → about [0-9]+ files/.test(t)));
    const labels = await p.locator('.estimates').allTextContents();
    assert.notEqual(labels[0], labels[1]);
    assert.equal(await p.locator('.estimate:has-text("About")').count(), 3);
    assert.equal(await p.locator('select option:has-text("≈")').count(), 9);
    assert(await p.evaluate(() => document.documentElement.scrollWidth <= innerWidth));
    await p.locator('#list select').nth(1).selectOption('small');
    await click('[data-do=down]');
    await click('[data-do=look]');
    await p.waitForSelector('#size-small:has-text("about")');
    await click('#toList');
    assert.deepEqual(await p.locator('.estimates').allTextContents(), [labels[1],labels[0],labels[2]]);
    log('per-game and combined estimates, reorder and details OK');
    await click('#start');
    await until(() => document.querySelectorAll('.s-done').length === 3);
    const finishedFiles = await p.locator('.s-done .who').allInnerTexts();
    assert.deepEqual(finishedFiles.sort(), expectedFiles.map(t => t.replace('about ', '')).sort());
    await p.evaluate(() => document.querySelector('[data-do=zip]').addEventListener('click', e => e.preventDefault(), { once: true }));
    await click('[data-do=zip]');
    await p.evaluate(() => document.querySelector('#clear').click());
    assert.equal(await p.locator('[data-do=zip]').count(), 3);
    await download('[data-do=zip]',type + '.zip');
    checkZip(type + '.zip');
    await click('[data-do=remove]');
    assert.equal(await p.locator('[data-do=zip]').count(), 3);
    await click('[data-do=remove]');
    assert.equal(await p.locator('[data-do=zip]').count(), 2);
    await add('Third');
    await p.waitForSelector('#size-small:has-text("about")');
    log('cancel read, download, retention, add after completion OK');
    await open();
    const limits = await p.evaluate(async () => {
      const { estimate } = await import('./pack.js');
      const { ZipSink } = await import('./folders.js');
      let reading = 0, peak = 0;
      const game = { inside: [], task: () => ({picture:true}), items:Array.from({length:32},() => ({
        size:32, async file() {
          reading++;
          peak = Math.max(peak,reading);
          await new Promise(r => setTimeout(r,1));
          reading--;
          return new Blob(['img']);
        }
      })) };
      game.loose = game.items;
      game.archives = [];
      const result = await estimate(game,{count:8, ahead:64, run:async()=>({size:32,ms:1,data:new Uint8Array(32)})},'lossless',24,false);
      const z = new ZipSink('Cancel',{disk:false}), stop = new AbortController();
      z.files.set('body',new Blob([new Uint8Array(5 << 20)]));
      const cancel = await z.finish(stop.signal,p => { if (p.files) stop.abort(); }).catch(e => e.name);
      // Two volumes, one index, a report, one rebuilt archive and one loose file.
      const inside = [{size: 2 ** 30}, {size: 2 ** 30}];
      const split = await estimate({inside, loose:[{}], archives:[{}], items:inside, task:()=>({})},
        { count:1, ahead:64 }, 'lossless');
      return [peak,result.samples.length,cancel,!!z.zip,result.filesAfter,split.filesAfter];
    });
    assert.deepEqual(limits,[2,0,'AbortError',false,33,6]);
    log('bounded estimation and mid-CRC cancellation OK');
    const results = await p.evaluate(async () => {
      const { Queue } = await import('./queue.js');
      const { Store } = await import('./store.js');
      const { ZipSink } = await import('./folders.js');
      const { copyLarge, verifyLarge } = await import('./pack.js');
      const store = { disk: true, free: async () => 0 };
      const q = new Queue({ store, workers: 1, onChange() {}, explain: e => e.message });
      const blob = new Blob(['original']);
      const chunks = await copyLarge({ size: blob.size, file: async () => blob }, { write() {} });
      const source = ['index.html','js/test.js','data/System.json'].map(path => ({path, size: 2, file: async () => new Blob(['{}'])}));
      const g = await q.add({name:'Game',files:source});
      await g.reading;
      await q.one(g);
      const paused = q.paused && g.state === 'waiting';
      q.store = { disk:false, limit:1e6 };
      q.resume();
      const finish = ZipSink.prototype.finish;
      ZipSink.prototype.finish = function (...args) { q.cancel(g); return finish.apply(this,args); };
      await q.run();
      ZipSink.prototype.finish = finish;
      const dead = Object.assign(new Store(), {failure: new Error('stopped')});
      return [paused, g.state, !g.zip, await verifyLarge(blob,chunks), await verifyLarge(new Blob(['modified']),chunks),
        await dead.call('test').catch(e => e.message), await new Store().free() === Infinity];
    });
    assert.deepEqual(results, [true,'skipped',true,true,false,'stopped',true]);
    log('storage pressure, failure, same-size damage and ZIP cancellation OK');
    await p.evaluate(async () => {
      const { ZipSink } = await import('./folders.js');
      const { readZip } = await import('./zip.js');
      const sink = new ZipSink('many',{disk:false}), empty = new Blob([]);
      for (let i=0;i<65536;++i) sink.files.set('a'+i,empty);
      await sink.finish();
      if ((await readZip(sink.zip)).files.length !== 65536) throw Error('ZIP64 count');
      const z = new ZipSink('sizes',{disk:false});
      z.max = 32;
      for (const n of [48,63,1]) z.files.set('n'+n,new Blob([new Uint8Array(n)]));
      await z.finish();
      const a = document.body.appendChild(document.createElement('a'));
      a.download = 'zip64.zip'; a.href = URL.createObjectURL(z.zip); a.id = 'zip64'; a.textContent = 'Download';
    });
    await download('#zip64',type+'64.zip');
    python('import sys,zipfile;z=zipfile.ZipFile(sys.argv[1]);assert z.testzip() is None and [i.file_size for i in z.infolist()]==[48,63,1]',type+'64.zip');
    log('ZIP64 entries, sizes and offsets OK');
    await open();
    const capabilities = await p.evaluate(async () => {
      const { Pool } = await import('./pack.js');
      const { Store } = await import('./store.js');
      const realWorker = window.Worker;
      let attempts = 0;
      window.Worker = class extends realWorker {
        constructor(...args) {
          if (++attempts === 2) throw new Error('worker limit');
          super(...args);
        }
      };
      const pool = await Pool.start(2);
      pool.stop(new Error('complete'));
      window.Worker = realWorker;
      const store = await Store.open(1e6);
      if (store.disk) {
        store.worker.onerror({ message: 'simulated crash' });
        if (!await store.create().then(() => false, e => e === store.failure)) throw Error('worker did not reject');
      }
      return pool.count;
    });
    assert.equal(capabilities, 1);
    // A valid WebAssembly module from an incompatible build must fail before conversion.
    await p.route('**/codec.wasm', route => route.fulfill({
      body: Buffer.from([0,97,115,109,1,0,0,0]), contentType: 'application/wasm'
    }), { times:1 });
    await add('First');
    await p.waitForSelector('#message:has-text("incompatible version")');
    await p.selectOption('#packSpeed','fast');
    await p.waitForSelector('#size-small:has-text("about")');
    assert.equal(await p.innerText('#message'), '');
    await open();
    await p.evaluate(() => { window.DecompressionStream = undefined; });
    await p.route('**/codec.wasm', route => route.fulfill({status:503,body:'offline'}), { times:1 });
    await add('First');
    await p.waitForSelector('.s-failed:has-text("codec")');
    assert.doesNotMatch(await p.innerText('.s-failed'), /damaged/i);
    await click('[data-do=retry]');
    await p.waitForSelector('[data-do=look]');
    await click('[data-do=look]');
    await p.waitForSelector('#size-small:has-text("about")');
    log('stale codec rejected and temporary ZIP codec failure retried without reloading OK');
    await open();
    await p.evaluate(() => { window.DecompressionStream = undefined; });
    await add('First');
    // Without DecompressionStream (iOS Safari < 16.4), WASM hp_inflate fallback opens the ZIP cleanly.
    await p.waitForSelector('#pack:visible');
    await open();
    await p.route('**/codec.wasm', route => route.fulfill({status:503,body:'offline'}), { times:1 });
    await add('First');
    await p.waitForSelector('#message:has-text("codec")');
    await click('#pack');
    await p.waitForSelector('.s-done');
    log('worker retry, storage crash and missing decompression OK');
    if (type === 'chromium') {
      const q = await browser.newPage();
      await q.addInitScript(() => { window.showDirectoryPicker = async () => { throw new DOMException('blocked','SecurityError'); }; });
      await q.goto(url);
      // FSA directory iteration silently hides otherwise valid names with
      // ZWNJ. Exercise both reading routes and a refused output picker.
      const unusual = file('Unicode');
      fs.mkdirSync(path.join(unusual,'Data'), {recursive:true});
      fs.writeFileSync(path.join(unusual,'Game.ini'),'[Game]\nScripts=Data/Scripts.rxdata');
      fs.writeFileSync(path.join(unusual,'Data','Scripts.rxdata'),'fixture');
      fs.writeFileSync(path.join(unusual,'Data','asset\u200c.txt'),'include me');
      const selecting = q.waitForEvent('filechooser');
      await q.click('#pick:enabled');
      await (await selecting).setFiles(unusual);
      await q.waitForSelector('#total:has-text("3 files")');
      await q.click('#pack');
      await q.click('#message button:has-text("Use ZIP output")');
      await q.waitForSelector('#pack:has-text("ZIP")');
      await q.goto(url);
      const session = await q.context().newCDPSession(q);
      for (const type of ['dragEnter','dragOver','drop']) await session.send('Input.dispatchDragEvent',
        {type, x: 100, y: 200, data: {items: [], files: [unusual], dragOperationsMask: 1}});
      await q.waitForSelector('#total:has-text("3 files")');
      await q.click('#pack');
      await q.click('#message button:has-text("Use ZIP output")');
      await q.click('#pack');
      await q.waitForSelector('.s-done');
      await q.close();
      const names = await p.evaluate(async () => {
        const { FolderSink, PARENT } = await import('./folders.js');
        const root = await navigator.storage.getDirectory();
        const parent = await root.getDirectoryHandle(PARENT, {create:true});
        const old = await parent.getDirectoryHandle('Game', {create:true});
        const create = (dir, n) => dir.getFileHandle(n,{create:true});
        await create(old,'Game.ini');
        await create(old,'Save01.rvdata2');
        await create(old,'NOT FINISHED.txt');
        const one = () => FolderSink.open(root, 'Game', [old], true);
        const [a,b] = await Promise.all([one(),one()]);
        if (a.name === b.name || a.name === 'Game' || b.name === 'Game') throw Error('overlap');
        await create(a.root,'unexpected.txt');
        await a.remove().catch(() => {});
        await a.root.getFileHandle('unexpected.txt');
        await b.remove();
        if (!await FolderSink.open(old, 'Other', [old]).then(() => false, () => true)) throw Error('inside source');
        return Array.fromAsync(old.keys());
      });
      assert.deepEqual(names.sort(), ['Game.ini','NOT FINISHED.txt','Save01.rvdata2']);
      log('picker fallback, overlapping output, concurrent reservations, unrelated files OK');
    }
    if (process.env.PACKER_BASELINE) {
      const base = path.resolve(process.env.PACKER_BASELINE);
      p.setDefaultTimeout(120000);
      for (const quality of ['balanced', 'lossless', 'small']) {
        await open();
        const games = ['Paper Lanterns','Lantern Keeper'];
        await p.setInputFiles('#zips', games.map(n => path.join(base,'zips',n+'.zip')));
        await p.waitForSelector('#estimate-small:has-text("About")');
        await click('[name=level][value='+quality+']');
        await click('#start');
        await until(() => document.querySelectorAll('.s-done').length === 2);
        for (const [i,name] of games.entries()) {
          const result = type+'-'+quality+'-'+i;
          await download('#list > li:nth-child('+(i+1)+') [data-do=zip]', result+'.zip');
          python('import sys,zipfile;z=zipfile.ZipFile(sys.argv[1]+".zip");assert z.testzip() is None;z.extractall(sys.argv[1])',result);
          const out = execFileSync('python3', [path.join(__dirname,'compare.py'),path.join(base,'pc',name+'-'+quality),file(result+'/'+name)],
            {env:{...process.env,HRPACK_LIB:path.join(base,'encode.so')}});
          log(name, quality, out.toString().trim());
        }
      }
    }
    if (process.env.LARGE) {
      p.setDefaultTimeout(240000);
      await open();
      await add('Huge');
      await click('#pack');
      await p.waitForSelector('.s-done');
      await download('[data-do=zip]',type+'-huge.zip');
      checkZip(type+'-huge.zip');
      python("import sys,zipfile;z=zipfile.ZipFile(sys.argv[1]);assert z.getinfo('Huge/clip.bin').file_size==257*1048576",type+'-huge.zip');
      fs.unlinkSync(file(type+'-huge.zip'));
      log('257 MiB compressed input and readback OK');
      await open();
      await p.evaluate(async () => {
        const { ZipSink } = await import('./folders.js');
        const sink = new ZipSink('large',{disk:false});
        const chunk = new Blob([new Uint8Array(16 << 20)]);
        sink.files.set('large.bin',new Blob([...Array(256).fill(chunk),'end']));
        sink.files.set('after.txt',new Blob(['after']));
        await sink.finish();
        const a = document.body.appendChild(document.createElement('a'));
        a.download = 'large.zip'; a.href = URL.createObjectURL(sink.zip); a.id = 'large'; a.textContent = 'Download';
      });
      await download('#large',type+'-large.zip');
      python("import sys,zipfile;z=zipfile.ZipFile(sys.argv[1]);assert z.testzip() is None and z.getinfo('large/large.bin').file_size==2**32+3 and z.read('large/after.txt')==b'after'",type+'-large.zip');
      fs.unlinkSync(file(type+'-large.zip'));
      log('4 GiB + 3 byte member and following entry downloaded and independently verified');
    }
    if (type === 'webkit') {
      // Simulate iPhone Safari (modern + legacy iOS 15/16 without root.keys, DecompressionStream, or WASM SIMD).
      const iosCtx = await browser.newContext({
        userAgent: 'Mozilla/5.0 (iPhone; CPU iPhone OS 16_2 like Mac OS X) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/16.2 Mobile/15E148 Safari/604.1',
        viewport: { width: 390, height: 844 },
        hasTouch: true,
        isMobile: true,
      });
      const ip = await iosCtx.newPage();
      const iosErrors = [];
      let loadedNoSimd = false;
      ip.setDefaultTimeout(60000);
      ip.on('pageerror', e => iosErrors.push(e.message));
      ip.on('request', req => { if (req.url().endsWith('codec-nosimd.wasm')) loadedNoSimd = true; });
      await ip.addInitScript(() => {
        delete window.showDirectoryPicker;
        delete window.DecompressionStream;
        const origValidate = WebAssembly.validate;
        WebAssembly.validate = () => false; // force codec-nosimd.wasm fallback
        if (window.FileSystemDirectoryHandle && window.FileSystemDirectoryHandle.prototype) {
          delete window.FileSystemDirectoryHandle.prototype.keys;
        }
        void origValidate;
      });
      await ip.goto(url);
      await ip.waitForSelector('#pickZip:enabled');
      assert.equal(await ip.isVisible('#pick'), false, 'iOS must hide webkitdirectory folder picker');
      assert.equal(await ip.getAttribute('#zips', 'accept'), null, 'iOS must relax ZIP accept attribute');
      await ip.setInputFiles('#zips', file('First.zip'));
      await ip.waitForSelector('#pack:visible');
      await ip.locator('#pack').click();
      await ip.waitForSelector('.s-done', { timeout: 60000 });
      const dl = ip.waitForEvent('download', { timeout: 60000 });
      await ip.locator('[data-do=zip]').first().click();
      const d = await dl;
      await d.saveAs(file('webkit-ios-legacy.zip'));
      await d.delete();
      checkZip(file('webkit-ios-legacy.zip'));
      assert.equal(loadedNoSimd, true, 'legacy iOS without SIMD must load codec-nosimd.wasm');
      assert.deepEqual(iosErrors, []);
      await iosCtx.close();
      log('iOS Safari (legacy <16.4/17: nosimd WASM + WASM inflate + OPFS w/o keys) OK');
    }
    assert.deepEqual(errors, []);
  } finally { await browser.close(); }
}
(async () => {
  for (const type of only ? [only] : ['chromium','firefox','webkit']) {
    try { await test(type); } catch (error) { console.error(type,error); process.exitCode = 1; }
  }
})();
