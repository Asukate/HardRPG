// mv_window_release.js: coalesced & hidden-deferred Window._refreshAllParts.
'use strict';
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');

const source = fs.readFileSync(path.join(__dirname, '../src/mv_window_release.js'), 'utf8');

function setup(flags) {
    const env = { console: { log() {} } };
    env.window = env;
    if (flags) env.__hrpgFlags = flags;
    vm.createContext(env);
    vm.runInContext(`
        function Bitmap() {}
        function Scene_Boot() {}
        Scene_Boot.prototype.start = function() {};
        var SceneManager = {
            _scene: null,
            _nextScene: null,
            isSceneChanging: function() { return !!this._nextScene; },
            isCurrentSceneBusy: function() { return false; },
            changeScene: function() {
                this._scene = this._nextScene;
                this._nextScene = null;
                if (this._scene && this._scene.create) this._scene.create();
            },
            onSceneStart: function() {},
            renderScene: function() {},
            snap: function() {}
        };
        function Window() { this.visible = true; this.refreshes = 0; this.backs = 0; this.cursors = 0; this.scrolls = 0; }
        Window.prototype._refreshAllParts = function() {
            this.refreshes++;
            this._refreshBack();
            this._refreshFrame();
            this._refreshCursor();
        };
        Window.prototype._refreshBack = function() { this.backs++; };
        Window.prototype._refreshFrame = function() {};
        Window.prototype._refreshCursor = function() { this.cursors++; };
        Window.prototype._updateCursor = function() {};
        Window.prototype.updateTransform = function() {};
        function Window_Base() {}
        Window_Base.prototype = Object.create(Window.prototype);
        Window_Base.prototype.constructor = Window_Base;
        Window_Base.prototype.initialize = function() {
            Window.call(this);
            // Simulate stock MV calling _refreshAllParts 4 times during initialize
            this._refreshAllParts();
            this._refreshAllParts();
            this._refreshBack();
            this._refreshAllParts();
            this._refreshCursor();
            this._refreshAllParts();
        };
        Window_Base.prototype.show = function() { this.visible = true; };
        Window_Base.prototype.hide = function() { this.visible = false; };
        Window_Base.prototype.open = function() { this._opening = true; };
        function Window_Selectable() {}
        Window_Selectable.prototype = Object.create(Window_Base.prototype);
        Window_Selectable.prototype.constructor = Window_Selectable;
        Window_Selectable.prototype._refreshAllParts = function() {
            Window.prototype._refreshAllParts.call(this);
            this.scrolls++;
        };
    `, env);
    vm.runInContext(source, env);
    vm.runInContext('new Scene_Boot().start();', env);
    return env;
}

// 1. Coalesces 4x _refreshAllParts during Window_Base.initialize outside scene change -> 1 refresh.
{
    const env = setup();
    const r = vm.runInContext(`
        var w = new Window_Selectable();
        w.initialize();
        ({ refreshes: w.refreshes, backs: w.backs, cursors: w.cursors, scrolls: w.scrolls, stats: window.__hrpgLazyWinParts })
    `, env);
    assert.equal(r.refreshes, 1);
    assert.equal(r.backs, 1);
    assert.equal(r.cursors, 1);
    assert.equal(r.scrolls, 1);
    assert(r.stats.skipped >= 5);
}

