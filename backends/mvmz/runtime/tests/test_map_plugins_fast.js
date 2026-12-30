// Old MPP_MapLight and MKR_PlayerSensor: the fast versions against the
// plugins' own functions, on the same random events.
'use strict';
const assert = require('assert').strict;
const fs = require('fs');
const path = require('path');
const vm = require('vm');
const read = f => fs.readFileSync(path.resolve(__dirname, '../src', f), 'utf8');
let seed = 7;
const rnd = n => (seed = (seed * 1103515245 + 12345) & 0x7fffffff) % n;

// ---- light layer: same pixels, fewer drawing calls
const logic = read('mv_logic_fast.js');
const cut = (a, b) => logic.slice(logic.indexOf(a), logic.indexOf(b, logic.indexOf(a)));
const fast = cut('function __hrpgSrcHash(', '\n}\n') + '\n}\n' +
    cut('function __hrpgApplyMapLightFast()', '// Battle screens: parts that plugins');
const mapLight = String.raw`
Tilemap.prototype._paintAllDarkness = function(startX, startY) {
    this._darknessBitmap.clear();
    var tileCols = Math.ceil(this._width / this._tileWidth) + 1;
    var tileRows = Math.ceil(this._height / this._tileHeight) + 1;
    var context = this._darknessBitmap.context;
    context.save();
    context.fillStyle = 'black';
    for (var y = 0; y < tileRows; y++) {
        for (var x = 0; x < tileCols; x++) {
            this._paintDarkness(startX, startY, x, y);
        }
    }
    context.restore();
    this._darknessBitmap._setDirty();
};

Tilemap.prototype._paintDarkness = function(startX, startY, x, y) {
    var regionId = this._readMapData(startX + x, startY + y, 5);
    var level = 0;
    if (MPPlugin.LightRegions1.contains(regionId)) {
        level = 1;
    } else if (MPPlugin.LightRegions2.contains(regionId)) {
        level = 2;
    } else if (MPPlugin.LightRegions3.contains(regionId)) {
        level = 3;
    } else if (MPPlugin.LightRegions4.contains(regionId)) {
        level = 4;
    } else if (MPPlugin.LightRegions5.contains(regionId)) {
        level = 5;
    } else if (MPPlugin.LightRegions6.contains(regionId)) {
        level = 6;
    } else if (MPPlugin.LightRegions7.contains(regionId)) {
        level = 7;
    }
    var context = this._darknessBitmap.context;
    context.globalAlpha = 1 - level / 7;
    context.fillRect(x, y, 1, 1);
};

Tilemap.prototype._updateDarkness = function(startX, startY) {
    if (this._darknessLayer.opacity > 0) {
        this._darknessLayer.bitmap.clear();
        var w = this._darknessBitmap.width;
        var h = this._darknessBitmap.height;
        this._darknessLayer.bitmap.blt(this._darknessBitmap, 0, 0, w, h, 0, 0, w*2, h*2);
        var sx = startX - $gameMap.displayX();
        var sy = startY - $gameMap.displayY();
        var mapLights = $gameMap.allMapLights();
        for (var i = 0; i < mapLights.length; i++) {
            var light = mapLights[i];
            if (light.isValid()) {
                var rgb = MPPlugin.LightColors[light.colorIndex - 1];
                if (rgb) {
                    var dx = light.scrolledX() - sx + 0.5;
                    var dy = light.scrolledY() - sy + 0.4;
                    var r = light.radius;
                    var alpha = light.opacity / 255;
                    this._drawMapLidht(dx, dy, rgb, r, alpha);
                }
            }
        }
    }
};

Tilemap.prototype._drawMapLidht = function(dx, dy, rgb, r, alpha) {
    var size = Tilemap._darknessTileSize;
    dx *= size;
    dy *= size;
    r *= size;
    var bitmap = this._darknessLayer.bitmap;
    var context = bitmap.context;
    var grad = context.createRadialGradient(dx, dy, 0, dx, dy, r);
    grad.addColorStop(0, 'rgba(%1,1)'.format(rgb));
    grad.addColorStop(1, 'rgba(%1,0)'.format(rgb));
    context.globalAlpha = alpha;
    bitmap.drawCircle(dx, dy, r, grad);
    context.globalAlpha = 1;
};
`;
const setup = String.raw`
const params = {}; for (let i = 1; i <= 7; i++) params['Light Level ' + i + ' Regions'] = i === 3 ? '3,11-13' : i === 5 ? '' : i === 6 ? '6,12' : i + ',' + (i + 24);
const PluginManager = { parameters: () => params };
const MPPlugin = { LightColors: ['255,255,255', '192,128,64'] };
for (let i = 1; i <= 7; i++) MPPlugin['LightRegions' + i] = i === 3 ? [3, 11, 12, 13] : i === 5 ? [] : i === 6 ? [6, 12] : [i, i + 24];
Array.prototype.contains = Array.prototype.includes;
String.prototype.format = function(a) { return this.replace('%1', a); };
let calls = 0;
function Bitmap(w, h) {
    const b = this; this.width = w; this.height = h; this.px = Array(w * h).fill('');
    this.context = { globalAlpha: 1, save() {}, restore() { this.globalAlpha = 1; },
        fillRect(x, y, w2, h2) { calls++; for (let j = y; j < y + h2; j++) for (let i = x; i < x + w2; i++) b.px[j * b.width + i] += this.fillStyle + this.globalAlpha; },
        createRadialGradient: (...a) => ({ a, addColorStop(...s) { this.a = this.a.concat(s); } }) };
}
Bitmap.prototype.clear = function() { this.px.fill(''); this.extra = ''; };
Bitmap.prototype._setDirty = function() {};
Bitmap.prototype.blt = function(s) { this.extra += s.px.join('|'); };
Bitmap.prototype.drawCircle = function(x, y, r, g) { calls++; this.extra += [x, y, r, this.context.globalAlpha].concat(g.a).join(); };
function Tilemap() { this._tileWidth = this._tileHeight = 48; this._width = 480; this._height = 336; this._createDarknessLayer(); }
Tilemap._darknessTileSize = 2;
Tilemap.prototype._createDarknessLayer = function() { this._darknessBitmap = new Bitmap(11, 8); this._darknessLayer = { opacity: 200, bitmap: new Bitmap(22, 16) }; };
Tilemap.prototype._readMapData = function(x, y) { return regions[((y % 20 + 20) % 20) * 30 + (x % 30 + 30) % 30]; };
let regions = [], lights = [], cam = [0, 0];
const $gameMap = { displayX: () => cam[0], displayY: () => cam[1], allMapLights: () => lights.slice() };
`;
function world(install) {
    const c = vm.createContext({ console: { log() {} } });
    vm.runInContext('var window = globalThis;' + setup + mapLight + fast + (install ? '__hrpgApplyMapLightFast();' : '') + `
        const map = new Tilemap();
        function step(e) {
            regions = e.regions; cam = e.cam; map._darknessLayer.opacity = e.opacity;
            lights = e.lights.map(l => Object.assign({ isValid() { return this.colorIndex > 0 && this.radius > 0 && this.opacity > 0; },
                scrolledX() { return this.x - cam[0]; }, scrolledY() { return this.y - cam[1]; } }, l));
            if (e.rebuild) map._createDarknessLayer();
            const sx = Math.floor(cam[0]), sy = Math.floor(cam[1]);
            if (e.paint) map._paintAllDarkness(sx, sy);
            map._updateDarkness(sx, sy);
            return map._darknessBitmap.px.join() + '#' + map._darknessLayer.bitmap.extra;
        }
        function count() { return calls; }`, c);
    return c;
}
const stock = world(false), quick = world(true);
const e = { regions: Array.from({ length: 600 }, () => rnd(3) ? 0 : rnd(40)), cam: [3, 4], opacity: 200, lights: [], paint: true, rebuild: false };
for (let i = 0; i < 3000; i++) {
    e.paint = i === 0 || rnd(5) === 0; e.rebuild = false;
    const k = rnd(14);
    if (k === 0) { e.cam = [rnd(80) / 4 - 3, rnd(60) / 4 - 3]; e.paint = true; }
    if (k === 1) { e.regions = e.regions.slice(); e.regions[rnd(600)] = rnd(40); e.paint = true; }
    if (k === 2) e.lights = Array.from({ length: rnd(5) }, () => ({ x: rnd(20), y: rnd(20), radius: rnd(4), opacity: rnd(3) * 100, colorIndex: rnd(4) }));
    if (k === 3 && e.lights.length) e.lights[0].opacity = rnd(256);
    if (k === 4) e.opacity = rnd(2) * 200;
    if (k === 5) { e.rebuild = true; e.paint = true; }
    stock.e = quick.e = e;
    assert.equal(vm.runInContext('step(e)', quick), vm.runInContext('step(e)', stock), 'light frame ' + i);
}
const a = vm.runInContext('count()', stock), b = vm.runInContext('count()', quick);
assert(b * 5 < a, b + ' of ' + a + ' drawing calls');

