// VisuMZ light and TP speedups give the plugin's own answers with less work.
// Run: node test_visumz_fast.js
'use strict';
const fs = require('fs'), path = require('path'), vm = require('vm'), assert = require('assert');
const text = fs.readFileSync(path.join(__dirname, '../src/mv_logic_fast.js'), 'utf8');
const start = text.indexOf('function __hrpgApplyVisuMzFast');
const body = text.slice(start, text.indexOf('\n}\n', start) + 3);

function game(before) {
    const c = vm.createContext({ logs: [], console: { log: s => c.logs.push(s) } });
    vm.runInContext(`var window = this, lookups = 0, paints = 0, searches = 0, SceneManager = { _scene: {} };
    var regions = [1, 2, 1, 3, 2, 1], settings = { opacity100: [1], opacity50: [2] };
    function Bitmap(w, h) { this.width = w; this.height = h; this.ops = []; this._canvas = {}; this._baseTexture = { destroyed: false };
        var b = this; this.context = { getImageData: function() { return { data: b.ops }; } }; }
    function Sprite_LightingEffects() {}
    Sprite_LightingEffects.prototype.regionAutoLightOpacity = function(id) {
        lookups++;
        for (var v = 100; v > 0; v -= 5) if ((settings['opacity' + v] || []).includes(id)) return v;
        return 0;
    };
    Sprite_LightingEffects.prototype.createAutoLightBitmap = function() {
        return regions.map(function(r) { return this.regionAutoLightOpacity(r); }, this);
    };
    function Sprite_LightBase() {}
    Sprite_LightBase.prototype.generateLight = function() { return new Bitmap(1, 1); };
    function Sprite_RadialLight() { this.size = 0; }
    Sprite_RadialLight.prototype = Object.create(Sprite_LightBase.prototype);
    Sprite_RadialLight.prototype.getRadius = function(d) { return d.autoRadius ? Math.max(this.size, d.radius) : d.radius; };
    Sprite_RadialLight.prototype.generateLight = function(d) {
        paints++;
        var r = this.getRadius(d), b = new Bitmap(r * 2, r * 2);
        b.ops.push(r, d.color, d.intensity);
        return b;
    };
    function Sprite_ConicalLight() {}
    Sprite_ConicalLight.prototype = Object.create(Sprite_LightBase.prototype);
    Sprite_ConicalLight.prototype.generateLight = function(d) {
        paints++;
        var b = new Bitmap(d.radius * 2, d.radius * 2);
        b.ops.push(d.radius, d.color, d.intensity, d.angle, d.miniRadius);
        return b;
    };
    function Game_BattlerBase() { this.traits = []; this._mode = 'A'; }
    function Game_Battler() { Game_BattlerBase.call(this); }
    Game_Battler.prototype = Object.create(Game_BattlerBase.prototype);
    function Game_Actor() { Game_Battler.call(this); }
    Game_Actor.prototype = Object.create(Game_Battler.prototype);
    function Game_Enemy() { Game_Battler.call(this); }
    Game_Enemy.prototype = Object.create(Game_Battler.prototype);
    Game_BattlerBase.prototype.refresh = function() {};
    Game_BattlerBase.prototype.changeTpMode = function(m) { this._mode = m; };
    Game_BattlerBase.prototype.tpMode = function() { searches++; return this.traits.length ? this.traits[0] : this._mode; };
    function Sprite_Gauge(b, type) { this._battler = b; this._statusType = type; this.seen = []; }
    Sprite_Gauge.prototype.update = function() {
        for (var i = 0; i < 8; i++) {
            this.seen.push(this._battler.tpMode());
            if (this.during) this.during(i);
        }
    };
    var VisuMZ = { EnhancedTP: {} };
    ${before || ''}
    ${body}
    __hrpgApplyVisuMzFast();
    var radial = new Sprite_RadialLight(), conical = new Sprite_ConicalLight();
    function light(o) { return Object.assign({ radius: 10, color: '#f00', intensity: 0.5, angle: 60, miniRadius: 3, autoRadius: false }, o); }`, c);
    const run = e => vm.runInContext(e, c);
    run.logs = c.logs;
    return run;
}

// Region lights: same map, each region looked up once; asked afresh next time.
let g = game(), off = game('window.__hrpgNoVisuMzFast = true;');
const map = 'JSON.stringify(new Sprite_LightingEffects().createAutoLightBitmap())';
assert.strictEqual(g(map), off(map));
assert.strictEqual(g(map), '[100,50,100,0,50,100]');
assert.strictEqual(g('lookups'), 6);
assert.strictEqual(off('lookups'), 6);
g('settings.opacity50 = [3]');
assert.strictEqual(g(map), '[100,0,100,50,0,100]', 'nothing is kept between two maps');
g('lookups = 0; var l = new Sprite_LightingEffects(); l.regionAutoLightOpacity(1); l.regionAutoLightOpacity(1)');
assert.strictEqual(g('lookups'), 2, 'other callers are not remembered');

