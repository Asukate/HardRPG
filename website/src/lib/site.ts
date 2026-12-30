export const version = "0.8.0 Beta";
export const repo = "https://github.com/Asukate/HardRPG";
/** Where the site lives. HardRPG, its README and a QR code on the Vita point to home/packer/, so that address must not change. */
export const home = "https://asukate.github.io/HardRPG";

/** Links are plain anchors: every page is a static file, and leaving the packer must ask first. */
export const base = process.env.NEXT_PUBLIC_BASE ?? "";
export const to = (path: string) => base + path;
