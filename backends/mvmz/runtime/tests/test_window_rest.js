// Windows at rest: the short Window_Base.update and the input checks of windows
// without focus must do what stock MV does, for any mix of states, and the unseen
// frame of a window must catch up as soon as it can be seen.
// Run with node tests/test_window_rest.js from backends/mvmz/runtime.
'use strict';
const assert = require('assert').strict, fs = require('fs'), path = require('path'), vm = require('vm');
const read = f => fs.readFileSync(path.resolve(__dirname, '../src', f), 'utf8');
const logic = read('mv_logic_fast.js');
function cut(from, to, after) {
    const a = logic.indexOf(from, after || 0), b = logic.indexOf(to, a);
    assert(a >= 0 && b > a, 'block not found: ' + from);
    return logic.slice(a, b);
}
const hash = cut('function __hrpgSrcHash(', '\n}\n') + '\n}\n';
const base = cut("    if (typeof Window_Base === 'function' && Window_Base.prototype &&\n        typeof Window === 'function' && Window.prototype) {", "    if (typeof Spriteset_Battle === 'function'");
const sel = cut('    // MV Window_Selectable closed inactive fast path.', '    // Steady-state fast path for YEP_X_ActSeqPack2');

const stock = `
function Window() { this.children = [1, 2, 3, 4, 5, 6]; this._colorTone = [0, 0, 0]; this._openness = 255; this.active = true; this.visible = true; this.log = []; }
Object.defineProperty(Window.prototype, 'openness', { get: function() { return this._openness; }, set: function(v) { this._openness = Math.max(0, Math.min(255, v)); } });
Window.prototype.isOpen = function() { return this._openness >= 255; };
Window.prototype.isClosed = function() { return this._openness <= 0; };
Window.prototype.update = function() { this.log.push('children'); };
Window.prototype._refreshBack = function() { this.log.push('back ' + this._colorTone); };
Window.prototype.setTone = function(r, g, b) {
    var tone = this._colorTone;
    if (r !== tone[0] || g !== tone[1] || b !== tone[2]) {
        this._colorTone = [r, g, b];
        this._refreshBack();
    }
};
function Window_Base() { Window.call(this); }
Window_Base.prototype = Object.create(Window.prototype);
Window_Base.prototype.update = function() {
    Window.prototype.update.call(this);
    this.updateTone();
    this.updateOpen();
    this.updateClose();
    this.updateBackgroundDimmer();
};
Window_Base.prototype.updateTone = function() {
    var tone = $gameSystem.windowTone();
    this.setTone(tone[0], tone[1], tone[2]);
};
Window_Base.prototype.updateOpen = function() {
    if (this._opening) {
        this.openness += 32;
        if (this.isOpen()) {
            this._opening = false;
        }
    }
};
Window_Base.prototype.updateClose = function() {
    if (this._closing) {
        this.openness -= 32;
        if (this.isClosed()) {
            this._closing = false;
        }
    }
};
Window_Base.prototype.updateBackgroundDimmer = function() {
    if (this._dimmerSprite) {
        this._dimmerSprite.opacity = this.openness;
    }
};
function Game_System() { this._windowTone = null; }
Game_System.prototype.windowTone = function() {
    return this._windowTone || $dataSystem.windowTone;
};
var $dataSystem = { windowTone: [0, 0, 0] }, $gameSystem = new Game_System();
var Input = { down: '', isRepeated: function(k) { return k === this.down; }, isTriggered: function(k) { return k === this.down; } };
var TouchInput = { wheelY: 0, trig: false, isTriggered: function() { return this.trig; }, isCancelled: function() { return false; }, isPressed: function() { return this.trig; } };
var SoundManager = { playCursor: function() {} };
function Window_Selectable() { Window_Base.call(this); this._index = 0; this._stayCount = 0; this._cursorFixed = false; this._cursorAll = false; }
Window_Selectable.prototype = Object.create(Window_Base.prototype);
(function(p) {
    p.index = function() { return this._index; };
    p.maxItems = function() { return 9; };
    ['cursorDown', 'cursorUp', 'cursorRight', 'cursorLeft', 'cursorPagedown', 'cursorPageup', 'processOk', 'processCancel',
     'processPagedown', 'processPageup', 'scrollDown', 'scrollUp', 'onTouch', 'updateArrows'].forEach(function(k) {
        p[k] = function() { this.log.push(k); };
    });
    p.isHandled = p.isOkEnabled = p.isCancelEnabled = p.isTouchedInsideFrame = function() { return true; };
    p.isOkTriggered = function() { return Input.isTriggered('ok'); };
    p.isCancelTriggered = function() { return Input.isTriggered('cancel'); };
})(Window_Selectable.prototype);
Window_Selectable.prototype.update = function() {
    Window_Base.prototype.update.call(this);
    this.updateArrows();
    this.processCursorMove();
    this.processHandling();
    this.processWheel();
    this.processTouch();
    this._stayCount++;
};
Window_Selectable.prototype.isOpenAndActive = function() {
    return this.isOpen() && this.active;
};
Window_Selectable.prototype.isCursorMovable = function() {
    return (this.isOpenAndActive() && !this._cursorFixed &&
            !this._cursorAll && this.maxItems() > 0);
};
Window_Selectable.prototype.processCursorMove = function() {
    if (this.isCursorMovable()) {
        var lastIndex = this.index();
        if (Input.isRepeated('down')) {
            this.cursorDown(Input.isTriggered('down'));
        }
        if (Input.isRepeated('up')) {
            this.cursorUp(Input.isTriggered('up'));
        }
        if (Input.isRepeated('right')) {
            this.cursorRight(Input.isTriggered('right'));
        }
        if (Input.isRepeated('left')) {
            this.cursorLeft(Input.isTriggered('left'));
        }
        if (!this.isHandled('pagedown') && Input.isTriggered('pagedown')) {
            this.cursorPagedown();
        }
        if (!this.isHandled('pageup') && Input.isTriggered('pageup')) {
            this.cursorPageup();
        }
        if (this.index() !== lastIndex) {
            SoundManager.playCursor();
        }
    }
};
Window_Selectable.prototype.processHandling = function() {
    if (this.isOpenAndActive()) {
        if (this.isOkEnabled() && this.isOkTriggered()) {
            this.processOk();
        } else if (this.isCancelEnabled() && this.isCancelTriggered()) {
            this.processCancel();
        } else if (this.isHandled('pagedown') && Input.isTriggered('pagedown')) {
            this.processPagedown();
        } else if (this.isHandled('pageup') && Input.isTriggered('pageup')) {
            this.processPageup();
        }
    }
};
Window_Selectable.prototype.processWheel = function() {
    if (this.isOpenAndActive()) {
        var threshold = 20;
        if (TouchInput.wheelY >= threshold) {
            this.scrollDown();
        }
        if (TouchInput.wheelY <= -threshold) {
            this.scrollUp();
        }
    }
};
Window_Selectable.prototype.processTouch = function() {
    if (this.isOpenAndActive()) {
        if (TouchInput.isTriggered() && this.isTouchedInsideFrame()) {
            this._touching = true;
            this.onTouch(true);
        } else if (TouchInput.isCancelled()) {
            if (this.isCancelEnabled()) {
                this.processCancel();
            }
        }
        if (this._touching) {
            if (TouchInput.isPressed()) {
                this.onTouch(false);
            } else {
                this._touching = false;
            }
        }
    } else {
        this._touching = false;
    }
};
`;
const plugins = {
    none: '',
    // YEP_BattleEngineCore's input lock and a plugin that extends the touch check.
    yep: `var Yanfly = { BEC: { Window_Selectable_isCursorMovable: Window_Selectable.prototype.isCursorMovable } };
Window_Selectable.prototype.isCursorMovable = function() {
    if (this._inputLock) return false;
    return Yanfly.BEC.Window_Selectable_isCursorMovable.call(this);
};
var touch0 = Window_Selectable.prototype.processTouch;
Window_Selectable.prototype.processTouch = function() { this.log.push('touch plugin'); touch0.call(this); };`,
    // A plugin that lets a window without focus be operated: nothing may be skipped.
    always: `Window_Selectable.prototype.isCursorMovable = function() { return true; };`
};
function world(fast, plugin, logs) {
    const ctx = { console: { log: t => logs.push(t) } };
    ctx.window = ctx;
    vm.createContext(ctx);
    vm.runInContext(stock + plugin, ctx);
    vm.runInContext(hash + `var loopFastCount = 0, srcLet = function(f) { return f ? String(f).replace(/\\/\\*[\\s\\S]*?\\*\\//g, '').replace(/\\/\\/[^\\n]*/g, '').replace(/\\b(?:const|let)\\b/g, 'var').replace(/\\s+/g, '') : ''; };`, ctx);
    if (fast) vm.runInContext('(function(){' + base + sel + '})();', ctx);
    vm.runInContext('var w = new Window_Selectable();', ctx);
    return ctx;
}
let seed = 7;
const rnd = n => { seed = (seed * 1103515245 + 12345) & 0x7fffffff; return (seed >> 8) % n; };
for (const name of Object.keys(plugins)) {
    const logs = [], a = world(false, plugins[name], []), b = world(true, plugins[name], logs);
    assert(logs.some(l => l.includes('at rest')), name + ': window part on');
    assert.equal(logs.some(l => l.includes('without focus')), name !== 'always', name + ': input part');
    for (let i = 0; i < 4000; i++) {
        const op = rnd(12), v = rnd(256), k = ['', 'down', 'ok', 'cancel', 'pagedown'][rnd(5)], t = rnd(2) === 0, tone = [v, 0, rnd(3)];
        for (const c of [a, b]) {
            const w = c.w;
            c.Input.down = k; c.TouchInput.trig = t; c.TouchInput.wheelY = v > 200 ? 40 : 0;
            if (op === 0) w.active = !w.active;
            if (op === 1) { w._opening = true; w._closing = false; }
            if (op === 2) { w._closing = true; w._opening = false; }
            if (op === 3) c.$gameSystem._windowTone = tone;
            if (op === 4) w._dimmerSprite = w._dimmerSprite ? null : { opacity: 0 };
            if (op === 5) w._touching = true;
            if (op === 6) w._inputLock = t;
            if (op === 7) w.openness = v < 60 ? 0 : 255;
            w.log.length = 0;
            w.update();
        }
        // A closed window without focus is parked completely (older shortcut): only its counters are compared.
        const state = c => JSON.stringify([c.w._openness, !!c.w._opening, !!c.w._closing, c.w.active, c.w._dimmerSprite, !!c.w._touching, c.w._stayCount]);
        assert.equal(state(b), state(a), name + ' step ' + i);
        if (a.w._openness > 0) {
            const la = a.w.log.filter(x => !x.startsWith('back')), lb = b.w.log.filter(x => !x.startsWith('back'));
            // The step that closes the window may still count as closed before it.
            assert.deepEqual(Array.from(lb), Array.from(la), name + ' calls in step ' + i);
            assert.deepEqual(Array.from(b.w._colorTone), Array.from(a.w._colorTone), name + ' tone in step ' + i);
        }
    }
}

