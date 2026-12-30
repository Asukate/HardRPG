// An autoplay film starts one game frame after it has loaded, not inside the load
// events: the game's frames stop while a film plays, and MoviePicture (Demons Roots)
// dropped its picture and then played it when the film had ended before that frame.
'use strict';
const fs = require('fs'), path = require('path'), vm = require('vm'), assert = require('assert');
const text = fs.readFileSync(path.join(__dirname, '../src/polyfills.js'), 'utf8');
const from = text.indexOf('// YSP_VideoPlayer (Felvidek)'), to = text.indexOf('// ---- CanvasRenderingContext2D.createImageData');
assert(from > 0 && to > from);

let queue, plays;
function world() {
    queue = []; plays = 0;
    const doc = { createElement() {
        return { paused: true, ended: false, readyState: 0, load() {},
                 play() { plays++; this.paused = false; }, pause() { this.paused = true; } };
    } };
    const G = { document: doc, console, Promise, requestAnimationFrame(f) { queue.push(f); return queue.length; } };
    G.globalThis = G;
    vm.runInNewContext(text.slice(from, to), G);
    return doc.createElement('video');
}
// One frame: a film that plays holds the frames back until it has ended.
function frame(el) {
    if (!el.paused) { el.paused = true; el.ended = true; if (el.onended) el.onended(); }
    const now = queue; queue = []; now.forEach(f => f());
}
const loaded = el => { el.readyState = 4; el.onloadeddata(); };

{   // MoviePicture's order: the picture starts its film itself in the first frame.
    const el = world(); el.src = 'op.webm'; el.autoplay = true;
    let state = '', picture = el, errors = 0;
    el.addEventListener('canplaythrough', () => { state = 'prepared'; });
    const game = () => {
        if (el.ended) picture = null;
        if (state === 'prepared') { if (picture) { state = ''; picture.play(); } else errors++; }
        G_raf(game);
    };
    const G_raf = f => queue.push(f);
    G_raf(game);
    loaded(el);
    assert.strictEqual(plays, 0, 'does not start inside the load events');
    for (let i = 0; i < 6; i++) frame(el);
    assert.strictEqual(errors, 0); assert.strictEqual(plays, 1); assert.strictEqual(picture, null);
}
{   // Nobody calls play(): the film starts by itself.
    const el = world(); el.src = 'a.webm'; el.autoplay = true; loaded(el);
    frame(el); frame(el); assert.strictEqual(plays, 1);
    frame(el); frame(el); assert.strictEqual(plays, 1, 'once');
}
{   // autoplay set after loading; cleared again before the start.
    let el = world(); el.src = 'a.webm'; loaded(el); el.autoplay = true;
    frame(el); frame(el); assert.strictEqual(plays, 1);
    el = world(); el.src = 'a.webm'; loaded(el); el.autoplay = true; el.autoplay = false;
    frame(el); frame(el); assert.strictEqual(plays, 0);
}
{   // No autoplay: stays still.
    const el = world(); el.src = 'a.webm'; loaded(el);
    frame(el); frame(el); assert.strictEqual(plays, 0);
}
{   // Pixi's video texture calls play() inside the events: still one frame first.
    const el = world(); el.src = 'op.webm'; el.autoplay = true;
    el.addEventListener('canplaythrough', () => { el.play(); });
    loaded(el);
    assert.strictEqual(plays, 0, 'play() inside the events waits');
    frame(el); frame(el); assert.strictEqual(plays, 1);
    frame(el); frame(el); assert.strictEqual(plays, 1);
}
{   // Paused before it started: stays still. Without autoplay, play() is at once.
    let el = world(); el.src = 'a.webm'; el.autoplay = true; loaded(el); el.pause();
    frame(el); frame(el); assert.strictEqual(plays, 0);
    el = world(); el.src = 'a.webm'; el.addEventListener('loadeddata', () => { el.play(); }); loaded(el);
    assert.strictEqual(plays, 1);
}
console.log('ok');
