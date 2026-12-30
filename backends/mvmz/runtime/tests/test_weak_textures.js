// Textures made from a shared base texture go away with their users
// (end of src/pixi_walk_fast.js), and living ones hear every update, in order.
const assert = require('node:assert/strict'), fs = require('node:fs'), vm = require('node:vm');
if (typeof gc !== 'function') {
    const r = require('node:child_process').spawnSync(process.execPath, ['--expose-gc', __filename], { stdio: 'inherit' });
    process.exit(r.status === null ? 1 : r.status);
}
const code = fs.readFileSync(__dirname + '/../src/pixi_walk_fast.js', 'utf8');
const part = code.slice(code.indexOf('// A shared picture does not keep every texture'));

// The parts of eventemitter3 that Pixi uses.
class EE {
    constructor() { this._events = {}; }
    on(ev, fn, context) { return this.put(ev, { fn, context: context || this, once: false }); }
    once(ev, fn, context) { return this.put(ev, { fn, context: context || this, once: true }); }
    put(ev, e) { const l = this._events[ev]; if (!l) this._events[ev] = e; else if (l.fn) this._events[ev] = [l, e]; else l.push(e); return this; }
    off(ev, fn, context, once) {
        const l = this._events[ev]; if (!l) return this;
        const left = fn ? [].concat(l).filter(e => e.fn !== fn || (once && !e.once) || (context && e.context !== context)) : [];
        if (!left.length) delete this._events[ev]; else this._events[ev] = left.length === 1 ? left[0] : left;
        return this;
    }
    emit(ev, a) {
        const l = this._events[ev]; if (!l) return false;
        const all = [].concat(l);
        for (const e of all) { if (e.once) this.off(ev, e.fn, undefined, true); e.fn.call(e.context, a); }
        return true;
    }
    listeners(ev) { return [].concat(this._events[ev] || []); }
}
function pixi(flags) {
    class BaseTexture extends EE {}
    const heard = [];
    class Texture extends EE {
        constructor(base, id) { super(); this.baseTexture = base; this.id = id; base.on('update', this.onBaseTextureUpdated, this); }
        onBaseTextureUpdated(base) { assert.equal(base, this.baseTexture); heard.push(this.id); this.emit('update', this); }
        destroy() { this.baseTexture.off('update', this.onBaseTextureUpdated, this); this.baseTexture = null; }
    }
    const G = { PIXI: { Texture, BaseTexture }, WeakRef, console };
    G.window = G; if (flags) G.__hrpgFlags = flags;
    vm.runInNewContext(part, G);
    return { Texture, BaseTexture, heard, stats: G.__hrpgWeakTextures };
}
const settle = async () => { for (let i = 0; i < 4; i++) { await new Promise(r => setTimeout(r, 5)); gc(); } };

(async () => {
    for (const flags of [null, { noWeakTextures: true }]) {   // the same calls in the same order, on or off
        const { Texture, BaseTexture, heard } = pixi(flags), base = new BaseTexture(), t = [];
        base.on('update', () => heard.push('before'));
        for (let i = 0; i < 5; i++) t.push(new Texture(base, i));
        base.on('update', () => heard.push('after'));
        base.emit('update', base);
        assert.deepEqual(heard.splice(0), ['before', 0, 1, 2, 3, 4, 'after']);
        t[2].destroy(); t[0].destroy();
        base.emit('update', base);
        assert.deepEqual(heard.splice(0), ['before', 1, 3, 4, 'after']);
        t[1].destroy(); t[3].destroy(); t[4].destroy();
        base.emit('update', base);
        assert.deepEqual(heard.splice(0), ['before', 'after']);
        t.push(new Texture(base, 'x'), new Texture(base, 'y'));   // and again from nothing
        base.emit('update', base);
        assert.deepEqual(heard.splice(0), ['before', 'after', 'x', 'y']);
        base.off('update');
        t.push(new Texture(base, 'z'), new Texture(base, 'w'));
        base.emit('update', base);
        assert.deepEqual(heard.splice(0), ['z', 'w']);
    }
    for (const [flags, left] of [[null, 1], [{ noWeakTextures: true }, 200]]) {   // unused ones go
        const { Texture, BaseTexture, heard } = pixi(flags), base = new BaseTexture(), keep = new Texture(base, 'kept'), refs = [];
        (() => { for (let i = 0; i < 199; i++) refs.push(new WeakRef(new Texture(base, i))); })();
        await settle();
        assert.equal(refs.filter(r => r.deref()).length + 1, left);
        base.emit('update', base);
        assert.equal(heard.length, left);
        void keep.id;
    }
    {   // a texture only its listener's code cares for still tells it
        const { Texture, BaseTexture } = pixi(), base = new BaseTexture(); let calls = 0;
        (() => { new Texture(base, 1); new Texture(base, 2).on('update', () => calls++); new Texture(base, 3); })();
        await settle();
        base.emit('update', base);
        assert.equal(calls, 1);
    }
    {   // the list does not grow with what is gone
        const { Texture, BaseTexture, stats } = pixi(), base = new BaseTexture();
        for (let k = 0; k < 20; k++) { (() => { for (let i = 0; i < 50; i++) new Texture(base, i); })(); await settle(); }
        assert(base.__hrpgTextures.list.length < 200, 'list ' + base.__hrpgTextures.list.length);
        assert(stats.dropped > 500);
    }
    console.log('weak textures: ok');
})().catch(e => { console.error(e); process.exit(1); });