// The frame of a window with opacity 0.
{
    const walk = read('pixi_walk_fast.js');
    const UT = function updateTransform() {
        this._boundsID++;
        this.transform.updateTransform(this.parent.transform);
        this.worldAlpha = this.alpha * this.parent.worldAlpha;
        for (var i = 0, j = this.children.length; i < j; ++i) {
            var child = this.children[i];
            if (child.visible) {
                child.updateTransform();
            }
        }
    };
    const RC = function renderCanvas(renderer) {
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
    };
    let id = 0;
    class Transform {
        constructor() { this.x = 0; this.y = 0; this.scale = { _x: 1, _y: 1 }; this.worldTransform = { a: 1, b: 0, c: 0, d: 1, tx: 0, ty: 0 }; this._worldID = 0; this._parentID = -1; this.runs = 0; }
        updateTransform(p) {
            this.runs++;
            const m = p.worldTransform, w = this.worldTransform;
            w.a = m.a * this.scale._x; w.d = m.d * this.scale._y; w.tx = m.tx + this.x * m.a; w.ty = m.ty + this.y * m.d;
            this._parentID = p._worldID; this._worldID = ++id;
        }
    }
    const build = off => {
        function Container() { this.children = []; this.visible = true; this.renderable = true; this.alpha = 1; this.worldAlpha = 1; this._boundsID = 0; this.transform = new Transform(); }
        Container.prototype.updateTransform = eval('(' + UT + ')');
        Container.prototype.renderCanvas = eval('(' + RC + ')');
        Container.prototype._renderCanvas = function() {};
        Container.prototype.addChild = function(c) { this.children.push(c); c.parent = this; return c; };
        function PSprite() { Container.call(this); }
        PSprite.prototype = Object.create(Container.prototype);
        function CanvasRenderer() { this.blendModes = []; }
        CanvasRenderer.prototype.render = function(root) { root.updateTransform(); };
        function Window() { Container.call(this); }
        Window.prototype = Object.create(Container.prototype);
        Window.prototype._createAllParts = function() {};
        const ctx = { console: { log() {} }, PIXI: { Container, Sprite: PSprite, CanvasRenderer }, Window };
        ctx.window = ctx;
        vm.createContext(ctx);
        vm.runInContext(walk, ctx);
        assert.equal(ctx.__hrpgWalkFast.updateTransform, true);
        if (off) ctx.__hrpgNoFrameSkip = true;   // read while drawing, so a probe can set it late
        assert.equal(ctx.__hrpgWalkFast.frameSkip, true);
        const root = new Container(); root.parent = { transform: new Transform(), worldAlpha: 1 };
        const w = root.addChild(new Window());
        const box = w._windowSpriteContainer = w.addChild(new Container());
        w._windowBackSprite = box.addChild(new Container());
        w._windowFrameSprite = box.addChild(new Container());
        const pieces = [];
        for (let i = 0; i < 8; i++) { const p = w._windowFrameSprite.addChild(new Container()); p.transform.x = i * 10; pieces.push(p); }
        return { root, w, box, pieces, gl: new CanvasRenderer(), Container };
    };
    const place = o => o.pieces.map(p => [p.transform.worldTransform.tx, p.transform.worldTransform.ty, p.worldAlpha]);
    const a = build(true), b = build(false);
    const both = f => { f(a); f(b); };
    both(o => o.gl.render(o.root));
    assert.deepEqual(place(b), place(a), 'visible frame');
    both(o => { o.box.alpha = 0; o.w.transform.x = 50; o.pieces.forEach(p => { p.transform.runs = 0; }); o.gl.render(o.root); });
    assert(a.pieces[0].transform.runs > 0 && b.pieces[0].transform.runs === 0, 'unseen pieces wait');
    assert.equal(b.box.worldAlpha, 0);
    assert.deepEqual(b.box.transform.worldTransform, a.box.transform.worldTransform, 'the container itself is current');
    // Someone asks outside of drawing: everything is worked out.
    both(o => { o.w.transform.x = 60; o.root.updateTransform(); });
    assert.deepEqual(place(b), place(a), 'outside of drawing');
    // Shown again: right in the same frame.
    both(o => { o.w.transform.x = 70; o.gl.render(o.root); o.box.alpha = 0.5; o.gl.render(o.root); });
    assert.deepEqual(place(b), place(a), 'shown again');
    // A closed window: scale 0.
    both(o => { o.box.transform.scale._y = 0; o.pieces.forEach(p => { p.transform.runs = 0; }); o.gl.render(o.root); });
    assert(b.pieces[0].transform.runs === 0 && b.box.worldAlpha === 0, 'closed frame waits');
    both(o => { o.box.transform.scale._y = 1; o.w.transform.x = 5; o.gl.render(o.root); });
    assert.deepEqual(place(b), place(a), 'opened again');
    // A plugin's own child in the container keeps all of it current.
    both(o => { o.box.alpha = 0; o.box.addChild(new o.Container()); o.w.transform.x = 9; o.gl.render(o.root); });
    assert.deepEqual(place(b), place(a), 'extra child');
    // A Spine model's slots have a bare transform: a matrix, no scale.
    both(o => {
        const slot = new o.Container();
        slot.transform = { worldTransform: { a: 1, b: 0, c: 0, d: 1, tx: 3, ty: 4 }, _worldID: 1, updateTransform() {} };
        const drawn = slot.addChild(new o.Container());
        o.root.addChild(slot);
        o.gl.render(o.root);
        assert.equal(drawn.transform.worldTransform.tx, 3, 'under a Spine slot');
    });
}
console.log('windows at rest ok');
