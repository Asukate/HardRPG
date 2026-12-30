import type { NextConfig } from "next";

// The folder of the site on GitHub Pages, such as "/HardRPG"
const base = process.env.SITE_BASE ?? "";

const nextConfig: NextConfig = {
  agentRules: false,
  output: "export",
  trailingSlash: true,
  images: { unoptimized: true },
  basePath: base,
  env: { NEXT_PUBLIC_BASE: base },
  turbopack: { root: process.cwd() },
};

export default nextConfig;
