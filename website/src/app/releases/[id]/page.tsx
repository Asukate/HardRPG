import type { Metadata } from "next";
import { notFound } from "next/navigation";
import { Markdown } from "@/src/components/markdown";
import { dayText, releases, tagOf } from "@/src/lib/releases";
import { home, repo, to } from "@/src/lib/site";

export const dynamicParams = false;
export const generateStaticParams = () => releases.map((r) => ({ id: r.id }));
type Props = { params: Promise<{ id: string }> };

export async function generateMetadata({ params }: Props): Promise<Metadata> {
  const id = (await params).id, r = releases.find((x) => x.id === id);
  if (!r) return {};
  return { alternates: { canonical: `${home}/releases/${id}/` }, title: r.name, description: `What changed in ${r.name}${r.about && `: ${r.about}`}.` };
}

export default async function ReleasePage({ params }: Props) {
  const id = (await params).id, n = releases.findIndex((x) => x.id === id), r = releases[n];
  if (!r) notFound();
  return (
    <div className="page">
      <a className="back-link" href={to("/releases/")}>← All releases</a>
      <header className="page-header split-header"><div><h1>{r.name}</h1><p>{dayText(r.day)}</p></div><a className="button" href={`${repo}/releases/tag/${tagOf(r)}`} target="_blank" rel="noreferrer">Get this version ↗</a></header>
      <article className="notes">
        {id === "0.8.0" && <p><a className="text-link" href={to("/pokemon/")}>See the Pokémon games with pictures</a></p>}
        <Markdown text={r.text} />
      </article>
      <nav className="older" aria-label="Other releases">{releases[n + 1] && <a className="text-link" href={to(`/releases/${releases[n + 1].id}/`)}>Older: {releases[n + 1].id}</a>}{releases[n - 1] && <a className="text-link" href={to(`/releases/${releases[n - 1].id}/`)}>Newer: {releases[n - 1].id}</a>}</nav>
    </div>
  );
}
