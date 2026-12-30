// The pixi_walk_fast updateTransform fast path must keep the Pixi 4
// TransformStatic local matrix identical to stock Pixi, and the Pixi 5
// Transform shortcut identical to its stock formula.
// Run with node tests/test_pixi_transform_v4.js from backends/mvmz/runtime.
'use strict';
const assert = require('assert').strict;
const fs = require('fs');
const vm = require('vm');
const source = fs.readFileSync(require('path').resolve(__dirname, '../src/pixi_walk_fast.js'), 'utf8');

// Pixi 4.8 Container.renderCanvas / Container.updateTransform, verbatim.
function renderCanvas(renderer) {
    if (!this.visible || this.worldAlpha <= 0 || !this.renderable) {
        return;
    }
    if (this._mask) {
        renderer.maskManager.pushMask(this._mask);
    }
    this._renderCanvas(renderer);
    for (var i = 0, j = this.children.length; i < j; ++i) {
        this.children[i].renderCanvas(renderer);
    }
    if (this._mask) {
        renderer.maskManager.popMask(renderer);
    }
}
function updateTransform() {
    this._boundsID++;
    this.transform.updateTransform(this.parent.transform);
    this.worldAlpha = this.alpha * this.parent.worldAlpha;
    for (var i = 0, j = this.children.length; i < j; ++i) {
        var child = this.children[i];
        if (child.visible) {
            child.updateTransform();
        }
    }
}

function makeTransformStatic() {
    const t = {
        position: { _x: 0, _y: 0 },
        scale: { _x: 1, _y: 1 },
        pivot: { _x: 0, _y: 0 },
        skew: { _x: 0, _y: 0 },
        _rotation: 0, _cr: 1, _sr: 0,
        _cy: 1, _sy: 0, _nsx: 0, _cx: 1,
        localTransform: { a: 1, b: 0, c: 0, d: 1, tx: 0, ty: 0 },
        worldTransform: { a: 1, b: 0, c: 0, d: 1, tx: 0, ty: 0 },
        _localID: 0, _currentLocalID: -1, _parentID: -1, _worldID: 0
    };
    Object.defineProperty(t, 'rotation', {
        get() { return this._rotation; },
        set(v) { this._rotation = v; this._cr = Math.cos(v); this._sr = Math.sin(v); this._localID++; }
    });
    Object.defineProperty(t, 'skewX', {
        set(v) { this.skew._x = v; this._cx = Math.cos(v); this._nsx = Math.sin(v); this._localID++; }
    });
    Object.defineProperty(t, 'skewY', {
        set(v) { this.skew._y = v; this._cy = Math.cos(v); this._sy = Math.sin(v); this._localID++; }
    });
    t.updateTransform = TransformStaticProtoUpdateTransform;
    return t;
}

// Pixi 4.0.3 TransformStatic.updateTransform, with the ID checks the runtime's
// stock detection looks for.
function TransformStaticProtoUpdateTransform(parentTransform) {
    var pt = parentTransform.worldTransform;
    var wt = this.worldTransform;
    var lt = this.localTransform;
    if (this._localID !== this._currentLocalID) {
        var a = this._cr * this.scale._x;
        var b = this._sr * this.scale._x;
        var c = -this._sr * this.scale._y;
        var d = this._cr * this.scale._y;
        lt.a = this._cy * a + this._sy * c;
        lt.b = this._cy * b + this._sy * d;
        lt.c = this._nsx * a + this._cx * c;
        lt.d = this._nsx * b + this._cx * d;
        lt.tx = this.position._x - (this.pivot._x * lt.a + this.pivot._y * lt.c);
        lt.ty = this.position._y - (this.pivot._x * lt.b + this.pivot._y * lt.d);
        this._currentLocalID = this._localID;
        this._parentID = -1;
    }
    if (this._parentID !== parentTransform._worldID) {
        wt.a = lt.a * pt.a + lt.b * pt.c;
        wt.b = lt.a * pt.b + lt.b * pt.d;
        wt.c = lt.c * pt.a + lt.d * pt.c;
        wt.d = lt.c * pt.b + lt.d * pt.d;
        wt.tx = lt.tx * pt.a + lt.ty * pt.c + pt.tx;
        wt.ty = lt.tx * pt.b + lt.ty * pt.d + pt.ty;
        this._parentID = parentTransform._worldID;
        this._worldID++;
    }
}

function SpriteRenderCanvas(renderer) {
    if (this.bitmap) {
        this.bitmap.touch();
    }
    if (this.bitmap && !this.bitmap.isReady()) {
        return;
    }
    if (this.texture.frame.width > 0 && this.texture.frame.height > 0) {
        this._renderCanvas_PIXI(renderer);
    }
}

function Container() {}
Container.prototype.renderCanvas = renderCanvas;
Container.prototype.updateTransform = updateTransform;

