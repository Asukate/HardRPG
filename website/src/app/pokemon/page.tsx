import type { Metadata } from "next";
import { games, hasCover, hasShot } from "@/src/lib/games";
import { pokemon } from "@/src/lib/releases";
import { home, repo, to } from "@/src/lib/site";

export const metadata: Metadata = { alternates: { canonical: `${home}/pokemon/` }, title: "Pokémon fan games", description: "Play Pokémon Uranium, Infinite Fusion, Insurgence, Reborn and more on the PS Vita with HardRPG." };

export default function PokemonPage() {
  return (
    <div className="page">
      <section className="lead-game">
        <div>
          <h1>Pokémon fan games on your Vita</h1>
          <p>HardRPG 0.8 plays games made with Pokémon Essentials. Copy one to your Vita like any other game and start your journey.</p>
          <div className="actions"><a className="button ruby" href={to("/install/")}>Install HardRPG</a><a className="button" href={`${repo}/issues/43`} target="_blank" rel="noreferrer">Playing another one? Tell us ↗</a></div>
        </div>
        {/* eslint-disable-next-line @next/next/no-img-element */}
        <img src={to("/shots/pokemon-uranium.webp")} alt="Pokémon Uranium running on a PS Vita" width={725} height={544} />
      </section>
      <section>
        <ul className="covers">
          {pokemon.map((g) => (
            <li key={g.id}><a href={to(`/games/${g.id}/`)}>
              <span className={`cover${hasCover(g.id) ? "" : " only-shot"}`}>
                {/* eslint-disable-next-line @next/next/no-img-element */}
                {hasCover(g.id) && <img src={to(`/covers/${g.id}.webp`)} alt="" width={400} height={600} loading="lazy" decoding="async" />}
                {/* eslint-disable-next-line @next/next/no-img-element */}
                {hasShot(g.id) && <span className="peek"><img src={to(`/shots/${g.id}.webp`)} alt="" loading="lazy" decoding="async" /></span>}
              </span>
              <strong>{g.title.replace("Pokémon ", "")}</strong><small>{g.speed}</small>
            </a></li>
          ))}
        </ul>
        <p className="counts">These games have their own speed: 40 fps for most of them, 50 for Uranium. Is your game too big for the memory card? The <a href={to("/packer/")}>Game Packer</a> shows how much space you could save.</p>
      </section>
      <section>
        <h2 className="sources-title">Where to get them</h2>
        <p className="counts">Get these games only from the people who make them. Fake download sites copy their names and often come first in a web search.</p>
        <ul className="sources">
          {pokemon.map((g) => ({ ...g, links: games.find((x) => x.id === g.id)?.links ?? [] })).filter((g) => g.links.length > 0).map((g) => (
            <li key={g.id}><strong>{g.title.replace("Pokémon ", "")}</strong><span>{g.links.map((l) => <a key={l.url} href={l.url} target="_blank" rel="noreferrer">{l.store} ↗</a>)}</span></li>
          ))}
        </ul>
        <p className="counts">HardRPG does not host or make these games, and is not affiliated with Nintendo or The Pokémon Company.</p>
      </section>
    </div>
  );
}
