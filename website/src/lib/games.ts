import fs from "node:fs";
import path from "node:path";
import type { KnownGame, Status } from "./game-schema";

const read = (file: string) => JSON.parse(fs.readFileSync(path.join(process.cwd(), file), "utf8"));
const order: Record<Status, number> = { runs: 0, partial: 1, broken: 2, untested: 3 };

/** Pages of the games' own makers, taken from the games' files and checked by hand. Never a link to a file. */
const official = read("data/official-sources.json") as Record<string, KnownGame["links"]>;
export const games: KnownGame[] = (read("data/known-games.json") as KnownGame[])
  .map((g) => (official[g.id] ? { ...g, links: official[g.id] } : g))
  .sort((a, b) => order[a.status] - order[b.status] || a.title.localeCompare(b.title, "en"));
export const catalogueSize: number = read("public/catalogue.json").games.length;
export const hasShot = (id: string) => fs.existsSync(path.join(process.cwd(), "public/shots", `${id}.webp`));
export const hasCover = (id: string) => fs.existsSync(path.join(process.cwd(), "public/covers", `${id}.webp`));
export const count = (status: Status) => games.filter((g) => g.status === status).length;
