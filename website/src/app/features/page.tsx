import type { Metadata } from "next";
import { home, to } from "@/src/lib/site";

export const metadata: Metadata = { alternates: { canonical: `${home}/features/` }, title: "Features", description: "What HardRPG can do on the PS Vita." };
const parts: [string, string, string, string[]][] = [
  ["launcher-home", "A library with covers", "See your games as covers, as a grid or as a list. HardRPG finds the covers and pictures online for you.", ["Search and favourites", "Hear a game’s title music when you select it", "English, Español, Português, 日本語 and 简体中文"]],
  ["launcher-controls", "Any button, any key", "Choose what every button does. Games made for a PC keyboard work too.", ["Use the touch screen and the rear pad as buttons", "Tap to walk, or move a mouse pointer with the right stick", "Every game keeps its own buttons"]],
  ["in-game-keyboard", "A keyboard when a game needs one", "Tap the keyboard icon next to the game. When a game asks for a name, the keyboard opens by itself.", []],
  ["launcher-game-settings", "A menu inside every game", "Hold L + R + Start, or tap the ☰ icon. Change buttons, picture, sound and speed while you play.", ["Cheats: gold, items, levels, god mode, teleport", "Play faster, up to double speed (L + R)", "Make quiet games louder", "Show frame rate, memory and battery"]],
  ["launcher-resume", "Your progress is safe", "If a game crashes, start it again. You continue from the last map or battle. Your own saves are not changed.", ["Leave a game and come back to the same moment", "HardRPG keeps five older copies of each save"]],
];

export default function FeaturesPage() {
  return (
    <div className="page">
      <header className="page-header"><h1>Features</h1><p>What HardRPG can do for you, besides running the games.</p></header>
      {parts.map(([image, title, text, list], i) => (
        <section className="feature" key={image}>
          {/* eslint-disable-next-line @next/next/no-img-element */}
          <img src={to(`/app/${image}.webp`)} alt="" width={960} height={544} loading={i ? "lazy" : undefined} decoding="async" />
          <div><h2>{title}</h2><p>{text}</p>{list.length > 0 && <ul>{list.map((l) => <li key={l}>{l}</li>)}</ul>}</div>
        </section>
      ))}
    </div>
  );
}
