# HardRPG 0.8.0 Beta

**HardRPG is now in beta.** This is the biggest update so far: Pokémon
Essentials games now run on your Vita, MV and MZ games survive low memory
far better, a new web tool makes your games smaller, and dozens of games
you reported are fixed.

## Pokémon Essentials games

<!-- picture: GitHub only --><p><img src="https://raw.githubusercontent.com/Asukate/HardRPG/v0.8.0-beta/docs/images/080-pokemon-covers.png" width="100%" alt="Pokémon Uranium, Infinite Fusion, Insurgence, Reborn, Rejuvenation, Desolation, Xenoverse, Iberia and Nova"></p>

Fan games made with Pokémon Essentials for RPG Maker XP now run in HardRPG:

| Game | Speed |
| --- | --- |
| Pokémon Uranium | 43 to 50 fps |
| Pokémon Infinite Fusion | 31 to 40 fps |
| Pokémon Insurgence | 37 to 40 fps |
| Pokémon Reborn | 40 fps |
| Pokémon Rejuvenation | 40 fps |
| Pokémon Desolation | 40 fps |
| Pokémon Xenoverse | 40 fps |
| Pokémon Iberia | 40 fps |
| Pokémon Nova | 40 fps |

These games were made to run at 40 fps, or 50 in Uranium, so that is their
full speed. Playing another one? Tell us how it goes (#43).

## Smaller games: the Game Packer

A new website packs your own copy of an RPG Maker XP, VX, VX Ace, MV or MZ
game for the Vita: **asukate.github.io/HardRPG**

- **Smaller and faster to copy:** fewer and smaller files. Look Outside
  went from 1.28 GB to 584 MB.
- **Less memory:** large pictures can go straight to the Vita's graphics
  chip and take a half or a quarter of the graphics memory.
- **Private:** it all happens in your browser, on a PC or a phone. The game
  is never uploaded.
- It is optional. Unpacked games work as before. Packed games need
  HardRPG 0.8.

## RPG Maker MV and MZ

- **Running out of memory:** compressed copies of pictures the game is not
  using move to the memory card when memory runs out, and script memory
  only grows as needed. Big games such as Fear & Hunger 2 keep running.
- **Faster scripts, maps, menus and battles,** most of all in games with
  many plugins, such as Karryn's Prison and Demons Roots.
- **Long sessions stay fast:** heavy games such as Fear & Hunger 2 could
  slow down after a few minutes of play and stay slow until restarted.
- **Saving works in games that keep a small picture in each save,** such as
  Snowman's Miracle (#125).
- **Lighting plugins, blend modes, filters and text outlines** look as they
  do on a PC in many more games.
- **OMORI** (#65) starts and its maps are much faster.
- **Now start or no longer stop:** Melty's Quest (#67), Violated Princess
  (#68), Ricoche (#69), Fallen Princess Lucia (#71), Harem in Another World
  (#72), beary the hatchet (#73), In Stars and Time (#75), Once Ever After
  (#77), Heaven for Death (#113), Human Construction Site (#114),
  GHOST SIX (#128) and Murder Drones: The Manor (#138).
- **Text, sound and picture fixes:** Amalie (#103), Ayakashi Akashi (#110),
  Dwellers Empty Path (#112), Silver Thread Deux (#120), Wireland's intro
  music (#123), Good Morgan Eve (#129) and One Way Lane (#131).
- **DONT LET IT OUT** (#127) no longer hangs after quick touches, and
  **Where's Juniper** (#133) quits without an error.
- **Playable speed:** Yesterday's Meat (#124), Snowman's Miracle (#125) and
  Little Red Memories (#130).

## RPG Maker XP, VX and VX Ace

- **Monster Girl Quest! Paradox** (#134): the newest version, 3.06, now
  runs, at 50 to 60 fps.
- **Jimmy and the Pulsating Mass** (#87): no longer runs out of memory.
- **Weird and Unfortunate Things Are Happening** (#66), **Impostor Factory**
  (#76) and **The Deed** and **The Deed: Dynasty** (#78): the reported
  crashes are gone.
- **Capella's Promise** (#104), **Claroscuro** (#105), **Liar Jeannie in
  Crucifix Kingdom** (#108) and **Re:Kinder** (#109): reported problems
  fixed.
- **LonaRPG** changes maps much faster: its busiest streets now load in about
  5 seconds instead of more than 20, with more memory left for playing.
- **Rare freeze fixed:** games that use a second Ruby thread could stop
  forever while drawing, for example shortly after starting Pokémon Reborn.
- **Shorter pauses:** games with a lot of script data clean up in small
  steps instead of one long stop.
- **Faster scripts:** turns the scripts a game uses most into machine code
  while it runs. LonaRPG has about a third fewer slow frames with it. It is
  on by default; turn it off in the game's settings, under Performance and
  speed.

## Launcher

- **Storage page** in Settings: how much of the memory card HardRPG and each
  game use. A Files tab in a game's details shows its folder, file count
  and saves.
- **3D tilt:** the selected game leans with the Vita. Settings turns it off.
- **DLsite:** artwork and details for games with a DLsite product code in
  their name.
- **Out of memory?** After such an error in an unpacked game, HardRPG
  suggests the Game Packer.

## Updating

- **VitaDB Downloader, NeoVitaDB Downloader or VitaForge:** search
  for HardRPG on the Vita and install the update from there. The
  stores can take a few hours or more after the GitHub release to
  show the new version.
- **GitHub:** download HardRPG-0.8.0.vpk from the release page and
  install it over HardRPG.

Either way, it keeps the same application ID and your game folders,
saves and settings stay. The project's page is now
github.com/Asukate/HardRPG; old links lead there.

Compatibility and speed still vary by game. See the
[compatibility list](COMPATIBILITY.md).

## Support HardRPG

HardRPG is free and made by a solo developer, and this release alone took two
weeks of daily work. A star helps more players find it. Sponsoring, monthly or
one-time, pays for the time and tools that bring more games and engines to the
Vita.

- **Star:** press Star at the top of github.com/Asukate/HardRPG.
- **Sponsor:** github.com/sponsors/Asukate, monthly or one-time, any amount.

<!-- --><p align="center"><a href="https://github.com/Asukate/HardRPG"><img src="https://github.com/Asukate/HardRPG/raw/v0.8.0-beta/docs/images/how-to-star.gif" width="440" alt="How to star HardRPG"></a> <a href="https://github.com/sponsors/Asukate"><img src="https://github.com/Asukate/HardRPG/raw/v0.8.0-beta/docs/images/how-to-sponsor.gif" width="440" alt="How to sponsor HardRPG"></a></p>

<!-- 7a7276f701c755d09d37e54fa63694cdf25a6fdb3ee4ea0e5c4f7f0a24f25eca -->
