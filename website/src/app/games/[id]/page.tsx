import type { Metadata } from "next";
import { notFound } from "next/navigation";
import { games, hasShot } from "@/src/lib/games";
import { engineLabels, statusLabels, statusMeaning } from "@/src/lib/game-schema";
import { home, repo, to } from "@/src/lib/site";

export const dynamicParams = false;
export const generateStaticParams = () => games.map((g) => ({ id: g.id }));
type Props = { params: Promise<{ id: string }> };

export async function generateMetadata({ params }: Props): Promise<Metadata> {
  const id = (await params).id, g = games.find((x) => x.id === id);
  return g ? { alternates: { canonical: `${home}/games/${id}/` }, title: g.title, description: `${g.title} on the PS Vita with HardRPG: ${statusLabels[g.status]}. ${statusMeaning[g.status]}` } : {};
}

export default async function GamePage({ params }: Props) {
  const id = (await params).id, g = games.find((x) => x.id === id);
  if (!g) notFound();
  return (
    <div className="page game-page">
      <a className="back-link" href={to("/games/")}>← All games</a>
      <header className="game-header">
        <div>
          <h1>{g.title}</h1>
          <p>{engineLabels[g.engine]}{g.developer && ` · ${g.developer}`}{g.edition && ` · ${g.edition}`}{g.adult && " · 18+"}</p>
        </div>
      </header>
      <div className="game-body">
        <div>
          {/* eslint-disable-next-line @next/next/no-img-element */}
          {hasShot(g.id) && <figure><img className="shot" src={to(`/shots/${g.id}.webp`)} alt={`${g.title}`} />{g.id !== "pokemon-rejuvenation" && <figcaption>Taken on a PS Vita.</figcaption>}</figure>}
          <section><h2>How it runs</h2>
            <p>{g.notes || (g.status === "untested" ? "Own this game? Try it and tell us how it runs." : statusMeaning[g.status])}</p>
          </section>
          {g.issues.length > 0 && <section><h2>Reports</h2><ul className="plain-links">{g.issues.map((n) => <li key={n}><a href={`${repo}/issues/${n}`} target="_blank" rel="noreferrer">Issue #{n} on GitHub ↗</a></li>)}</ul></section>}
        </div>
        <aside>
          <dl className="facts">
            <div><dt>Result</dt><dd><span className={`badge status-${g.status}`}>{statusLabels[g.status]}</span></dd></div>
            {g.fpsText && <div><dt>Frame rate</dt><dd>{g.fpsText}</dd></div>}
            {g.completed && <div><dt>Played to the end</dt><dd>Yes</dd></div>}
          </dl>
          {g.fpsText && g.engine === "xp" && <p className="note-small">Full speed is 40 fps for most RPG Maker XP games.</p>}
          {g.links.length > 0 && <div className="get"><h2>Get the game</h2>{g.links.map((l) => <a className="button" key={l.url} href={l.url} target="_blank" rel="noreferrer">{l.store} ↗</a>)}</div>}
          <a className="button primary" href={to("/report/")}>Report your result</a>
        </aside>
      </div>
    </div>
  );
}
