// Pictures of the real packer page while it packs a game: capture.mjs URL GAMES_FOLDER OUT_FOLDER "Game name" pc|zip|phone   (zip: a computer whose browser cannot write folders)
import { mkdirSync, rmSync, writeFileSync } from "node:fs";
import { sleep } from "../../tests/packer/cdp.mjs";
import { openPage } from "../../tests/packer/web.mjs";
const [url, games, out, game, only] = process.argv.slice(2), rects = {};
const phone = "Mozilla/5.0 (Linux; Android 15; Pixel 8) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/140.0.0.0 Mobile Safari/537.36";
for (const [kind, size] of [["pc", { width: 960, height: 474, scale: 4 / 3 }], ["zip", { width: 960, height: 474, scale: 4 / 3, before: "delete window.showDirectoryPicker" }], ["phone", { width: 360, height: 415, scale: 2, phone }]]) {
  if (kind !== only) continue;
  const save = `${out}/save-${kind}`; rmSync(save, { recursive: true, force: true }); mkdirSync(save, { recursive: true });
  const b = await openPage(url + "?site", save, size);
  await b.eval("document.documentElement.style.scrollbarWidth = 'none'; document.querySelector('main').style.padding = '10px 24px'; document.getElementById('film').style.display = 'none'");
  const shot = async (name, target) => {   // the target stands in the lower half, so the title stays in the picture when it can
    if (target) rects[`${kind}-${name}`] = await b.eval(`(() => { const e = document.querySelector(${JSON.stringify(target)}); scrollTo(0, 0); let r = e.getBoundingClientRect();
      if (r.bottom > innerHeight - 16) scrollTo(0, r.bottom - innerHeight + 40); r = e.getBoundingClientRect(); return [r.x / innerWidth, r.y / innerHeight, r.width / innerWidth, r.height / innerHeight]; })()`);
    else await b.eval("scrollTo(0, 0)");
    await b.eval("document.querySelectorAll('.over-it').forEach((e) => e.classList.remove('over-it'))");   // left by b.drop
    await sleep(150); await b.shot(`${out}/${kind}-${name}.png`);
  };
  await b.until("document.querySelector('.results li')");
  await shot("open", kind === "phone" ? "#pickZip" : "#pick");
  if (kind !== "phone") await b.drop(`${games}/${game}`); else await b.choose("#zips", `${games}/${game}.zip`);
  await b.until('!document.getElementById("game").hidden && /%/.test(document.getElementById("size-small").innerText)', 90000);
  await shot("game", "#pack");
  await b.downloads(save); await b.click("#pack");
  for (let i = 0, last = -1; i < 9000; ++i) {   // one picture for every step of the progress bar
    const p = await b.eval('document.getElementById("allProgress").value'), done = /^Ready/.test(await b.text("queueTitle"));
    if (done) break;
    if (p > last + .12 && !(await b.eval('document.getElementById("queue").hidden'))) { last = p; await shot(`work${(rects[kind + "Steps"] = (rects[kind + "Steps"] ?? 0) + 1)}`); }
    await sleep(30);
  }
  await b.until('/^Ready/.test(document.getElementById("queueTitle").innerText)');
  await shot("done", kind !== "pc" ? "[data-do=zip]" : null);
  if (b.log.length) console.log(b.log.join("\n"));
  await b.close(); rmSync(save, { recursive: true });
}
writeFileSync(`${out}/rects-${only}.json`, JSON.stringify(rects));
console.log(rects);
