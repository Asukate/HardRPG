import type { Metadata } from "next";
import { SiteShell } from "@/src/components/site-shell";
import { home, to } from "@/src/lib/site";
import "./globals.css";

export const metadata: Metadata = {
  title: { default: "HardRPG", template: "%s · HardRPG" },
  description: "RPG Maker games on the PS Vita.",
  icons: to("/emblem.svg"),
  metadataBase: new URL(home),
  openGraph: { siteName: "HardRPG", type: "website", images: [{ url: `${home}/share.jpg`, width: 1200, height: 630, alt: "HardRPG: RPG Maker games on the PS Vita" }] },
  twitter: { card: "summary_large_image" },
};

export default function RootLayout({ children }: Readonly<{ children: React.ReactNode }>) {
  return (
    <html lang="en">
      <body>
        <a className="skip-link" href="#main-content">Skip to content</a>
        <SiteShell>{children}</SiteShell>
      </body>
    </html>
  );
}
