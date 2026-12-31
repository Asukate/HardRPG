// Packs a game with the page, in a headless Chromium: web.mjs URL GAME OUT_FOLDER [small] [shots folder]
import { browser, sleep } from './cdp.mjs';

export async function openPage(url, out, options = {}) {
  const b = await browser({ writable: out, origin: new URL(url).origin, ...options });
  if (options.before) await b.send('Page.addScriptToEvaluateOnNewDocument', { source: options.before });
  await b.open(url);
  // The system's folder dialog cannot open here: it hands back the folder that was dropped before.
  await b.eval(`addEventListener('drop', async e => { if (!window.takeOut) return; takeOut = false; e.stopImmediatePropagation(); e.preventDefault();
    window.out = await e.dataTransfer.items[0].getAsFileSystemHandle(); }, true); window.showDirectoryPicker = async () => window.out; window.takeOut = true; 1`);
  await b.drop(out);
  await b.until('window.out');
  b.visible = () => b.eval('[...document.querySelectorAll("main > section")].find(s => !s.hidden).id');
  b.text = id => b.eval(`document.getElementById('${id}').innerText`);
  b.click = q => b.eval(`document.querySelector(${JSON.stringify(q)}).click()`, true);
  return b;
}
if (import.meta.url === `file://${process.argv[1]}`) {
  const [url, game, out, small, shots] = process.argv.slice(2), b = await openPage(url, out);
  const shot = async n => shots && b.shot(`${shots}/${n}.png`);
  try {
    await shot('choose');
    let t = Date.now();
    await b.drop(game);
    await b.until('!document.getElementById("game").hidden || document.getElementById("message").innerText', 300);
    console.log('read', (Date.now() - t) / 1000, 's', await b.text('message'));
    await b.until('document.querySelector("#size-small .fileCount") !== null', 600);
    console.log('estimates', (Date.now() - t) / 1000, 's:', JSON.stringify(await b.text('size-lossless')), JSON.stringify(await b.text('size-small')));
    if (small) { await b.click('[name=gameLevel][value=small]'); await sleep(1500); }
    await shot('game');
    t = Date.now();
    await b.click('#pack');
    await sleep(3000);
    await shot('working');
    await b.until('/^\\d+ games?|^Ready/.test(document.getElementById("queueTitle").innerText)', 6000);
    console.log(await b.visible(), (Date.now() - t) / 1000, 's', await b.text('message'), '|', await b.text('sizes'), '|', await b.text('list'));
    await shot('done');
    const away = b.requests.filter(u => !u.startsWith(new URL(url).origin) && !u.startsWith('blob:') && !u.startsWith('data:') && u !== 'about:blank');
    console.log('requests elsewhere:', away.length, 'page errors:', b.log.length, b.log.slice(0, 5).join('\n'));
  } finally { await b.close(); }
}
