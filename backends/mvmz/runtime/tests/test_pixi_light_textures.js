// Lights are drawn into textures: each tinted pattern keeps its own colour, a
// texture is cleared when Pixi is asked to, and the canvas behind it is told
// that Pixi draws into it (#130).
// Run with node tests/test_pixi_light_textures.js from backends/mvmz/runtime.
'use strict';
const assert = require('assert').strict;
const fs = require('fs'), path = require('path'), vm = require('vm');
const src = fs.readFileSync(path.resolve(__dirname, '../src/pixi_walk_fast.js'), 'utf8');

function load(clearsItself, flags) {
    function Container() {}
    Container.prototype.renderCanvas = function() {};
    Container.prototype.updateTransform = function() {};
    function CanvasRenderer() { this.view = {}; this.clearBeforeRender = true; }
    const make = base => {
        const canvas = { told: 0, __hrpgDrawnInto() { this.told++; } };
        base._canvasRenderTarget = { canvas, cleared: 0, clear() { this.cleared++; } };
    };
    const old = function(what, into) {
        if (!into) return;
        const base = into.baseTexture || into;
        if (!base._canvasRenderTarget) make(base);
        base.drawnTold = base._canvasRenderTarget.canvas.told;
    };
    const fixed = function(what, into, clear) {
        const base = into.baseTexture || into;
        if (!base._canvasRenderTarget) make(base);
        if (clear) base._canvasRenderTarget.clear();
    };
    CanvasRenderer.prototype.render = clearsItself ? fixed : old;
    const canvasUtils = { canvas: null, getTintedPattern(texture, colour) {
        canvasUtils.canvas || (canvasUtils.canvas = {});
        canvasUtils.canvas.colour = colour;
        return { source: canvasUtils.canvas };
    } };
    const ctx = { console: { log() {} }, Graphics: { width: 800, height: 600 }, PIXI: { Container, CanvasRenderer, canvasUtils },
                  __hrpgFlags: flags || {} };
    ctx.window = ctx;
    vm.createContext(ctx);
    vm.runInContext(src, ctx);
    return ctx.PIXI;
}

for (const fixed of [false, true]) {
    const P = load(fixed), r = new P.CanvasRenderer(), t = { baseTexture: { castToBaseTexture() {} } };
    r.render({}, t, false);
    const made = t.baseTexture._canvasRenderTarget;
    assert.equal(made.canvas.told, 1, 'told before the first drawing');
    assert.equal(made.cleared, 0);
    r.render({}, t, true);
    assert.equal(made.cleared, 1, 'cleared once');
    assert.equal(made.canvas.told, 2);
    r.render({}, t, false);
    assert.equal(made.cleared, 1, 'not cleared when told not to');
    if (!fixed) {
        r.render({}, t);
        assert.equal(made.cleared, 2, 'clearBeforeRender counts');
        r.render({});
    }
    const a = P.canvasUtils.getTintedPattern({}, 0xb4b4b4), b = P.canvasUtils.getTintedPattern({}, 0xffffff);
    assert.equal(a.source.colour, 0xb4b4b4, 'the first pattern keeps its colour');
    assert.equal(b.source.colour, 0xffffff);
}
{
    const P = load(false, { noTextureClear: true, sharedPatternCanvas: true }), r = new P.CanvasRenderer(), t = { baseTexture: {} };
    r.render({}, t, true); r.render({}, t, true);
    assert.equal(t.baseTexture._canvasRenderTarget.cleared, 0);
    assert.equal(P.canvasUtils.getTintedPattern({}, 1).source, P.canvasUtils.getTintedPattern({}, 2).source);
}
console.log('pixi light textures: ok');
