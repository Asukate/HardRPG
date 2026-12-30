"use client";

import { useEffect, useRef } from "react";
import { to } from "@/src/lib/site";

/** The packer is its own small page (tools/packer/web). It grows with its content. */
export function PackerFrame() {
  const frame = useRef<HTMLIFrameElement>(null);
  useEffect(() => {
    const f = frame.current!;
    let watch: ResizeObserver | undefined;
    const fit = () => {
      const body = f.contentDocument?.body;
      if (!body || !f.contentDocument!.querySelector("main")) return;
      watch?.disconnect();
      watch = new ResizeObserver(() => { f.style.height = `${body.offsetHeight + 4}px`; });
      watch.observe(body);
    };
    f.addEventListener("load", fit);
    fit();
    return () => { f.removeEventListener("load", fit); watch?.disconnect(); };
  }, []);
  return <iframe ref={frame} className="packer-frame" title="Game Packer" src={to("/packer-app/index.html?site")} />;
}
