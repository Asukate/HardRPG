import type { Metadata } from "next";
import { Film } from "@/src/components/film";
import { count, games, hasShot } from "@/src/lib/games";
import { shortEngineLabels } from "@/src/lib/game-schema";
import { home, to, version } from "@/src/lib/site";
import packed from "@/public/packer-app/results.json";

export const metadata: Metadata = { alternates: { canonical: `${home}/` }, title: { absolute: "HardRPG: RPG Maker games on the PS Vita" }, description: "HardRPG plays RPG Maker XP, VX, VX Ace, 2000, 2003, Dante 98, MV and MZ games on the PS Vita." };
const strip = ["to-the-moon", "look-outside", "hylics", "the-witchs-house", "the-coffin-of-andy-and-leyley", "lisa-the-painful", "mogeko-castle", "red-hoods-woods"];
const example = packed.games.find((g) => g.game === "Look Outside")!;

export default function Home() {
  return (
    <div className="page home">
      <section className="hero">
        <h1>Play your RPG Maker games on PS Vita</h1>
        <p>Copy your games to the Vita, open HardRPG and pick one. It is free.</p>
        <div className="actions"><a className="button ruby" href={to("/install/")}>Install HardRPG</a><a className="button" href={to("/packer/")}>Pack a game</a><a className="button" href={to("/games/")}>See which games run</a></div>
        <Film name="tour" poster="tour.webp" width={1200} height={542} label="The HardRPG library on a PS Vita, then several games running" />
        <p className="caption">Plays games made with RPG Maker XP, VX, VX Ace, 2000, 2003, Dante 98, MV and MZ. Newest version: {version}.</p>
      </section>
      <section className="lead-game">
        <div>
          <h2>HardRPG 0.8 plays Pokémon fan games</h2>
          <p>Uranium, Infinite Fusion, Insurgence, Reborn, Rejuvenation and more, on your Vita.</p>
          <div className="actions"><a className="button" href={to("/pokemon/")}>See the Pokémon games</a></div>
          <p className="counts">MV and MZ games are faster and crash far less, and dozens of new games run. <a href={to("/releases/0.8.0/")}>Everything in 0.8</a></p>
        </div>
        {/* eslint-disable-next-line @next/next/no-img-element */}
        <a href={to("/pokemon/")}><img src={to("/shots/pokemon-infinite-fusion.webp")} alt="Pokémon Infinite Fusion running on a PS Vita" width={725} height={544} loading="lazy" decoding="async" /></a>
      </section>
      <section className="packer-link">
        <div><h2>Memory card full?</h2><p>See how much space you could save before you pack a game in your browser. Nothing is uploaded.</p><a className="button" href={to("/packer/")}>Open the Game Packer</a></div>
        <p className="shrink"><span>Look Outside</span><i aria-hidden="true" /><b>{(example.before / 1000).toFixed(2)} GB</b><i aria-hidden="true" style={{ width: `${100 * example.after / example.before}%` }} /><b>{example.after} MB after packing</b></p>
      </section>
      <section>
        <h2>Running on the Vita</h2>
        <div className="strip">
          {strip.map((id) => games.find((g) => g.id === id)).filter((g) => g && hasShot(g.id)).map((g) => (
            <a href={to(`/games/${g!.id}/`)} key={g!.id}>
              {/* eslint-disable-next-line @next/next/no-img-element */}
              <img src={to(`/shots/${g!.id}.webp`)} alt="" loading="lazy" decoding="async" />
              <strong>{g!.title}</strong><small>{shortEngineLabels[g!.engine]}{g!.fpsText && ` · ${g!.fpsText}`}</small>
            </a>
          ))}
        </div>
        <p className="counts"><a href={to("/games/?status=runs")}>{count("runs")} games run</a> on HardRPG so far. Played one that is not on the list? <a href={to("/report/")}>Tell us</a>.</p>
      </section>
    </div>
  );
}