function buildContext(transformStaticCtor) {
    Container.prototype.updateTransform = updateTransform;
    Container.prototype.renderCanvas = renderCanvas;
    const Sprite = function Sprite() {};
    Sprite.prototype = Object.create(Container.prototype);
    Sprite.prototype.constructor = Sprite;
    Sprite.prototype._renderCanvas = SpriteRenderCanvas;
    Sprite.prototype._renderCanvas_PIXI = function(renderer) {};
    const PIXI = { Container: Container, Sprite: Sprite, TransformStatic: transformStaticCtor };
    const ctx = { console: console, PIXI: PIXI, Sprite: Sprite };
    ctx.window = ctx;
    vm.createContext(ctx);
    vm.runInContext(source, ctx);
    assert.equal(ctx.__hrpgWalkFast.updateTransform, true, 'updateTransform fast path installed');
    assert.equal(ctx.__hrpgWalkFast.renderCanvas, true, 'renderCanvas fast path installed');
    return ctx;
}

function leaf(parent, transform) {
    const c = Object.create(Container.prototype);
    c.children = [];
    c.visible = true;
    c.alpha = 1;
    c.worldAlpha = 0;
    c.renderable = true;
    c._boundsID = 0;
    c._renderCanvas = function() {};
    c.transform = transform;
    c.parent = parent;
    return c;
}

function expectSame(actual, expected, label) {
    for (const k of ['a', 'b', 'c', 'd', 'tx', 'ty']) {
        assert.ok(Number.isFinite(actual[k]), label + ': ' + k + ' is not finite (' + actual[k] + ')');
        assert.ok(Math.abs(actual[k] - expected[k]) < 1e-9,
            label + ': ' + k + ' ' + actual[k] + ' != ' + expected[k]);
    }
}

function makeTree(ctx, pos, scale, rotation, skewX, skewY) {
    const TS = ctx.PIXI.TransformStatic;
    const root = { transform: new TS(), worldAlpha: 1 };
    root.transform.updateTransform({ worldTransform: { a: 1, b: 0, c: 0, d: 1, tx: 0, ty: 0 }, _worldID: 999, worldTransform_: 0 });
    const parent = Object.create(ctx.PIXI.Container.prototype);
    parent.transform = new TS();
    parent.children = [null];
    parent.visible = true;
    parent.alpha = 1;
    parent.worldAlpha = 1;
    parent._boundsID = 0;
    parent.parent = root;
    parent.transform.parent = root.transform;
    const child = leaf(parent, new TS());
    child.transform.position._x = pos[0];
    child.transform.position._y = pos[1];
    child.transform.scale._x = scale[0];
    child.transform.scale._y = scale[1];
    child.transform.rotation = rotation;
    child.transform.skewX = skewX;
    child.transform.skewY = skewY;
    for (const o of [parent.transform, child.transform]) {
        o._localID++;
        o._parentID = -1;
        o._worldID = 11;
    }
    parent.children[0] = child;
    parent.transform._worldID = 7;
    return { parent, child };
}

// Random moves, most of them in steps that end where they began: every world
// matrix must be the one stock Pixi works out, and a picture with children that
// did not move in the end must not be worked out again, nor its children.
function settleRuns(ctx, make, turn) {
    let seed = 3, saved = 0;
    const rnd = n => (seed = (seed * 1103515245 + 12345) & 0x7fffffff, (seed >> 8) % n);
    const build = stock => {
        const root = { transform: make(), worldAlpha: 1 };
        root.transform.updateTransform({ worldTransform: { a: 1, b: 0, c: 0, d: 1, tx: 0, ty: 0 }, _worldID: 1 });
        const node = parent => {
            const c = Object.create(ctx.PIXI.Container.prototype);
            Object.assign(c, { children: [], visible: true, alpha: 1, worldAlpha: 1, renderable: true, _boundsID: 0, transform: make(), parent });
            c._renderCanvas = function() {};
            if (parent.children) parent.children.push(c);
            return c;
        };
        const top = node(root), mid = node(top), leaves = [node(mid), node(mid), node(top)], all = [top, mid].concat(leaves);
        const walk = c => { c.transform.updateTransform(c.parent.transform); c.children.forEach(walk); };
        return { all, run: () => stock ? walk(top) : top.updateTransform() };
    };
    const a = build(true), b = build(false);
    for (let i = 0; i < 6000; i++) {
        const off = i % 1000 > 900, n = rnd(5), kind = rnd(9), v = rnd(400) / 3 - 60, w = rnd(9) / 4;
        ctx.__hrpgNoTransformSettle = off;
        for (const t of [a, b].map(x => x.all[n].transform)) {
            const x = t.position._x, set = (o, k, to) => { o[k] = to; t._localID++; };
            if (kind < 5) { set(t.position, '_x', v); set(t.position, '_x', x); }
            else if (kind === 5) set(t.position, '_y', v);
            else if (kind === 6) { set(t.scale, '_x', w); set(t.pivot, '_y', v); }
            else if (kind === 7) turn(t, v);
            else set(t.position, '_x', x);
        }
        const ids = b.all.map(c => c.transform._worldID);
        a.run(); b.run();
        const quiet = b.all.every((c, k) => c.transform._worldID === ids[k]);
        if (!off && i > 0 && n < 2 && (kind < 5 || kind === 8)) { assert(quiet, 'step ' + i + ' worked out for nothing'); saved++; }
        b.all.forEach((c, k) => {
            assert.deepEqual(c.transform.localTransform, a.all[k].transform.localTransform, 'local ' + i);
            assert.deepEqual(c.transform.worldTransform, a.all[k].transform.worldTransform, 'world ' + i);
            assert.equal(c.transform._currentLocalID, c.transform._localID);
        });
    }
    ctx.__hrpgNoTransformSettle = false;
    assert(saved > 800);
}