// ---- sensor settings: same answers, words converted once
const env = { Utils: { RPGMAKER_NAME: 'MV' }, console: { log() {} } };
env.window = env;
vm.runInNewContext(read('mv_plugin_rewrites.js'), env);
const plugin = 'js/plugins/MKR_PlayerSensor.js';
const sensor = String.raw`(function() {
    const CEC = function(params) {
        let text, value, type, def, min, max;
        text = String(params[0]);
        text = text.replace(/\\/g, '\x1b');
        text = text.replace(/\x1b\x1b/g, '\\');
        type = params[1];
        def = params[2];
        min = params[3];
        max = params[4];

        text = convertEscapeCharacters(text);

        switch(type) {
            case "bool":
                if(text == "") {
                    value = (def)? true : false;
                } else {
                    value = text === true || text.toUpperCase() === "ON" || text.toUpperCase() === "TRUE" || text.toUpperCase() === "1";
                }
                break;
            case "num":
                value = (isFinite(text))? parseInt(text, 10) : (isFinite(def))? parseInt(def, 10) : 0;
                value = value.clamp(min, max);
                break;
            case "float":
                value = (isFinite(text))? parseFloat(text) : (isFinite(def))? parseFloat(def) : 0;
                value = value.clamp(min, max);
                break;
            case "string":
                if(text == "") {
                    value = (def != "")? def : value;
                } else {
                    value = text;
                }
                break;
            case "switch":
                if(value == "") {
                    value = (def != "")? def : value;
                }
                if(!value.match(/^([A-D]|\d+)$/)) {
                    throw new Error('Plugin parameter value is not switch : '+param+' : '+value);
                }
                break;
            default:
                throw new Error('[CEC] Plugin parameter type is illegal: '+type);
                break;
        }

        return value;
    };

    const convertEscapeCharacters = function(text) {
        let windowChild;

        if(typeof text == "string") {
            if(SceneManager._scene && SceneManager._scene._windowLayer) {
                windowChild = SceneManager._scene._windowLayer.children[0];
                text = windowChild ? windowChild.convertEscapeCharacters(text) : text;
            } else {
                text = ConvVb(text);
            }
        }

        return text;
    };

    const ConvVb = function(text) {
        let num, regExp;
        regExp = /^\x1bV\[(\d+)\]$/i;

        if(typeof text == "string") {
            text = text.replace(/\\/g, '\x1b');
            text = text.replace(/\x1b\x1b/g, '\\');

            text = text.replace(regExp, function() {
                num = parseInt(arguments[1]);
                return $gameVariables.value(num);
            }.bind(this));
            text = text.replace(regExp, function() {
                num = parseInt(arguments[1]);
                return $gameVariables.value(num);
            }.bind(this));
        }

        return text;
    };

    function getRegionIds() {
        let ArrayRegionId, results, i, argCount, ary;
        ArrayRegionId = [];

        if(arguments && arguments.length > 0) {
            argCount = arguments.length;
            for(i = 0; i < argCount; i++) {
                if(Array.isArray(arguments[i]) && arguments[i].length > 0) {
                    ArrayRegionId.push(CEC(arguments[i][0]));
                } else if(typeof arguments[i] == "string") {
                    ary = arguments[i].split("_").filter(function(val){
                        return val != "" && val != "0";
                    }).map(function(val) {
                        return parseInt(ConvVb(val), 10);
                    });
                    Array.prototype.push.apply(ArrayRegionId, ary);
                } else if(isFinite(arguments[i])) {
                    ArrayRegionId.push(parseInt(arguments[i], 10));
                }
            }
        }

        return ArrayRegionId.filter(function(val, i, self) {
            return self.indexOf(val) === i && val > 0;
        });
    }
    const DefRegionDecisions = settings;
    Character.prototype.getRegionDecision = function() {
        return parseInt(ConvVb(this._regionDecision), 10);
    };
    Character.prototype.regions = function() {
        let regionDecisions;
        regionDecisions = getRegionIds(DefRegionDecisions, this.getRegionDecision());
        return regionDecisions;
    };
    read = CEC;
})();`;
const fastSensor = env.__hrpgRewritePluginSource(plugin, sensor);
assert.notEqual(fastSensor, sensor);
env.__hrpgNoSensorFast = 1;
assert.equal(env.__hrpgRewritePluginSource(plugin, sensor), sensor);
function sensorWorld(text, settings, scene) {
    const c = vm.createContext({ settings, converted: 0, vars: { 1: 5, 2: 9 }, read: null });
    vm.runInContext(`function Character() {} const $gameVariables = { value: n => vars[n] };
        Number.prototype.clamp = function(a, b) { return Math.min(Math.max(this, a), b); };
        const SceneManager = { _scene: ${scene ? `{ _windowLayer: { children: [{ convertEscapeCharacters(t) { converted++; return t.replace(/\\\\V\\[(\\d+)\\]/g, (m, n) => vars[n]); } }] } }` : 'null'} };` + text, c);
    return c;
}
for (const scene of [true, false]) {
    const settings = () => [['3', 'string', 0], ['\\V[1]', 'string', 0], ['12', 'string', 0]];
    const s1 = settings(), s2 = settings();
    const slow = sensorWorld(sensor, s1, scene), quick2 = sensorWorld(fastSensor, s2, scene);
    const p1 = [['true', 'bool', false], ['7', 'num', 0, 0, 5], ['', 'bool', true], ['\\V[2]', 'num', 0, 0, 99], ['0.5', 'float', 0, 0, 1]];
    const p2 = p1.map(p => p.slice());
    const who = [0, 0, 0, 0].map(() => ({}));
    for (let i = 0; i < 400; i++) {
        if (rnd(20) === 0) slow.vars[1 + rnd(2)] = quick2.vars[1 + rnd(2)] = rnd(50);
        quick2.vars = Object.assign({}, slow.vars);
        const n = rnd(p1.length);
        if (rnd(30) === 0) p1[n][0] = p2[n][0] = ['true', 'false', '3', '\\V[1]', '']['01234'[rnd(5)]];
        slow.p = p1[n]; quick2.p = p2[n];
        assert.deepEqual(vm.runInContext('read(p)', quick2), vm.runInContext('read(p)', slow));
        const own = ['4', '-1', '\\V[1]', '', '8'][rnd(5)];
        slow.own = quick2.own = own;
        const ask = 'c = new Character(); c._regionDecision = own; JSON.stringify(c.regions())';
        assert.equal(vm.runInContext('var c;' + ask, quick2), vm.runInContext('var c;' + ask, slow));
    }
    if (scene) assert(quick2.converted < slow.converted, quick2.converted + ' of ' + slow.converted);
}
console.log('map light: ' + b + ' of ' + a + ' drawing calls; sensor settings match');
