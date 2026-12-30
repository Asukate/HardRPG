import type { Metadata } from "next";
import { DocHeader } from "@/src/components/doc-layout";
import { home, repo } from "@/src/lib/site";

export const metadata: Metadata = { alternates: { canonical: `${home}/about/` }, title: "About", description: "About HardRPG." };
const made: [string, string, string][] = [["mkxp-z", "XP, VX and VX Ace games", "https://github.com/mkxp-z/mkxp-z"], ["EasyRPG Player", "2000 and 2003 games", "https://easyrpg.org/"], ["OpenDT", "Dante 98 games", "https://github.com/MaxSignal/OpenDT"], ["V8", "MV and MZ games", "https://v8.dev/"], ["vitaGL", "Drawing on the Vita", "https://github.com/Rinnegatamante/vitaGL"]];

export default function AboutPage() {
  return (
    <div className="page">
      <DocHeader title="About" description="HardRPG is free and open source, and developed by a solo developer, Asukate." />
      <section className="doc-section"><header><h2>Made with</h2></header><ul className="plain-links">{made.map(([n, what, url]) => <li key={n}><a href={url} target="_blank" rel="noreferrer"><strong>{n}</strong> {what} ↗</a></li>)}</ul></section>
      <section className="doc-section"><header><h2>Support it</h2></header><div className="doc-body"><p>A star on GitHub helps more players find HardRPG. Sponsors pay for the time and tools behind it.</p><p className="actions"><a className="button" href={repo} target="_blank" rel="noreferrer">Star on GitHub ↗</a><a className="button" href="https://github.com/sponsors/Asukate" target="_blank" rel="noreferrer">Sponsor ↗</a></p></div></section>
    </div>
  );
}
