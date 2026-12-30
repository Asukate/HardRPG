"use client";

import { useDeferredValue, useEffect, useMemo, useRef, useState } from "react";
import { shortEngineLabels, statusLabels, type Engine, type Status } from "@/src/lib/game-schema";
import { to } from "@/src/lib/site";

/** Title, engine, status, id or page elsewhere, and what only known games have. */
export interface Row { title: string; engine: Engine; status: Status; id?: string; url?: string; fps?: string; adult?: boolean; completed?: boolean; shot?: boolean; find: string }

const plain = (s: string) => s.normalize("NFKD").replace(/[\u0300-\u036f]/g, "").toLowerCase().replace(/[^\p{L}\p{N}]+/gu, " ").trim();
const engineOf = (e: Engine) => (e === "xp-essentials" ? "xp" : e);
const STEP = 60;

export function GamesList({ known, more }: { known: Omit<Row, "find">[]; more: number }) {
  const [text, setText] = useState("");
  const [engine, setEngine] = useState("all");
  const [status, setStatus] = useState("tested");
  const [adult, setAdult] = useState(false);
  const [shown, setShown] = useState(STEP);
  const [catalogue, setCatalogue] = useState<Row[]>([]);
  const end = useRef<HTMLDivElement>(null);
  const box = useRef<HTMLInputElement>(null);
  const query = useDeferredValue(text);
  const first = useMemo<Row[]>(() => known.map((g) => ({ ...g, find: plain(g.title) })), [known]);

  useEffect(() => {
    const p = new URLSearchParams(location.search);
    // The page is static, so what the address asks for is known only here.
    /* eslint-disable react-hooks/set-state-in-effect */
    if (p.get("q")) setText(p.get("q")!);
    if (p.get("engine")) setEngine(p.get("engine")!);
    if (p.get("status")) setStatus(p.get("status")!);
    if (p.has("adult")) setAdult(true);
    if (p.has("find")) box.current?.focus();
    /* eslint-enable react-hooks/set-state-in-effect */
    const key = (e: KeyboardEvent) => {
      if (e.key === "/" && !(e.target as HTMLElement).closest("input, select, textarea")) { e.preventDefault(); box.current?.focus(); }
    };
    document.addEventListener("keydown", key);
    fetch(to("/catalogue.json")).then((r) => r.json()).then((c: { engines: Engine[]; games: [string, number, number][] }) =>
      setCatalogue(c.games.map(([title, e, rmn]) => ({ title, engine: c.engines[e], status: "untested", url: rmn ? `https://rpgmaker.net/games/${rmn}/` : undefined, find: plain(title) }))));
    return () => document.removeEventListener("keydown", key);
  }, []);

  const { rows, hidden } = useMemo(() => {
    const words = plain(query).split(" ").filter(Boolean);
    let hidden = 0;
    // A search looks everywhere; the list alone starts with tested games.
    const fits = (g: Row) => (engine === "all" || engineOf(g.engine) === engine) &&
      (status === "all" || (status === "tested" ? words.length > 0 || g.status !== "untested" : g.status === status)) &&
      words.every((w) => g.find.includes(w)) && (adult || !g.adult || (++hidden, false));
    const rows = [...first.filter(fits), ...(status === "runs" || status === "partial" || status === "broken" ? [] : catalogue.filter(fits))];
    if (words.length) { const q = words.join(" "); rows.sort((a, b) => Number(b.find.startsWith(q)) - Number(a.find.startsWith(q))); }
    return { rows, hidden };
  }, [first, catalogue, query, engine, status, adult]);

  useEffect(() => {
    const p = new URLSearchParams();
    if (query) p.set("q", query);
    if (engine !== "all") p.set("engine", engine);
    if (status !== "tested") p.set("status", status);
    if (adult) p.set("adult", "1");
    const t = setTimeout(() => history.replaceState(null, "", location.pathname + (p.size ? `?${p}` : "")), 300);
    return () => clearTimeout(t);
  }, [query, engine, status, adult]);

  useEffect(() => {
    const seen = new IntersectionObserver((e) => { if (e[0].isIntersecting) setShown((n) => n + STEP); }, { rootMargin: "900px" });
    if (end.current) seen.observe(end.current);
    return () => seen.disconnect();
  }, [shown, rows]);

  const change = <T,>(set: (v: T) => void) => (v: T) => { set(v); setShown(STEP); };
  return (
    <div className="games-list">
      <div className="search-field">
        <span aria-hidden="true">⌕</span>
        <label className="sr-only" htmlFor="game-search">Search games</label>
        <input ref={box} id="game-search" type="search" value={text} onChange={(e) => change(setText)(e.target.value)} placeholder="Name of a game" autoComplete="off" />
        <kbd>/</kbd>
      </div>
      <Choice label="Result" value={status} onChange={change(setStatus)} options={[["tested", "All tested"], ["runs", statusLabels.runs], ["partial", statusLabels.partial], ["broken", statusLabels.broken], ["untested", statusLabels.untested], ["all", "Everything"]]} />
      <Choice label="Made with" value={engine} onChange={change(setEngine)} options={[["all", "All"], ["xp", "XP"], ["vx", "VX"], ["vx-ace", "VX Ace"], ["mv", "MV"], ["mz", "MZ"], ["2000-2003", "2000/2003"], ["dante98", "Dante 98"]]} />
      <div className="results-meta">
        <span aria-live="polite"><b>{rows.length.toLocaleString("en")}</b> {rows.length === 1 ? "game" : "games"}</span>
        <label className="check"><input type="checkbox" checked={adult} onChange={(e) => change(setAdult)(e.target.checked)} /> Show 18+ games{hidden > 0 && ` (${hidden})`}</label>
      </div>
      <ul className="rows">
        {rows.slice(0, shown).map((g, i) => <GameRow g={g} key={(g.id ?? "") + g.title + i} />)}
      </ul>
      {rows.length === 0 && (
        <div className="empty-results"><h2>No games found.</h2><p>{hidden ? `${hidden} 18+ ${hidden === 1 ? "game matches" : "games match"}. Tick “Show 18+ games” to see ${hidden === 1 ? "it" : "them"}.` : catalogue.length || !more ? "It may still work. Try it and tell us how it went." : "Loading more games…"}</p><a className="button" href={to("/report/")}>Report a game</a></div>
      )}
      {rows.length > shown && <div ref={end} className="more">Loading more</div>}
    </div>
  );
}

