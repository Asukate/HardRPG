import { to } from "@/src/lib/site";

export function Brand() {
  return (
    <a className="brand" href={to("/")} aria-label="HardRPG home">
      {/* eslint-disable @next/next/no-img-element */}
      <img src={to("/emblem.svg")} alt="" width={30} height={30} />
      <img src={to("/wordmark.svg")} alt="HardRPG" width={112} />
    </a>
  );
}
