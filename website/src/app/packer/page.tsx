import type { Metadata } from "next";
import { home } from "@/src/lib/site";
import { PackerFrame } from "@/src/components/packer-frame";

export const metadata: Metadata = { alternates: { canonical: `${home}/packer/` }, title: "Game Packer", description: "Make a smaller copy of an RPG Maker game for HardRPG, inside your browser." };

export default function PackerPage() {
  return <div className="page packer-page"><PackerFrame /></div>;
}