function GameRow({ g }: { g: Row }) {
  const inside = (
    <>
      {/* eslint-disable-next-line @next/next/no-img-element */}
      {g.shot ? <img src={to(`/shots/${g.id}-s.webp`)} alt="" width={84} height={48} loading="lazy" decoding="async" /> : <span className="no-shot">{shortEngineLabels[g.engine]}</span>}
      <span className="game-cell"><strong>{g.title}</strong><small>{[g.shot && shortEngineLabels[g.engine], g.engine === "xp-essentials" && "Pokémon Essentials", g.adult && "18+", g.completed && "Played to the end"].filter(Boolean).join(" · ")}</small></span>
      <span className="fps">{g.fps}</span>
      <span className={`badge status-${g.status}`}>{statusLabels[g.status]}</span>
      <i aria-hidden="true">{g.id ? "→" : g.url ? "↗" : ""}</i>
    </>
  );
  return <li>{g.id ? <a href={to(`/games/${g.id}/`)}>{inside}</a> : g.url ? <a href={g.url} rel="noreferrer" target="_blank">{inside}</a> : <div>{inside}</div>}</li>;
}

function Choice({ label, value, onChange, options }: { label: string; value: string; onChange: (v: string) => void; options: [string, string][] }) {
  return (
    <div className="choice" role="group" aria-label={label}>
      <span>{label}</span>
      {options.map(([k, name]) => <button type="button" key={k} aria-pressed={k === value} onClick={() => onChange(k)}>{name}</button>)}
    </div>
  );
}