// 1. Pixi 4: the fast loop must write the TransformStatic local matrix stock
//    Pixi would write, not the Pixi 5 field formula (TransformStatic has no
//    _sx, so the Pixi 5 formula wrote NaN into b/ty and 0 into d).
{
    const TS = function TransformStatic() { return makeTransformStatic(); };
    TS.prototype.updateTransform = TransformStaticProtoUpdateTransform;
    const ctx = buildContext(TS);
    settleRuns(ctx, () => new TS(), (t, v) => { t.rotation = v; t.skewX = v / 7; t.skewY = v / 9; });
    for (const spec of [
        { pos: [640, 360], scale: [1, 1], rot: 0, sx: 0, sy: 0 },
        { pos: [100, 50], scale: [2, 3], rot: 0.5, sx: 0.2, sy: 0.3 },
        { pos: [-30, 12.5], scale: [0.5, 1.25], rot: -1.2, sx: -0.4, sy: 0.1 }
    ]) {
        const { parent, child } = makeTree(ctx, spec.pos, spec.scale, spec.rot, spec.sx, spec.sy);
        // Stock control with identical values.
        const control = makeTransformStatic();
        control.position._x = spec.pos[0];
        control.position._y = spec.pos[1];
        control.scale._x = spec.scale[0];
        control.scale._y = spec.scale[1];
        control.rotation = spec.rot;
        control.skewX = spec.sx;
        control.skewY = spec.sy;
        control._localID++;
        control.updateTransform(parent.transform);
        parent.updateTransform();
        const label = JSON.stringify(spec);
        expectSame(child.transform.localTransform, control.localTransform, 'local ' + label);
        expectSame(child.transform.worldTransform, control.worldTransform, 'world ' + label);
    }
}

