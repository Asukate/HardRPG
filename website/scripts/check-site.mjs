// Checks the built site in a headless Chromium at phone, small phone and computer width: every page and link inside it, errors in the
// console, requests to other hosts, pages wider than the screen, pictures that do not load.
//   scripts/check-site.mjs URL [SHOTS_FOLDER]
import { readdirSync } from "node:fs";
import { join } from "node:path";
const [url, shots] = process.argv.slice(2), root = new URL(url), out = join(import.meta.dirname, "../out");
import { browser, sleep } from "../../tests/packer/cdp.mjs";
const pages = readdirSync(out, { recursive: true }).filter((f) => f.endsWith("index.html") && !f.startsWith("_")).map((f) => f.slice(0, -10)).sort();
const bad = [], links = new Set(), away = new Set();
await Promise.all([["phone", 390, 844, 2], ["computer", 1360, 900, 1], ["small", 320, 640, 1]].flatMap((v) => [0, 1, 2, 3].map((n) => [...v, n])).map(async ([kind, width, height, scale, part]) => {
  const b = await browser({ width, height, scale, origin: root.origin });
  await b.send("Emulation.setDeviceMetricsOverride", { width, height, deviceScaleFactor: scale, mobile: kind !== "computer" });
  for (const p of pages.filter((_, i) => i % 4 === part)) {
    b.log.length = b.requests.length = 0;
    const say = (what) => bad.push(`${kind} /${p}: ${what}`);
    await b.open(root + p);
    await b.eval(`(async () => { for (const i of document.images) i.loading = "eager"; await Promise.all([...document.images].map((i) => i.decode().catch(() => {}))); })()`);
    const r = await b.eval(`({ over: document.documentElement.scrollWidth - innerWidth, pictures: [...document.images].filter((i) => !i.naturalWidth).map((i) => i.src), titles: document.querySelectorAll("h1").length, title: document.title,
      wide: [...document.querySelectorAll("main *")].filter((e) => e.getBoundingClientRect().right > innerWidth + 1 && !e.closest("pre")).slice(0, 3).map((e) => e.tagName + "." + e.className),
      links: [...document.links].map((a) => a.href) })`);
    if (r.over > 0 || r.wide.length) say(`wider than the screen by ${r.over}: ${r.wide}`);
    if (r.pictures.length) say(`pictures missing: ${r.pictures}`);
    if (!r.title) say("no title");
    b.log.forEach(say);
    b.requests.filter((u) => /^http/.test(u) && !u.startsWith(root.origin)).forEach((u) => say(`asks another host: ${u}`));
    r.links.forEach((l) => (l.startsWith(root.origin) ? links : away).add(l.split("#")[0]));
    if (shots && kind !== "small" && p.split("/").length < 3) {
      await sleep(300);
      await b.shot(join(shots, `${p.replace(/\//g, "") || "home"}-${kind}.png`), true);
    }
  }
  await b.close();
}));
for (let i = 0, all = [...links]; i < all.length; i += 8) await Promise.all(all.slice(i, i + 8).map(async (l) => { const r = await fetch(l); if (!r.ok) bad.push(`link ${l}: ${r.status}`); }));
console.log(`${pages.length} pages at three widths; ${links.size} links inside the site, ${away.size} to other sites`);
if (process.env.AWAY) console.log([...away].sort().join("\n"));
console.log(bad.length ? bad.join("\n") : "all good");
process.exit(bad.length ? 1 : 0);
