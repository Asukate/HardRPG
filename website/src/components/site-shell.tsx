"use client";

import { usePathname } from "next/navigation";
import { useEffect, useRef, useState } from "react";
import { repo, to, version } from "@/src/lib/site";
import { Brand } from "./brand";

const groups: [string, [string, string, string?][]][] = [
  ["HardRPG", [["/", "Home"], ["/packer/", "Game Packer"], ["/games/", "Games"], ["/pokemon/", "Pokémon games", "New"], ["/features/", "Features"]]],
  ["Guides", [["/install/", "Install"], ["/report/", "Report a game"]]],
  ["Project", [["/releases/", "Releases"], ["/about/", "About"], [repo, "GitHub"], [`${repo}/releases/latest`, "Downloads"]]],
];

function Sidebar() {
  const path = usePathname().replace(/\/?$/, "/");
  return (
    <div className="sidebar-inner">
      <div className="sidebar-brand-row"><Brand /></div>
      <a href={to("/games/?find")} className="sidebar-search"><span aria-hidden="true">⌕</span><span>Search games</span></a>
      <nav className="sidebar-nav" aria-label="Primary navigation">
        {groups.map(([label, items]) => (
          <div className="nav-group" key={label}>
            <span className="nav-label">{label}</span>
            {items.map(([href, name, tag]) => {
              const away = href.startsWith("http"), active = href === "/" ? path === "/" : path.startsWith(href);
              return <a key={href} href={away ? href : to(href)} className={active ? "nav-item active" : "nav-item"} aria-current={active ? "page" : undefined} {...(away && { target: "_blank", rel: "noreferrer" })}><span>{name}</span><small>{away ? "↗" : tag}</small></a>;
            })}
          </div>
        ))}
      </nav>
      <div className="sidebar-footer"><span>Newest version</span><small>{version}</small></div>
    </div>
  );
}

export function SiteShell({ children }: { children: React.ReactNode }) {
  const [open, setOpen] = useState(false);
  const menu = useRef<HTMLButtonElement>(null), close = useRef<HTMLButtonElement>(null);
  useEffect(() => {
    if (!open) return;
    const button = menu.current, key = (e: KeyboardEvent) => e.key === "Escape" && setOpen(false);
    document.addEventListener("keydown", key);
    document.body.classList.add("nav-open");
    close.current?.focus();
    return () => { document.removeEventListener("keydown", key); document.body.classList.remove("nav-open"); button?.focus(); };
  }, [open]);
  return (
    <div className="site-shell">
      <aside className="desktop-sidebar"><Sidebar /></aside>
      <div className="mobile-sheet" data-open={open} inert={!open}>
        <button className="sheet-overlay" aria-label="Close navigation" onClick={() => setOpen(false)} />
        <aside className="sheet-panel"><button className="sheet-close" aria-label="Close navigation" ref={close} onClick={() => setOpen(false)}>×</button><Sidebar /></aside>
      </div>
      <div className="content-column" inert={open}>
        <header className="topbar"><Brand />
          <button ref={menu} className="menu-button" aria-label="Open navigation" aria-expanded={open} onClick={() => setOpen(true)}>
            <svg viewBox="0 0 16 16" fill="none" stroke="currentColor" strokeWidth="1.5" aria-hidden="true"><path d="M1 3.5h14M1 8h14M1 12.5h14" /></svg>
          </button>
        </header>
        <main id="main-content">{children}</main>
        <footer className="site-footer"><p>HardRPG does not include games. Use games you own. Game names and pictures belong to their makers.</p></footer>
      </div>
    </div>
  );
}
