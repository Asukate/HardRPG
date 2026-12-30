"use client";

import { useEffect, useRef, useState } from "react";
import { to } from "@/src/lib/site";

/** A film without sound. It plays by itself, except for people who asked their system for less motion. It can always be paused; `controls` adds the bar to go back in a guide. */
export function Film({ name, poster, controls, width, height, label }: { name: string; poster?: string; controls?: boolean; width: number; height: number; label: string }) {
  const video = useRef<HTMLVideoElement>(null);
  const [playing, setPlaying] = useState(false);
  useEffect(() => { if (!matchMedia("(prefers-reduced-motion: reduce)").matches) video.current!.play().catch(() => {}); }, []);
  return (
    <div className="tour">
      <video ref={video} src={to(`/app/${name}.mp4`)} poster={poster && to(`/app/${poster}`)} width={width} height={height} muted loop playsInline controls={controls} preload="metadata" onPlay={() => setPlaying(true)} onPause={() => setPlaying(false)} aria-label={label} />
      {!controls && <button type="button" className="button" onClick={() => (playing ? video.current!.pause() : video.current!.play())}>{playing ? "Pause" : "Play"}</button>}
    </div>
  );
}
