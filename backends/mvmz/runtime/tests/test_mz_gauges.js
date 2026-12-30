// MZ gauges and text colours: mv_logic_fast.js against the stock functions on
// the same random values. Every frame must show the same picture.
'use strict';
const assert = require('assert').strict;
const fs = require('fs');
const path = require('path');
const vm = require('vm');
const file = fs.readFileSync(path.resolve(__dirname, '../src/mv_logic_fast.js'), 'utf8');
const from = file.indexOf('    // MZ asks for the colour of every actor name'), to = file.indexOf('    // Keep the YEP wrapper', from);
assert(from > 0 && to > from);
const stockPixel = /var stockGetPixel = .*/.exec(file)[0];
const srcLet = /function srcLet\(f\) \{.*\}/.exec(file)[0];

const stock = String.raw`
function Bitmap(w, h) { this.width = w; this.height = h; this.ops = ''; this._baseTexture = { dirtyId: 0 }; this.paintOpacity = 255; this.fontBold = this.fontItalic = false; }
Bitmap.prototype.isReady = function() { return true; };
Bitmap.prototype.mark = function(s) { draws++; this.ops += s; this._baseTexture.dirtyId++; };
Bitmap.prototype.clear = function() { this.ops = ''; this.mark(''); };
Bitmap.prototype.fillRect = function(...a) { this.mark('F' + a); };
Bitmap.prototype.gradientFillRect = function(...a) { this.mark('G' + a); };
Bitmap.prototype.drawText = function(...a) { this.mark('T' + a + [this.fontFace, this.fontSize, this.textColor, this.outlineColor, this.outlineWidth, this.paintOpacity]); };
Bitmap.prototype.measureTextWidth = function(s) { return String(s).length * this.fontSize * 0.51; };
Bitmap.prototype.getPixel = function(x, y) {
    const data = this.context.getImageData(x, y, 1, 1).data;
    let result = "#";
    for (let i = 0; i < 3; i++) {
        result += data[i].toString(16).padZero(2);
    }
    return result;
};
function ColorManager() {}
ColorManager.textColor = function(n) {
    const px = 96 + (n % 8) * 12 + 6;
    const py = 144 + Math.floor(n / 8) * 12 + 6;
    return this._windowskin.getPixel(px, py);
};
ColorManager.normalColor = function() { return this.textColor(0); };
ColorManager.systemColor = function() { return this.textColor(16); };
ColorManager.hpColor = function(b) { return this.textColor(b.hp === 0 ? 18 : b.hp < b.mhp / 4 ? 17 : 0); };
ColorManager.mpColor = ColorManager.tpColor = ColorManager.normalColor;
ColorManager.outlineColor = () => 'black';
['hpGaugeColor1', 'hpGaugeColor2', 'mpGaugeColor1', 'mpGaugeColor2', 'tpGaugeColor1', 'tpGaugeColor2', 'ctGaugeColor1', 'ctGaugeColor2', 'gaugeBackColor'].forEach((k, i) => ColorManager[k] = function() { return this.textColor(19 + i); });
function Sprite_Gauge(b, type) { this._battler = b; this._statusType = type; this._value = this._maxValue = this._targetValue = this._targetMaxValue = NaN; this._duration = 0; this._flashingCount = 0;
    this.bitmap = new Bitmap(this.bitmapWidth(), this.bitmapHeight()); this._value = this.currentValue(); this._maxValue = this.currentMaxValue(); this.updateBitmap(); }
Sprite_Gauge.prototype.setBlendColor = function() {};
Sprite_Gauge.prototype.bitmapWidth = function() {
    return 128;
};

Sprite_Gauge.prototype.bitmapHeight = function() {
    return 32;
};

Sprite_Gauge.prototype.textHeight = function() {
    return 24;
};

Sprite_Gauge.prototype.gaugeHeight = function() {
    return 12;
};

Sprite_Gauge.prototype.gaugeX = function() {
    if (this._statusType === "time") {
        return 0;
    } else {
        return this.measureLabelWidth() + 6;
    }
};

Sprite_Gauge.prototype.labelY = function() {
    return 3;
};

Sprite_Gauge.prototype.labelFontFace = function() {
    return $gameSystem.mainFontFace();
};

Sprite_Gauge.prototype.labelFontSize = function() {
    return $gameSystem.mainFontSize() - 2;
};

Sprite_Gauge.prototype.valueFontFace = function() {
    return $gameSystem.numberFontFace();
};

Sprite_Gauge.prototype.valueFontSize = function() {
    return $gameSystem.mainFontSize() - 6;
};

Sprite_Gauge.prototype.setup = function(battler, statusType) {
    this._battler = battler;
    this._statusType = statusType;
    this._value = this.currentValue();
    this._maxValue = this.currentMaxValue();
    this.updateBitmap();
};

Sprite_Gauge.prototype.update = function() {
    Sprite.prototype.update.call(this);
    this.updateBitmap();
};

Sprite_Gauge.prototype.updateBitmap = function() {
    const value = this.currentValue();
    const maxValue = this.currentMaxValue();
    if (value !== this._targetValue || maxValue !== this._targetMaxValue) {
        this.updateTargetValue(value, maxValue);
    }
    this.updateGaugeAnimation();
    this.updateFlashing();
};

Sprite_Gauge.prototype.updateTargetValue = function(value, maxValue) {
    this._targetValue = value;
    this._targetMaxValue = maxValue;
    if (isNaN(this._value)) {
        this._value = value;
        this._maxValue = maxValue;
        this.redraw();
    } else {
        this._duration = this.smoothness();
    }
};

Sprite_Gauge.prototype.smoothness = function() {
    return this._statusType === "time" ? 5 : 20;
};

Sprite_Gauge.prototype.updateGaugeAnimation = function() {
    if (this._duration > 0) {
        const d = this._duration;
        this._value = (this._value * (d - 1) + this._targetValue) / d;
        this._maxValue = (this._maxValue * (d - 1) + this._targetMaxValue) / d;
        this._duration--;
        this.redraw();
    }
};

Sprite_Gauge.prototype.updateFlashing = function() {
    if (this._statusType === "time") {
        this._flashingCount++;
        if (this._battler.isInputting()) {
            if (this._flashingCount % 30 < 15) {
                this.setBlendColor(this.flashingColor1());
            } else {
                this.setBlendColor(this.flashingColor2());
            }
        } else {
            this.setBlendColor([0, 0, 0, 0]);
        }
    }
};

Sprite_Gauge.prototype.flashingColor1 = function() {
    return [255, 255, 255, 64];
};

Sprite_Gauge.prototype.flashingColor2 = function() {
    return [0, 0, 255, 48];
};

Sprite_Gauge.prototype.isValid = function() {
    if (this._battler) {
        if (this._statusType === "tp" && !this._battler.isPreserveTp()) {
            return $gameParty.inBattle();
        } else {
            return true;
        }
    }
    return false;
};

Sprite_Gauge.prototype.currentValue = function() {
    if (this._battler) {
        switch (this._statusType) {
            case "hp":
                return this._battler.hp;
            case "mp":
                return this._battler.mp;
            case "tp":
                return this._battler.tp;
            case "time":
                return this._battler.tpbChargeTime();
        }
    }
    return NaN;
};

Sprite_Gauge.prototype.currentMaxValue = function() {
    if (this._battler) {
        switch (this._statusType) {
            case "hp":
                return this._battler.mhp;
            case "mp":
                return this._battler.mmp;
            case "tp":
                return this._battler.maxTp();
            case "time":
                return 1;
        }
    }
    return NaN;
};

Sprite_Gauge.prototype.label = function() {
    switch (this._statusType) {
        case "hp":
            return TextManager.hpA;
        case "mp":
            return TextManager.mpA;
        case "tp":
            return TextManager.tpA;
        default:
            return "";
    }
};

Sprite_Gauge.prototype.gaugeBackColor = function() {
    return ColorManager.gaugeBackColor();
};

Sprite_Gauge.prototype.gaugeColor1 = function() {
    switch (this._statusType) {
        case "hp":
            return ColorManager.hpGaugeColor1();
        case "mp":
            return ColorManager.mpGaugeColor1();
        case "tp":
            return ColorManager.tpGaugeColor1();
        case "time":
            return ColorManager.ctGaugeColor1();
        default:
            return ColorManager.normalColor();
    }
};

Sprite_Gauge.prototype.gaugeColor2 = function() {
    switch (this._statusType) {
        case "hp":
            return ColorManager.hpGaugeColor2();
        case "mp":
            return ColorManager.mpGaugeColor2();
        case "tp":
            return ColorManager.tpGaugeColor2();
        case "time":
            return ColorManager.ctGaugeColor2();
        default:
            return ColorManager.normalColor();
    }
};

Sprite_Gauge.prototype.labelColor = function() {
    return ColorManager.systemColor();
};

Sprite_Gauge.prototype.labelOutlineColor = function() {
    return ColorManager.outlineColor();
};

Sprite_Gauge.prototype.labelOutlineWidth = function() {
    return 3;
};

Sprite_Gauge.prototype.valueColor = function() {
    switch (this._statusType) {
        case "hp":
            return ColorManager.hpColor(this._battler);
        case "mp":
            return ColorManager.mpColor(this._battler);
        case "tp":
            return ColorManager.tpColor(this._battler);
        default:
            return ColorManager.normalColor();
    }
};

Sprite_Gauge.prototype.valueOutlineColor = function() {
    return "rgba(0, 0, 0, 1)";
};

Sprite_Gauge.prototype.valueOutlineWidth = function() {
    return 2;
};

Sprite_Gauge.prototype.redraw = function() {
    this.bitmap.clear();
    const currentValue = this.currentValue();
    if (!isNaN(currentValue)) {
        this.drawGauge();
        if (this._statusType !== "time") {
            this.drawLabel();
            if (this.isValid()) {
                this.drawValue();
            }
        }
    }
};

Sprite_Gauge.prototype.drawGauge = function() {
    const gaugeX = this.gaugeX();
    const gaugeY = this.textHeight() - this.gaugeHeight();
    const gaugewidth = this.bitmapWidth() - gaugeX;
    const gaugeHeight = this.gaugeHeight();
    this.drawGaugeRect(gaugeX, gaugeY, gaugewidth, gaugeHeight);
};

Sprite_Gauge.prototype.drawGaugeRect = function(x, y, width, height) {
    const rate = this.gaugeRate();
    const fillW = Math.floor((width - 2) * rate);
    const fillH = height - 2;
    const color0 = this.gaugeBackColor();
    const color1 = this.gaugeColor1();
    const color2 = this.gaugeColor2();
    this.bitmap.fillRect(x, y, width, height, color0);
    this.bitmap.gradientFillRect(x + 1, y + 1, fillW, fillH, color1, color2);
};

Sprite_Gauge.prototype.gaugeRate = function() {
    if (this.isValid()) {
        const value = this._value;
        const maxValue = this._maxValue;
        return maxValue > 0 ? value / maxValue : 0;
    } else {
        return 0;
    }
};

Sprite_Gauge.prototype.drawLabel = function() {
    const label = this.label();
    const x = this.labelOutlineWidth() / 2;
    const y = this.labelY();
    const width = this.bitmapWidth();
    const height = this.textHeight();
    this.setupLabelFont();
    this.bitmap.paintOpacity = this.labelOpacity();
    this.bitmap.drawText(label, x, y, width, height, "left");
    this.bitmap.paintOpacity = 255;
};

Sprite_Gauge.prototype.setupLabelFont = function() {
    this.bitmap.fontFace = this.labelFontFace();
    this.bitmap.fontSize = this.labelFontSize();
    this.bitmap.textColor = this.labelColor();
    this.bitmap.outlineColor = this.labelOutlineColor();
    this.bitmap.outlineWidth = this.labelOutlineWidth();
};

Sprite_Gauge.prototype.measureLabelWidth = function() {
    this.setupLabelFont();
    const labels = [TextManager.hpA, TextManager.mpA, TextManager.tpA];
    const widths = labels.map(str => this.bitmap.measureTextWidth(str));
    return Math.ceil(Math.max(...widths));
};

Sprite_Gauge.prototype.labelOpacity = function() {
    return this.isValid() ? 255 : 160;
};

Sprite_Gauge.prototype.drawValue = function() {
    const currentValue = this.currentValue();
    const width = this.bitmapWidth();
    const height = this.textHeight();
    this.setupValueFont();
    this.bitmap.drawText(currentValue, 0, 0, width, height, "right");
};

Sprite_Gauge.prototype.setupValueFont = function() {
    this.bitmap.fontFace = this.valueFontFace();
    this.bitmap.fontSize = this.valueFontSize();
    this.bitmap.textColor = this.valueColor();
    this.bitmap.outlineColor = this.valueOutlineColor();
    this.bitmap.outlineWidth = this.valueOutlineWidth();
};
var draws = 0, reads = 0;
const Utils = { RPGMAKER_NAME: 'MZ' }, Graphics = { frameCount: 0 };
const TextManager = { hpA: 'HP', mpA: 'MP', tpA: 'TP' };
const $gameSystem = { size: 26, mainFontFace: () => 'main', numberFontFace: () => 'num', mainFontSize() { return this.size; } };
const $gameParty = { fight: true, inBattle() { return this.fight; } };
function skin(n) { const b = new Bitmap(192, 192); b.context = { getImageData(x, y) { reads++; return { data: [x + n & 255, y & 255, n & 255, 255] }; } }; return b; }
ColorManager._windowskin = skin(1);
const old = { textHeight: 0 };
`;
function world(fast, before) {
    const c = vm.createContext({ console: { log() {} } });
    vm.runInContext('var window = globalThis; String.prototype.padZero = function(n) { return this.padStart(n, "0"); };' + stock + (before || '') +
        (fast ? '(function() {' + srcLet + stockPixel + file.slice(from, to) + '})();' : '') + String.raw`
        const who = { hp: 90, mhp: 100, mp: 40, mmp: 50, tp: 0, ct: 0, maxTp: () => 100, tpbChargeTime() { return this.ct; }, isPreserveTp: () => false, isInputting: () => false };
        let g = [];
        function step(e) {
            Graphics.frameCount += e.frames;
            Object.assign(who, e.who); TextManager.hpA = e.hpA; $gameSystem.size = e.size; $gameParty.fight = e.fight;
            if (e.skin) ColorManager._windowskin = skin(e.skin);
            if (e.paint) { ColorManager._windowskin.context = skin(e.paint).context; ColorManager._windowskin._baseTexture.dirtyId++; }
            if (e.fresh) g = ['hp', 'mp', 'tp', 'time'].map(t => new Sprite_Gauge(who, t));
            if (e.scribble) g[e.scribble - 1].bitmap.mark('x');
            if (e.redraw) g[e.redraw - 1].redraw();
            g.forEach(x => x.updateBitmap());
            return g.map(x => x.bitmap.ops).join('#') + [0, 5, 17, 31, 32, -1].map(n => ColorManager.textColor(n)).join();
        }`, c);
    return c;
}
let seed = 5;
const rnd = n => (seed = (seed * 1103515245 + 12345) & 0x7fffffff) % n;
function play(before) {
    const a = world(false, before), b = world(true, before), e = { who: { ct: 0 }, hpA: 'HP', size: 26, fight: true };
    for (let i = 0; i < 6000; i++) {
        e.frames = rnd(40) ? 1 : rnd(4);
        e.skin = e.paint = e.scribble = e.redraw = 0; e.fresh = i === 0 || rnd(500) === 0;
        e.who.ct = rnd(200) ? Math.min(1, e.who.ct + 0.004) : 0;
        const k = rnd(300);
        if (k < 6) e.who.hp = rnd(101);
        if (k === 7) e.who.mp = rnd(51);
        if (k === 8) e.who.tp = rnd(101);
        if (k === 9) e.who.mhp = 100 + rnd(50);
        if (k === 10) e.skin = 1 + rnd(200);
        if (k === 11) e.paint = 1 + rnd(200);
        if (k === 12) e.scribble = 1 + rnd(4);
        if (k === 13) e.hpA = ['HP', 'LP', 'Health'][rnd(3)];
        if (k === 14) e.size = 24 + rnd(4);
        if (k === 15) e.fight = !e.fight;
        if (k === 16) e.redraw = 1 + rnd(4);
        a.e = b.e = e;
        assert.equal(vm.runInContext('step(e)', b), vm.runInContext('step(e)', a), 'frame ' + i);
    }
    return ['draws', 'reads'].map(k => [b[k], a[k]]);
}
const [draws, reads] = play();
assert(draws[0] * 2 < draws[1], 'gauge drawing ' + draws);
// Two of the asked colours lie outside the palette and are always read.
assert(reads[0] - 12000 < 200, 'colour reads ' + reads);
// A plugin's own bar: drawn as the plugin wants.
const own = play('Sprite_Gauge.prototype.drawGaugeRect = function(x, y, w, h) { this.bitmap.fillRect(x, y, w, h, Graphics.frameCount); };')[0];
assert.equal(own[0], own[1]);
console.log('MZ gauges: ' + draws.join(' of ') + ' drawing calls, ' + reads.join(' of ') + ' colour reads');