// Lights: shared only when everything painted from is the same.
assert.strictEqual(g('radial.generateLight(light()) === radial.generateLight(light())'), true);
assert.strictEqual(g('conical.generateLight(light()) === conical.generateLight(light())'), true);
assert.strictEqual(g('paints'), 2);
assert.strictEqual(g('radial.generateLight(light()) === conical.generateLight(light())'), false);
for (const o of ["{ color: '#0f0' }", '{ radius: 11 }', '{ intensity: 0.6 }', '{ angle: 61 }', '{ miniRadius: 4 }'])
    assert.strictEqual(g(`conical.generateLight(light(${o})) === conical.generateLight(light())`), false, o);
assert.strictEqual(g('conical.generateLight(light({ angle: 61 })).ops.join()'), off('conical.generateLight(light({ angle: 61 })).ops.join()'));
// The radius may depend on the sprite and not only on the light.
g('var big = new Sprite_RadialLight(); big.size = 50; var small = new Sprite_RadialLight(); small.size = 20');
assert.strictEqual(g('big.generateLight(light({ autoRadius: true })).width'), 100);
assert.strictEqual(g('small.generateLight(light({ autoRadius: true })).width'), 40);
assert.strictEqual(g('big.generateLight(light({ autoRadius: true })).width'), 100);
// A destroyed picture and one of an earlier scene are not used again.
g('var a = radial.generateLight(light()); a._baseTexture.destroyed = true');
assert.strictEqual(g('radial.generateLight(light()) === a'), false);
g('a = radial.generateLight(light()); SceneManager._scene = {}');
assert.strictEqual(g('radial.generateLight(light()) === a'), false);

// Painters that use random numbers, other fields or change the light: never shared, same random numbers.
for (const paint of ['Math.random()', 'this.phase = 1', 'this._x', 'd.count = 1', 'd.nested.a', "'z' in d", 'Object.keys(d)']) {
    const p = `Sprite_RadialLight.prototype.generateLight = function(d) { paints++; ${paint}; return new Bitmap(d.radius, 1); };`;
    g = game(p);
    const l = 'light({ nested: { a: 1 } })';
    assert.strictEqual(g(`radial.generateLight(${l}) === radial.generateLight(${l})`), false, paint);
    assert.strictEqual(g('paints'), 2, paint);
}
g = game('var rolls = 0; Math.random = function() { rolls++; return 0.5; }; var own = Math.random; Sprite_RadialLight.prototype.generateLight = function(d) { Math.random(); throw new Error("x"); };');
assert.throws(() => g('radial.generateLight(light())'));
assert.strictEqual(g('rolls === 1 && Math.random === own'), true, 'the random function is put back');

// TP mode: one search per gauge update, and changes in between are seen.
g = game();
g("var one = new Game_Actor(), two = new Game_Enemy(); two._mode = 'B'; var tp = new Sprite_Gauge(one, 'tp'), tp2 = new Sprite_Gauge(two, 'tp'), hp = new Sprite_Gauge(one, 'hp')");
g('tp.update(); tp2.update()');
assert.strictEqual(g('searches'), 2);
assert.strictEqual(g("tp.seen.join('') + tp2.seen.join('')"), 'AAAAAAAABBBBBBBB');
g("searches = 0; one.traits = ['F']; tp.seen = []; tp.update()");
assert.strictEqual(g("tp.seen.join('')"), 'FFFFFFFF', 'the next update searches again');
g("one.traits = []; tp.seen = []; tp.during = function(i) { if (i === 3) one.changeTpMode('C'); }; tp.update()");
assert.strictEqual(g("tp.seen.join('')"), 'AAAACCCC', 'a change during the update is seen');
g('searches = 0; hp.update(); one.tpMode(); one.tpMode()');
assert.strictEqual(g('searches'), 10, 'only TP gauges remember');
g('tp.during = function() { throw new Error("x"); }');
assert.throws(() => g('tp.update()'));
g('searches = 0; one.tpMode(); one.tpMode()');
assert.strictEqual(g('searches'), 2, 'nothing is remembered after an error');

// The test aid reports a wrong answer and nothing else.
g = game('window.__hrpgCheckVisuMz = true;');
g("var one = new Game_Actor(), tp = new Sprite_Gauge(one, 'tp'); tp.update(); radial.generateLight(light()); radial.generateLight(light()); new Sprite_LightingEffects().createAutoLightBitmap()");
assert.strictEqual(g.logs.filter(l => l.includes('DIFFERENT')).length, 0);
g("tp.during = function() { one._mode = 'Z'; }; tp.update()");
assert(g.logs.some(l => l.includes('DIFFERENT TP mode')));

// Games without these plugins are left alone.
g = game('Sprite_LightingEffects = Sprite_RadialLight = undefined; Sprite_ConicalLight = undefined; delete VisuMZ.EnhancedTP; var keep = Sprite_Gauge.prototype.update; Sprite_RadialLight = function() {}; Sprite_ConicalLight = function() {};');
assert.strictEqual(g('Sprite_Gauge.prototype.update === keep'), true);
assert.strictEqual(g.logs.length, 0);
console.log('visumz light and TP speedups: OK');
