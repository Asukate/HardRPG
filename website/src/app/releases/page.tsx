import type { Metadata } from "next";
import { dayText, releases } from "@/src/lib/releases";
import { home, repo, to } from "@/src/lib/site";

export const metadata: Metadata = { alternates: { canonical: `${home}/releases/` }, title: "Releases", description: "Every version of HardRPG and what changed in it." };

export default function ReleasesPage() {
  return (
    <div className="page">
      <header className="page-header split-header"><div><h1>Releases</h1><p>What changed in every version. Updating keeps your games, saves and settings.</p></div><a className="button ruby" href={`${repo}/releases/latest`} target="_blank" rel="noreferrer">Download the newest ↗</a></header>
      <ol className="releases">
        {releases.map((r) => <li key={r.id}><a href={to(`/releases/${r.id}/`)}><strong>{r.id}</strong><span>{r.about}</span><time dateTime={r.day}>{dayText(r.day)}</time></a></li>)}
      </ol>
      <p className="counts">The first test version, 0.1, came out on 1 October 2026. Every file is on <a href={`${repo}/releases`} target="_blank" rel="noreferrer">GitHub</a>.</p>
    </div>
  );
}
