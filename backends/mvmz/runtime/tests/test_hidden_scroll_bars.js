// Scroll bars of VisuMZ windows: leaving out bars that are not shown must never change what is shown.
const fs = require('fs'), path = require('path'), assert = require('assert');
const src = fs.readFileSync(path.join(__dirname, '../src/mv_logic_fast.js'), 'utf8');
const from = src.indexOf('        WSP.updateScrollBars = function () {');
const to = src.indexOf('        WSP.update = function () {', from);
assert(from > 0 && to > from);
function build(off) {
    const WSP = {}, on = [], window = { __hrpgNoScrollBarSkip: off };
    const Window_Scrollable = { SCROLLBAR: { thickness: 2, offset: 2 } };
    new Function('WSP', 'window', 'on', 'Window_Scrollable', src.slice(from, to))(WSP, window, on, Window_Scrollable);
    assert.strictEqual(on.includes('hiddenBars'), !off);
    return WSP;
}
let seed = 7;
const rnd = n => (seed = (seed * 1103515245 + 12345) & 0x7fffffff) % n;
function win(proto) {
    const bar = () => ({ visible: true, transform: {}, x: 0, y: 0, art: 'none' });
    const w = Object.create(proto);
    return Object.assign(w, { open: false, enabled: true, padding: 12, innerWidth: 200, innerHeight: 90, sx: 0, max: 0, painted: 0,
        _scrollBarHorz: bar(), _scrollBarVert: bar(), _lastScrollBarValues: { horz: -1, vert: -1, maxHorz: -1, maxVert: -1 },
        isOpen() { return this.open; }, isScrollBarVisible() { return this.enabled; },
        scrollbar(h) { return h ? 0 : this.sx; }, maxScrollbar(h) { return h ? 0 : this.max; },
        refreshScrollBarBitmap(h, a, b) { this.painted++; (h ? this._scrollBarHorz : this._scrollBarVert).art = a + '/' + b; } });
}
const seen = w => [w._scrollBarHorz, w._scrollBarVert].map(b => b.visible ? [b.x, b.y, b.art].join() : 'hidden').join('|');
const a = win(build(false)), b = win(build(true));
for (let i = 0; i < 50000; i++) {
    const k = rnd(9), v = rnd(300);
    for (const w of [a, b]) {
        if (k === 0) w.open = !w.open; else if (k === 1) w.sx = v; else if (k === 2) w.max = v;
        else if (k === 3 && v < 20) w.enabled = !w.enabled; else if (k === 4) w.innerHeight = v; else if (k === 5) w.innerWidth = v;
        w.updateScrollBars();
    }
    assert.strictEqual(seen(a), seen(b), 'step ' + i);
}
assert(a.painted < b.painted);
// Another plugin's own version of a part keeps being called.
const p = build(false), w = win(p); let calls = 0;
const own = p.checkScrollBarBitmap; p.checkScrollBarBitmap = function (h) { calls++; own.call(this, h); };
w.updateScrollBars(); assert.strictEqual(calls, 2);
console.log('hidden scroll bars: all checks passed (' + a.painted + ' instead of ' + b.painted + ' repaints)');