// 2. During Scene.create(), visible windows flush once at onSceneStart; hidden windows stay deferred until show() or visible=true + renderScene().
{
    const env = setup();
    const r = vm.runInContext(`
        var wVis, wHidShow, wHidProp, wClosed;
        SceneManager._nextScene = {
            create: function() {
                wVis = new Window_Selectable(); wVis.initialize(); wVis._refreshAllParts();
                wHidShow = new Window_Selectable(); wHidShow.initialize(); wHidShow.hide();
                wHidProp = new Window_Selectable(); wHidProp.initialize(); wHidProp.visible = false;
                wClosed = new Window_Selectable(); wClosed.initialize(); wClosed._openness = 0;
            }
        };
        SceneManager.changeScene();
        var duringCreate = [wVis.refreshes, wHidShow.refreshes, wHidProp.refreshes, wClosed.refreshes];
        SceneManager.onSceneStart();
        var afterStart = [wVis.refreshes, wHidShow.refreshes, wHidProp.refreshes, wClosed.refreshes];
        wHidShow.show();
        var afterShow = [wVis.refreshes, wHidShow.refreshes, wHidProp.refreshes, wClosed.refreshes];
        wHidProp.visible = true;
        SceneManager.renderScene();
        var afterRender = [wVis.refreshes, wHidShow.refreshes, wHidProp.refreshes, wClosed.refreshes];
        wClosed.open();
        var afterOpen = [wVis.refreshes, wHidShow.refreshes, wHidProp.refreshes, wClosed.refreshes];
        ({ duringCreate, afterStart, afterShow, afterRender, afterOpen })
    `, env);
    assert.deepEqual(Array.from(r.duringCreate), [0, 0, 0, 0]);
    assert.deepEqual(Array.from(r.afterStart), [1, 0, 0, 0]);
    assert.deepEqual(Array.from(r.afterShow), [1, 1, 0, 0]);
    assert.deepEqual(Array.from(r.afterRender), [1, 1, 1, 0]);
    assert.deepEqual(Array.from(r.afterOpen), [1, 1, 1, 1]);
}

// 3. Off-switch restores eager refreshes.
{
    const env = setup({ noLazyWinParts: true });
    const r = vm.runInContext(`
        var w = new Window_Selectable();
        w.initialize();
        ({ refreshes: w.refreshes, backs: w.backs, scrolls: w.scrolls })
    `, env);
    assert.equal(r.refreshes, 4);
    assert.equal(r.backs, 5);
    assert.equal(r.scrolls, 4);
}

// 4. Plugin subclass overriding _refreshAllParts runs eagerly so frame/back bitmaps exist immediately.
{
    const env = setup();
    const r = vm.runInContext(`
        function Window_PluginSub() {}
        Window_PluginSub.prototype = Object.create(Window_Base.prototype);
        Window_PluginSub.prototype.constructor = Window_PluginSub;
        Window_PluginSub.prototype._refreshAllParts = function() {
            Window_Base.prototype._refreshAllParts.call(this);
            this.sawRefreshes = this.refreshes;
        };
        var w;
        SceneManager._nextScene = {
            create: function() {
                w = new Window_PluginSub();
                w.initialize();
            }
        };
        SceneManager.changeScene();
        SceneManager.onSceneStart();
        ({ refreshes: w.refreshes, sawRefreshes: w.sawRefreshes })
    `, env);
    assert(r.refreshes >= 1);
    assert.equal(r.sawRefreshes, r.refreshes);
}

// 5. Never-shown hidden windows from ended scenes are evicted from dirty Set on scene change (no dead-scene leak).
{
    const env = setup();
    const r = vm.runInContext(`
        var leaked = [];
        for (var i = 0; i < 4; i++) {
            SceneManager._nextScene = {
                children: [],
                create: function() {
                    var w = new Window_Base();
                    w.initialize();
                    w.hide();
                    this.children.push(w);
                    leaked.push(w);
                }
            };
            SceneManager.changeScene();
            SceneManager.onSceneStart();
        }
        SceneManager._nextScene = { children: [], create: function() {} };
        SceneManager.changeScene();
        SceneManager.onSceneStart();
        var before = window.__hrpgLazyWinParts.flushed;
        for (var j = 0; j < leaked.length; j++) leaked[j].visible = true;
        SceneManager.renderScene();
        var after = window.__hrpgLazyWinParts.flushed;
        ({ delta: after - before })
    `, env);
    assert.equal(r.delta, 0);
}

