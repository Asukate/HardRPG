# The HardRPG website

Home, games list, features, guides and the Game Packer: <https://asukate.github.io/HardRPG/>. A static Next.js export, no server code.

```sh
npm ci
npm run build             # needs Python 3 as well
scripts/serve.sh          # http://localhost:8800/
```

- The games list comes from [docs/COMPATIBILITY.md](../docs/COMPATIBILITY.md) at every build. `scripts/games.py` explains the other files in `data/`.
- The Game Packer's page is [tools/packer/web](../tools/packer/web), copied in at every build.
- `tutorial/record.sh WORK_FOLDER` records the films on the packer and install pages, and the same as GIFs.
- `public/shots/`: pictures taken on a PS Vita.
- `src/lib/site.ts`: the version and the addresses.
- `SITE_BASE=/HardRPG npm run build` for a site in a sub-folder. GitHub's workflow sets it by itself.
- `node scripts/check-site.mjs http://localhost:8800/` checks every page and link in a headless Chromium.

A push to `master` publishes the site through GitHub Actions. The website's own source is under the [MIT License](LICENSE), the Game Packer under the GPL.
Game names and pictures belong to their makers.
