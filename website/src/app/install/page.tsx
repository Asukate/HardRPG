import type { Metadata } from "next";
import { Film } from "@/src/components/film";
import { DocHeader, DocRail, DocSection } from "@/src/components/doc-layout";
import { home, repo, to } from "@/src/lib/site";

export const metadata: Metadata = { alternates: { canonical: `${home}/install/` }, title: "Install", description: "Install HardRPG on a PS Vita and add your RPG Maker games." };
const rtps = [["XP", "https://assets.rpgmakerweb.com/xp_rtp104e.exe", "Standard"], ["VX", "https://assets.rpgmakerweb.com/vx_rtp102e.zip", "RPGVX"], ["VX Ace", "https://assets.rpgmakerweb.com/RPGVXAce_RTP.zip", "RPGVXAce"], ["2000", "https://assets.rpgmakerweb.com/rpg2000_rtp_installer.exe", "2000"], ["2003", "https://assets.rpgmakerweb.com/rpg2003_rtp_installer.zip", "2003"]];

// eslint-disable-next-line @next/next/no-img-element
const Picture = ({ name, width, height, alt }: { name: string; width: number; height: number; alt: string }) => <img className="guide-picture" src={to(`/guide/${name}.webp`)} width={width} height={height} alt={alt} loading="lazy" decoding="async" />;

export default function InstallPage() {
  return (
    <div className="page doc-page">
      <DocHeader title="Install" description="For a PS Vita or PS TV with homebrew (HENkaku or Ensō). It takes about five minutes." aside={<a className="button ruby" href={`${repo}/releases/latest`} target="_blank" rel="noreferrer">Download HardRPG ↗</a>} />
      <div className="doc-layout">
        <article>
          <Film name="install" controls width={1280} height={720} label="Every step: download HardRPG, install it with VitaShell, copy a game folder to the Vita and play" />
          <DocSection id="download" title="1. Download HardRPG">
            <p>On your PC, open the <a className="text-link" href={`${repo}/releases/latest`} target="_blank" rel="noreferrer">newest release on GitHub</a>. Under Assets, click <strong>HardRPG-0.8.0.vpk</strong>.</p>
            <Picture name="github" width={1265} height={235} alt="The Assets list of the release on GitHub, with HardRPG-0.8.0.vpk at the top" />
          </DocSection>
          <DocSection id="copy" title="2. Copy it to the Vita">
            <p>Connect the Vita to your PC with its USB cable. On the Vita, open <strong>VitaShell</strong> and press <strong>Select</strong>. The Vita now shows up on your PC like a USB drive.</p>
            <p>Copy the <code>.vpk</code> file onto that drive. Then press Circle on the Vita to disconnect.</p>
            <Picture name="explorer-vpk" width={1280} height={520} alt="Windows Explorer: HardRPG-0.8.0.vpk in Downloads on the left, the Vita's memory card on the right" />
            <p>No cable? In VitaShell, press Start and set the Select button to FTP. Select then shows an address to open in FileZilla.</p>
          </DocSection>
          <DocSection id="app" title="3. Install it">
            <p>In VitaShell, open <code>ux0:</code>, move to <strong>HardRPG-0.8.0.vpk</strong> and press Cross. Press Cross again for Yes.</p>
            <Picture name="vitashell-install" width={960} height={544} alt="VitaShell asks: Do you want to install this package?" />
            <p>Open HardRPG once from the home screen. It makes the folder for your games.</p>
          </DocSection>
          <DocSection id="games" title="4. Copy your games">
            <p>Connect the Vita again, as in step 2. On the Vita&rsquo;s drive, open <code>data</code>, <code>hardrpg</code>, <code>games</code>. Copy the whole folder of each game in there.</p>
            <Picture name="explorer-games" width={1280} height={520} alt="Windows Explorer: a folder of games on the left, data, hardrpg, games on the Vita on the right" />
            <p>Got a ZIP? Unpack it first. Big game or a full memory card? The <a className="text-link" href={to("/packer/")}>Game Packer</a> makes a smaller copy that also transfers faster.</p>
          </DocSection>
          <DocSection id="play" title="5. Play">
            <p>Open HardRPG and your games are there, with their covers. Press Cross on one, then Cross again to play.</p>
            <div className="pair-pictures"><Picture name="library" width={960} height={544} alt="The HardRPG library with Look Outside selected" /><Picture name="game" width={960} height={544} alt="The page of Look Outside with the Play button" /></div>
            <dl className="fact-list">
              <div><dt>L + R + Start</dt><dd>Hold: menu while you play</dd></div>
              <div><dt>L + R</dt><dd>Play faster, on and off</dd></div>
              <div><dt>L + R + Select</dt><dd>Hold: back to your games</dd></div>
              <div><dt>Triangle</dt><dd>Options of the selected game</dd></div>
            </dl>
          </DocSection>
          <DocSection id="stores" title="Install from the Vita">
            <p>HardRPG is also in VitaDB Downloader, NeoVitaDB Downloader and VitaForge. Search for <strong>HardRPG</strong> there and install it without a PC. New versions appear on GitHub first.</p>
          </DocSection>
          <DocSection id="rtp" title="A game says files are missing">
            <p>Some older games need the standard pictures and sounds of RPG Maker, called RTP. Download the one for your game, unpack it on a PC and copy its folders to the Vita. MV and MZ games never need it.</p>
            <dl className="fact-list">{rtps.map(([name, url, folder]) => <div key={name}><dt><a href={url}>{name} ↓</a></dt><dd><code>ux0:/data/hardrpg/rtp/{folder}/</code></dd></div>)}</dl>
          </DocSection>
          <DocSection id="help" title="HardRPG closes right away">
            <p>A system file is missing: <code>libshacccg.suprx</code> in <code>ur0:/data/</code>. Install VitaDB Downloader and open it once. It gets the file for you.</p>
          </DocSection>
        </article>
        <DocRail items={[["download", "Download HardRPG"], ["copy", "Copy it to the Vita"], ["app", "Install it"], ["games", "Copy your games"], ["play", "Play"], ["stores", "Install from the Vita"], ["rtp", "Files are missing"], ["help", "It closes right away"]]} />
      </div>
    </div>
  );
}
