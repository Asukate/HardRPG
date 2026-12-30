// Pixi's cache entry of a canvas goes when the canvas does (end of src/pixi_walk_fast.js).
const assert = require('node:assert/strict'), fs = require('node:fs'), vm = require('node:vm');
if (typeof gc !== 'function') {
    const r = require('node:child_process').spawnSync(process.execPath, ['--expose-gc', __filename], { stdio: 'inherit' });
    process.exit(r.status === null ? 1 : r.status);
}
const code = fs.readFileSync(__dirname + '/../src/pixi_walk_fast.js', 'utf8');
const part = code.slice(code.indexOf("// Pixi's texture cache does not keep canvases"));
let next = 0;
function pixi(flags) {   // the parts of Pixi 7 involved
    const BaseTextureCache = {}, TextureCache = {};
    class BaseTexture {
        constructor(source) { this.resource = { source }; this.textureCacheIds = []; }
        static addToCache(b, id) { b.textureCacheIds.push(id); BaseTextureCache[id] = b; }
        static removeFromCache(b) { b.textureCacheIds.forEach(id => { if (BaseTextureCache[id] === b) delete BaseTextureCache[id]; }); }
    }
    class Texture {
        constructor(base) { this.baseTexture = base; this.textureCacheIds = []; }
        static addToCache(t, id) { t.textureCacheIds.push(id); TextureCache[id] = t; }
        static from(source) {
            const id = typeof source === 'string' ? source : source._pixiId || (source._pixiId = 'pixiid_' + ++next);
            let t = TextureCache[id];
            if (!t) { t = new Texture(new BaseTexture(source)); BaseTexture.addToCache(t.baseTexture, id); Texture.addToCache(t, id); }
            return t;
        }
    }
    const G = { PIXI: { Texture, BaseTexture, utils: { BaseTextureCache, TextureCache } }, WeakRef, FinalizationRegistry, WeakMap, console };
    G.window = G; if (flags) G.__hrpgFlags = flags;
    vm.runInNewContext(part, G);
    return G.PIXI;
}
const canvas = () => ({ getContext() {} });
const settle = async () => { for (let i = 0; i < 6; i++) { await new Promise(r => setTimeout(r, 5)); gc(); } };
(async () => {
    for (const [flags, left] of [[null, 0], [{ noWeakTextures: true }, 100]]) {
        const PIXI = pixi(flags), refs = [], mine = canvas();
        (() => { for (let i = 0; i < 100; i++) { const c = canvas(); PIXI.Texture.from(c); refs.push(new WeakRef(c)); } })();
        // While the canvas lives, asking again gives the very same texture.
        const first = new WeakRef(PIXI.Texture.from(mine)); first.deref().mark = 7;
        PIXI.Texture.from('img/a.png');
        await settle();
        assert.equal(refs.filter(r => r.deref()).length, left);
        assert.equal(PIXI.Texture.from(mine).mark, 7);
        assert.equal(PIXI.Texture.from(mine), first.deref());
        assert.equal(Object.keys(PIXI.utils.TextureCache).length, left + 2);
        assert.equal(Object.keys(PIXI.utils.BaseTextureCache).length, left + 2);
        assert(PIXI.utils.TextureCache['img/a.png']);
        const base = PIXI.Texture.from(mine).baseTexture;
        PIXI.BaseTexture.removeFromCache(base);
        assert.equal(PIXI.utils.BaseTextureCache[mine._pixiId], undefined);
        PIXI.utils.TextureCache[mine._pixiId] = null;
        assert.equal(PIXI.utils.TextureCache[mine._pixiId], null);
    }
    console.log('weak texture cache: ok');
})().catch(e => { console.error(e); process.exit(1); });