// 2. Pixi 5: the same fast loop keeps the Transform shortcut (_cx/_sx/_cy/_sy
//    already fold rotation and skew).
{
    const rc5 = function (t) {
        if (this.visible && !(this.worldAlpha <= 0) && this.renderable) {
            this._mask && t.maskManager.pushMask(this._mask), this._renderCanvas(t);
            for (var e = 0, r = this.children.length; e < r; ++e) this.children[e].renderCanvas(t);
            this._mask && t.maskManager.popMask(t)
        }
    };
    const ut5 = function () {
        this.sortableChildren && this.sortDirty && this.sortChildren(), this._boundsID++, this.transform.updateTransform(this.parent.transform), this.worldAlpha = this.alpha * this.parent.worldAlpha;
        for (var t = 0, e = this.children.length; t < e; ++t) { var r = this.children[t]; r.visible && r.updateTransform() }
    };
    function TransformV5() {
        const t = {
            position: { _x: 0, _y: 0 },
            scale: { _x: 1, _y: 1 },
            pivot: { _x: 0, _y: 0 },
            _cx: 1, _sx: 0, _cy: 0, _sy: 1,
            localTransform: { a: 1, b: 0, c: 1, d: 0, tx: 0, ty: 0 },
            worldTransform: { a: 1, b: 0, c: 0, d: 1, tx: 0, ty: 0 },
            _localID: 0, _currentLocalID: -1, _parentID: -1, _worldID: 0
        };
        t.updateTransform = TransformV5.prototype.updateTransform;
        return t;
    }
    TransformV5.prototype.updateTransform = function(parentTransform) {
        var pt = parentTransform.worldTransform;
        var wt = this.worldTransform;
        var lt = this.localTransform;
        if (this._localID !== this._currentLocalID) {
            lt.a = this._cx * this.scale._x;
            lt.b = this._sx * this.scale._x;
            lt.c = this._cy * this.scale._y;
            lt.d = this._sy * this.scale._y;
            lt.tx = this.position._x - (this.pivot._x * lt.a + this.pivot._y * lt.c);
            lt.ty = this.position._y - (this.pivot._x * lt.b + this.pivot._y * lt.d);
            this._currentLocalID = this._localID;
            this._parentID = -1;
        }
        if (this._parentID !== parentTransform._worldID) {
            wt.a = lt.a * pt.a + lt.b * pt.c;
            wt.b = lt.a * pt.b + lt.b * pt.d;
            wt.c = lt.c * pt.a + lt.d * pt.c;
            wt.d = lt.c * pt.b + lt.d * pt.d;
            wt.tx = lt.tx * pt.a + lt.ty * pt.c + pt.tx;
            wt.ty = lt.tx * pt.b + lt.ty * pt.d + pt.ty;
            this._parentID = parentTransform._worldID;
            this._worldID++;
        }
    };
    // PIXI 4.4–4.8 keep the v4 container, but TransformStatic has
    // the folded coefficients used in v5. Test both engine combinations.
    {
        buildContext(TransformV5);
        const root4 = { transform: new TransformV5(), worldAlpha: 1 };
        const parent4 = leaf(root4, new TransformV5());
        const child4 = leaf(parent4, new TransformV5());
        parent4.children.push(child4);
        const reference = new TransformV5();
        for (const t of [child4.transform, reference]) {
            Object.assign(t, { _cx: 0.8, _sx: 0.6, _cy: -0.3, _sy: 0.4 });
            t.scale._x = 2; t.scale._y = 1.5;
            t.pivot._x = 4; t.pivot._y = 7;
            t.position._x = 91; t.position._y = 83;
        }
        parent4.updateTransform();
        reference.updateTransform(parent4.transform);
        expectSame(child4.transform.localTransform, reference.localTransform, 'later v4 local');
        expectSame(child4.transform.worldTransform, reference.worldTransform, 'later v4 world');
    }
    const ctx = Object.create(null);
    const Sprite = function Sprite() {};
    Sprite.prototype = Object.create(Container.prototype);
    Sprite.prototype.constructor = Sprite;
    Sprite.prototype._renderCanvas = SpriteRenderCanvas;
    Sprite.prototype._renderCanvas_PIXI = function(renderer) {};
    const PIXI = { Sprite: Sprite, Transform: TransformV5, Container: function Container() {} };
    PIXI.Container.prototype.renderCanvas = rc5;
    PIXI.Container.prototype.updateTransform = ut5;
    ctx.PIXI = PIXI; ctx.Sprite = Sprite; ctx.console = console;
    ctx.window = ctx;
    vm.createContext(ctx);
    vm.runInContext(source, ctx);
    assert.equal(ctx.__hrpgWalkFast.updateTransform, true, 'Pixi 5 updateTransform fast path installed');
    settleRuns(ctx, () => new TransformV5(), (t, v) => { t._cx = Math.cos(v); t._sx = Math.sin(v); t._cy = -Math.sin(v); t._sy = Math.cos(v); t._localID++; });

    const root = { transform: new TransformV5(), worldAlpha: 1 };
    root.transform.updateTransform({ worldTransform: { a: 1, b: 0, c: 0, d: 1, tx: 0, ty: 0 }, _worldID: 1 });
    const parent = Object.create(PIXI.Container.prototype);
    parent.transform = new TransformV5();
    parent.children = [];
    parent.visible = true; parent.alpha = 1; parent.worldAlpha = 1; parent._boundsID = 0;
    parent.sortableChildren = false;
    parent.parent = root;
    parent.transform._localID++;
    parent.transform._parentID = -1;
    const child = leaf(parent, new TransformV5());
    child.sortableChildren = false;
    child.transform._cx = 0.8; child.transform._sx = 0.6;
    child.transform._cy = -0.3; child.transform._sy = 0.4;
    child.transform.position._x = 120; child.transform.position._y = 45;
    child.transform.scale._x = 2; child.transform.scale._y = 1.5;
    child.transform._localID++;
    child.transform._parentID = -1;
    child.transform._worldID = 3;
    parent.children.push(child);
    parent.updateTransform();
    const lt = child.transform.localTransform;
    const label = 'pixi5 local';
    assert.equal(lt.a, 0.8 * 2, label + ' a');
    assert.equal(lt.b, 0.6 * 2, label + ' b');
    assert.equal(lt.c, -0.3 * 1.5, label + ' c');
    assert.equal(lt.d, 0.4 * 1.5, label + ' d');
    assert.equal(lt.tx, 120, label + ' tx');
    assert.equal(lt.ty, 45, label + ' ty');
}

console.log('pixi transform (Pixi 4 TransformStatic / Pixi 5 Transform) checks passed');
