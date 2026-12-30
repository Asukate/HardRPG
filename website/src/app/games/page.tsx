import type { Metadata } from "next";
import { GamesList } from "@/src/components/games-list";
import { catalogueSize, count, games, hasShot } from "@/src/lib/games";
import { home, to } from "@/src/lib/site";

export const metadata: Metadata = { alternates: { canonical: `${home}/games/` }, title: "Games", description: "Which RPG Maker games run on the PS Vita with HardRPG, with frame rates and known problems." };

export default function GamesPage() {
  const rows = games.map((g) => ({ title: g.title, engine: g.engine, status: g.status, id: g.id, fps: g.fpsText, adult: g.adult, completed: g.completed, shot: hasShot(g.id) }));
  return (
    <div className="page">
      <header className="page-header split-header">
        <div><h1>Games</h1><p>{count("runs")} games run on HardRPG so far, and the list keeps growing. Search for yours.</p></div>
        <a className="button primary" href={to("/report/")}>Report a game</a>
      </header>
      <GamesList known={rows} more={catalogueSize} />
    </div>
  );
}
