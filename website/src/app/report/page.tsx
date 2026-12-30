import type { Metadata } from "next";
import { DocHeader } from "@/src/components/doc-layout";
import { home, repo } from "@/src/lib/site";

export const metadata: Metadata = { alternates: { canonical: `${home}/report/` }, title: "Report a game", description: "Tell us how a game ran on your PS Vita." };
export default function ReportPage() {
  return (
    <div className="page">
      <DocHeader title="Report a game" description="Tell us how a game ran, also when it ran well. You need a free GitHub account." />
      <div className="cards two">
        <a href={`${repo}/issues/new?template=03-game-compatibility.yml`} target="_blank" rel="noreferrer"><h2>I tested a game ↗</h2><p>Say how it ran and how far you played.</p></a>
        <a href={`${repo}/issues/new?template=01-bug-report.yml`} target="_blank" rel="noreferrer"><h2>Something went wrong ↗</h2><p>Say what happened and add the error report from HardRPG.</p></a>
      </div>
      <section className="doc-section"><header><h2>What to write</h2></header><ul className="bullets"><li>The game’s name and version, and where you got it</li><li>Your HardRPG version</li><li>How long you played</li><li>For a problem: a save from just before it</li></ul></section>
    </div>
  );
}
