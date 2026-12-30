// node tests/test_se_cache_listener.js
// A sound effect served from the cache in mv_logic_fast.js must still reach a
// load listener added after `new WebAudio(url)`, as a browser's load does
// (#119: a preloader that waits for every listener never finished).
'use strict';
const fs = require('fs'), vm = require('vm'), assert = require('assert');
const src = fs.readFileSync(__dirname + '/../src/mv_logic_fast.js', 'utf8');
const from = src.indexOf('// --- MV WebAudio SE URL cache'), to = src.indexOf('// --- Fast MV Sprite_Animation', from);
assert(from >= 0 && to > from);

// The parts of MV 1.6's WebAudio the cache touches.
function WebAudio(url) { this.clear(); this._url = url; this._load(url); }
WebAudio.loads = 0;
WebAudio.prototype.clear = function () { this._buffer = null; this._loadListeners = []; this._totalTime = 0; };
WebAudio.prototype.isReady = function () { return !!this._buffer; };
WebAudio.prototype.addLoadListener = function (f) { this._loadListeners.push(f); };
WebAudio.prototype._load = function () {
    WebAudio.loads++;
    setImmediate(() => { this._buffer = {}; this._totalTime = 1; this._sampleRate = 48000; this._onLoad(); });
};
WebAudio.prototype._onLoad = function () { while (this._loadListeners.length) this._loadListeners.shift()(); };
vm.runInNewContext('(function(){' + src.slice(from, to) + '})()', { WebAudio, console, Map, Promise });

const tick = () => new Promise(r => setTimeout(r, 5));
(async () => {
    const url = 'audio/se/Cursor.ogg';
    const load = () => { const b = new WebAudio(url); b.calls = 0; b.addLoadListener(() => b.calls++); return b; };
    const first = load();
    await tick();
    assert.strictEqual(first.calls, 1);

    const cached = load();
    assert(cached.isReady(), 'a cached sound can play at once');
    assert.strictEqual(cached.calls, 0);
    await tick();
    assert.strictEqual(WebAudio.loads, 1, 'served from the cache');
    assert.strictEqual(cached.calls, 1, 'listener added after the constructor is called once');

    const cleared = load();
    cleared.clear();
    await tick();
    assert.strictEqual(cleared.calls, 0, 'a cleared buffer reports nothing');
    console.log('ok');
})().catch(e => { console.error(e); process.exit(1); });