// 6. Exception in Scene.create() resets partsMaking so subsequent windows are not stuck deferred.
{
    const env = setup();
    const r = vm.runInContext(`
        SceneManager._nextScene = { create: function() { throw new Error('boom'); } };
        try { SceneManager.changeScene(); } catch (e) {}
        var w = new Window_Base();
        w.initialize();
        ({ refreshes: w.refreshes })
    `, env);
    assert.equal(r.refreshes, 1);
}

// 7. Bitmap.snap() flushes dirty windows whose openness was set directly without open().
{
    const env = setup();
    vm.runInContext(`Bitmap.snap = function(s) { return s; };`, env);
    // Re-run setup with Bitmap.snap already defined before Scene_Boot.start().
    const env2 = (() => {
        const e = { console: { log() {} } };
        e.window = e;
        vm.createContext(e);
        vm.runInContext(`
            function Bitmap() {}
            Bitmap.snap = function(s) { return s; };
            function Scene_Boot() {}
            Scene_Boot.prototype.start = function() {};
            var SceneManager = {
                _scene: null, _nextScene: null,
                isSceneChanging: function() { return !!this._nextScene; },
                isCurrentSceneBusy: function() { return false; },
                changeScene: function() {
                    this._scene = this._nextScene;
                    this._nextScene = null;
                    if (this._scene && this._scene.create) this._scene.create();
                },
                onSceneStart: function() {},
                renderScene: function() {},
                snap: function() {}
            };
            function Window() { this.visible = true; this.refreshes = 0; }
            Window.prototype._refreshAllParts = function() { this.refreshes++; };
            Window.prototype._refreshBack = function() {};
            Window.prototype._refreshFrame = function() {};
            Window.prototype._refreshCursor = function() {};
            function Window_Base() {}
            Window_Base.prototype = Object.create(Window.prototype);
            Window_Base.prototype.constructor = Window_Base;
            Window_Base.prototype.initialize = function() { Window.call(this); this._refreshAllParts(); };
            Window_Base.prototype.show = function() { this.visible = true; };
            Window_Base.prototype.hide = function() { this.visible = false; };
            Window_Base.prototype.open = function() { this._opening = true; };
        `, e);
        vm.runInContext(source, e);
        vm.runInContext('new Scene_Boot().start();', e);
        return e;
    })();
    const r2 = vm.runInContext(`
        var w;
        SceneManager._nextScene = {
            create: function() { w = new Window_Base(); w.initialize(); w._openness = 0; }
        };
        SceneManager.changeScene();
        SceneManager.onSceneStart();
        var beforeSnap = w.refreshes;
        w._openness = 255;
        Bitmap.snap(w);
        ({ beforeSnap: beforeSnap, afterSnap: w.refreshes })
    `, env2);
    assert.equal(r2.beforeSnap, 0);
    assert.equal(r2.afterSnap, 1);
}

// 8. A closed window is still updated: arrows and pause sign exist at once, and
// a class with its own cursor update gets all its parts at once.
{
    const env = setup();
    const r = vm.runInContext(`
        Window.prototype._refreshArrows = function() { this.arrows = true; };
        Window.prototype._refreshPauseSign = function() { this.pauseBitmap = {}; };
        function Window_OwnCursor() {}
        Window_OwnCursor.prototype = Object.create(Window_Base.prototype);
        Window_OwnCursor.prototype._updateCursor = function() { return this.cursors; };
        var closed, own;
        SceneManager._nextScene = {
            create: function() {
                closed = new Window_Base(); closed.initialize(); closed._openness = 0;
                own = new Window_OwnCursor(); own.initialize(); own._openness = 0;
            }
        };
        SceneManager.changeScene();
        ({ refreshes: closed.refreshes, arrows: closed.arrows, pause: !!closed.pauseBitmap, own: own.cursors })
    `, env);
    assert.equal(r.refreshes, 0);
    assert.equal(r.arrows, true);
    assert.equal(r.pause, true);
    assert(r.own > 0);
}

console.log('ok');
