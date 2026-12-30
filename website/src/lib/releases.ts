import fs from "node:fs";
import path from "node:path";

/** Every release, newest first: number, day, what it was about. The text of each is docs/RELEASE-NOTES-<number>.md. */
const list: [string, string, string][] = [
  ["0.8.0", "2026-12-30", "Pokémon Essentials games, smaller games, far fewer memory crashes"],
  ["0.7.5", "2026-12-16", "Faster MV and MZ games, 15 game fixes"],
  ["0.7.0", "2026-12-07", "RPG Maker MV and MZ games"],
  ["0.6.2", "2026-11-30", "Games that stopped at the start, Exit Fate’s lava"],
  ["0.6.1", "2026-11-24", "Steam achievements, a smoother Cat in the Box"],
  ["0.6.0", "2026-11-17", "Dante 98 games, cheats, save backups, a new menu in games"],
  ["0.5.3", "2026-11-13", "Person of Courage starts, Mysta’s Vore RPG fixes"],
  ["0.5.2", "2026-11-10", "Faster LISA: The Joyful, Ao Oni R and N.P.C. Dreams"],
  ["0.5.1", "2026-11-04", "Fixes for BLACK SOULS II"],
  ["0.5.0", "2026-11-04", "Finding Paradise and Exit Fate"],
  ["0.4.9", "2026-11-02", "Mario The Music Box, faster XP games"],
  ["0.4.8", "2026-10-31", "Hello Charlotte EP1, font sizes, clearer error reports"],
  ["0.4.7", "2026-10-29", "Large windows in BLACK SOULS II"],
  ["0.4.6", "2026-10-29", "Shin Megami Tensei VX, faster drawing and loading"],
  ["0.4.5", "2026-10-27", "Crash rescue and a list view"],
  ["0.4.0", "2026-10-24", "A new library"],
  ["0.3.1", "2026-10-19", "Five crashes fixed"],
  ["0.3.0", "2026-10-14", "More games, and buttons you can change per game"],
  ["0.2.1", "2026-10-06", "Game search, touch scrolling, faster battles"],
];
export interface Release { id: string; name: string; day: string; about: string; text: string }
export const releases: Release[] = list.map(([id, day, about]) => {
  const [head, ...rest] = fs.readFileSync(path.join(process.cwd(), `../docs/RELEASE-NOTES-${id}.md`), "utf8").split("\n");
  return { id, day, about, name: head.replace(/^#\s*(mkxp-z-vita \/ )?/, ""), text: rest.join("\n").replaceAll("Asukate/mkxp-z-vita", "Asukate/HardRPG") };
});
export const tagOf = (r: Release) => `v${r.id}-${r.name.includes("Beta") ? "beta" : "alpha"}`;
export const dayText = (day: string) => new Date(`${day}T12:00:00Z`).toLocaleDateString("en", { day: "numeric", month: "long", year: "numeric", timeZone: "UTC" });

/** The Pokémon games and their speeds, from the table in the 0.8 notes. */
export const pokemon = [...releases[0].text.matchAll(/^\| (Pokémon [^|]*?) \| ([^|]*?fps) \|$/gm)]
  .map(([, title, speed]) => ({ title, speed, id: title.normalize("NFD").replace(/[\u0300-\u036f]/g, "").toLowerCase().replace(/ /g, "-") }));
