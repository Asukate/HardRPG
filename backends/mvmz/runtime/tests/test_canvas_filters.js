// Canvas versions of Pixi filters (src/canvas_filters.js), on recorded draws.
const assert = require('node:assert/strict'), fs = require('node:fs'), vm = require('node:vm');
const code = fs.readFileSync(__dirname + '/../src/canvas_filters.js', 'utf8');

let alphas = [];   // globalAlpha of every drawImage
function context(canvas, log) {
    const stack = [];
    return {
        canvas, globalAlpha: 1, globalCompositeOperation: 'source-over', fillStyle: '#000000',
        save() { stack.push([this.globalAlpha, this.globalCompositeOperation]); },
        restore() { [this.globalAlpha, this.globalCompositeOperation] = stack.pop(); },
        setTransform() {}, beginPath() {}, rect() {}, clip() {}, putImageData(d) { canvas.data = d.data.slice(); },
        clearRect(...a) { log.push(['clear', canvas.name, ...a]); },
        fillRect(...a) { log.push(['fill', canvas.name, this.globalCompositeOperation, +this.globalAlpha.toFixed(3), ...a]); },
        drawImage(src, ...a) { alphas.push(+this.globalAlpha.toFixed(3)); log.push(['draw', canvas.name, src.name, this.globalCompositeOperation, ...a]); },
        createImageData: (w, h) => ({ data: new Uint8ClampedArray(w * h * 4) }),
        __hrpgTintBlit(src, ...a) { log.push(['tint', canvas.name, src.name, ...a]); },
        __hrpgMatrixBlit(src, ...a) { log.push(['matrix', canvas.name, src.name, this.globalCompositeOperation, ...a]); },
        __hrpgDrawTriangles(src, v, n) {
            assert.equal(v.length, n * 4);
            assert(v.every(Number.isFinite));
            log.push(['mesh', canvas.name, src.name, this.globalCompositeOperation, +this.globalAlpha.toFixed(3), v]);
        },
    };
}
// pixi4: the list is behind an accessor in _filters; Pixi 5 has a plain field.
function world(pixi4) {
    const log = [], said = [];
    let made = 0;
    const canvas = name => {
        const c = { name, width: 1, height: 1 };
        const x = context(c, log);
        c.getContext = () => x;
        return c;
    };
    class DisplayObject { constructor() { this[pixi4 ? '_filters' : 'filters'] = null; } }
    if (pixi4) Object.defineProperty(DisplayObject.prototype, 'filters', {
        configurable: true, get() { return this._filters && this._filters.slice(); },
        set(v) { this._filters = v && v.slice(); } });
    class Container extends DisplayObject {
        constructor() {
            super();
            Object.assign(this, { visible: true, renderable: true, worldAlpha: 1, children: [] });
        }
        getBounds() { return { x: 10, y: 20, width: 100, height: 50 }; }
        renderCanvas(r) { log.push(['self', r.context.canvas.name]); }
    }
    class Spriteset_Base extends Container {}
    const sandbox = {
        PIXI: { DisplayObject, Container }, Spriteset_Base, console: { log(m) { said.push(m); } },
        document: { createElement: () => canvas('c' + ++made) },
    };
    sandbox.window = sandbox;
    vm.runInNewContext(code, sandbox);
    const view = canvas('view');
    view.width = 816; view.height = 624;
    const renderer = { view, context: view.getContext(), blendModes: ['source-over', 'lighter'] };
    return { log, said, Container, Spriteset_Base, renderer, take: () => log.splice(0) };
}
const colorFilter = (tone, blend, brightness) => ({
    enabled: true, setColorTone() {},
    uniforms: { hue: 0, colorTone: tone, blendColor: blend, brightness } });

for (const pixi4 of [true, false]) {
    const w = world(pixi4), none = [0, 0, 0, 0];

    // No filters: the object keeps its class's own renderCanvas.
    const plain = new w.Container();
    assert(!plain.hasOwnProperty('renderCanvas'));

    // A map's tint is applied in place on the screen; a fade darkens it.
    const map = new w.Spriteset_Base();
    map.filters = [colorFilter([34, -34, 0, 68], none, 255)];
    map.renderCanvas(w.renderer);
    assert.deepEqual(w.take(), [['self', 'view'],
        ['tint', 'view', 'view', 0, 0, 816, 624, 0, 0, 0, 0, 34, -34, 0, 68]]);
    map.filters = [colorFilter(none, none, 51)];
    map.renderCanvas(w.renderer);
    assert.deepEqual(w.take(), [['self', 'view'], ['fill', 'view', 'source-atop', 0.8, 0, 0, 816, 624]]);
    // Neutral: nothing but the map.
    map.filters = [colorFilter(none, none, 255)];
    map.renderCanvas(w.renderer);
    assert.deepEqual(w.take(), [['self', 'view']]);

    // Filters kept on at strength 0 (OMORI) cost nothing; turned up they draw.
    const still = { enabled: true, blurXFilter: { blur: 0, passes: 4 }, blurYFilter: { blur: 0, passes: 4 } };
    const bloom = { enabled: true, _extractFilter: {}, _blurFilter: { _kernels: [4, 3, 2, 1, 0] },
                    threshold: 0.5, brightness: 1, bloomScale: 0 };
    map.filters = [still, bloom, { enabled: true, noise: 0 },
                   { enabled: true, red: [0, 0], green: { x: 0, y: 0 }, blue: [0, 0] }];
    map.renderCanvas(w.renderer);
    assert.deepEqual(w.take(), [['self', 'view']]);
    bloom.bloomScale = 0.5;
    map.renderCanvas(w.renderer);
    assert.deepEqual(w.take().at(-1).slice(0, 4), ['draw', 'view', 'c1', 'lighter']);
    bloom.bloomScale = 0; bloom.brightness = 0.5;
    map.renderCanvas(w.renderer);
    assert.deepEqual(w.take(), [['self', 'view'], ['fill', 'view', 'source-atop', 0.5, 0, 0, 816, 624]]);
    still.blurXFilter.blur = 8;
    map.renderCanvas(w.renderer);
    assert(w.take().some(c => c[0] === 'draw' && c[1] === 'view'));
    // A weak blur takes less than a third of each neighbour, a strong one a third.
    const shares = list => list.length >= 6 && [...new Set(list)].filter(a => a < 1).sort();
    map.filters = [{ enabled: true, blurXFilter: { blur: 0.5, passes: 1 }, blurYFilter: { blur: 0.5, passes: 1 } }];
    alphas = []; map.renderCanvas(w.renderer); w.take();
    assert.deepEqual(shares(alphas), [0.263, 0.358]);      // 0.358 of the first is 0.263 of the whole
    map.filters[0].blurXFilter.blur = map.filters[0].blurYFilter.blur = 8;
    map.filters = map.filters;
    alphas = []; map.renderCanvas(w.renderer); w.take();
    assert.deepEqual(shares(alphas), [0.333, 0.5]);

    // Anything else is drawn apart, inside its bounds, and laid over the screen.
    const sprite = new w.Container();
    sprite.filters = [colorFilter(none, [255, 0, 0, 128], 255)];
    sprite.renderCanvas(w.renderer);
    let calls = w.take();
    assert.equal(calls[1][0], 'self');
    assert.notEqual(calls[1][1], 'view');
    assert.equal(calls[2][0], 'tint');
    assert.deepEqual(calls.at(-1), ['draw', 'view', calls[1][1], 'source-over', 10, 20, 100, 50, 10, 20, 100, 50]);
    assert.equal(w.renderer.context.canvas.name, 'view');

    // A glitch without slices keeps the picture, with slices it moves them.
    const glitch = { enabled: true, _sizes: [], _offsets: [], _slices: 0, offset: 100, fillMode: 0,
                     red: [0, 0], green: [0, 0], blue: [0, 0] };
    sprite.filters = [glitch];
    sprite.renderCanvas(w.renderer);
    assert.deepEqual(w.take().map(c => c[0]), ['clear', 'self', 'draw']);
    Object.assign(glitch, { _slices: 2, _sizes: [0.5, 0.5], _offsets: [0.1, 0] });
    sprite.renderCanvas(w.renderer);
    calls = w.take().filter(c => c[0] === 'draw').slice(1, 3);
    assert.deepEqual(calls.map(c => c.slice(-4)), [[0, 20, 100, 25], [10, 45, 100, 25]]);

    // Plugins that write _filters (Olivia Horror Effects) are seen too.
    if (pixi4) {
        const o = new w.Container();
        o._filters = o._filters || [];
        o._filters.push(glitch);
        assert(o.hasOwnProperty('renderCanvas'));
        o._filters = null;
        assert(!o.hasOwnProperty('renderCanvas'));
    }

    // Unknown filters leave the object as it is, and are named once.
    for (let i = 0; i < 3; i++) {
        sprite.filters = [{ enabled: true, uniforms: { uSampler: 0, glare: 1 } }];
        sprite.renderCanvas(w.renderer);
        assert.deepEqual(w.take(), [['self', 'view']]);
    }
    assert.deepEqual(w.said.filter(m => /not drawn/.test(m)), ['[filters] not drawn here: a filter with glare']);

    // Colours of the whole map: drawn apart, recoloured on the way to the screen.
    const adjust = (saturation, contrast) => ({ enabled: true, gamma: 1, saturation, contrast, brightness: 1, red: 1, green: 1, blue: 1, alpha: 1 });
    map.filters = [adjust(1.2, 1), adjust(1, 1.1)];
    map.renderCanvas(w.renderer);
    let c = w.take().filter(c => c[0] !== 'clear');
    assert.deepEqual(c.map(x => x[0]), ['self', 'matrix']);
    assert.notEqual(c[0][1], 'view');
    assert.deepEqual(c[1].slice(1, 12), ['view', c[0][1], 'source-over', 0, 0, 816, 624, 0, 0, 816, 624]);
    const m = c[1][12];
    assert.equal(m.length, 13);
    // White stays white (before the contrast), grey 0.5 stays grey.
    assert(Math.abs((m[0] + m[1] + m[2]) * 0.5 + m[3] - 0.5) < 1e-6);
    assert(Math.abs(m[0] - 1.1 * (1.2 - 0.2 * 0.2125)) < 1e-6);
    // On a part of the picture: the same single draw instead of the plain one.
    sprite.filters = [adjust(1.2, 1)];
    sprite.renderCanvas(w.renderer);
    c = w.take();
    assert.deepEqual(c.map(x => x[0]), ['clear', 'self', 'matrix']);
    assert.deepEqual(c[2].slice(3, 12), ['source-over', 10, 20, 100, 50, 10, 20, 100, 50]);

    // Bending and blurring filters at rest cost nothing; working, they draw on the screen.
    const at = { x: 400, y: 300 };
    const still2 = [
        { enabled: true, gain: 0.5, lacunarity: 2.5, strength: 0, time: 0 },
        { enabled: true, innerRadius: 100, radius: -1, strength: 0, center: at },
        { enabled: true, velocity: { x: 0, y: 0 }, kernelSize: 9 },
        { enabled: true, offset: at, radius: 200, angle: 0, uniforms: { angle: 0 } },
        { enabled: true, amplitude: 0, wavelength: 160, speed: 500, brightness: 1, radius: -1, time: 0, center: at },
        { enabled: true, size: 1, uniforms: { size: [1, 1] } },
    ];
    const work = [{ strength: 0.5 }, { strength: 0.3 }, { velocity: { x: 3, y: 3 } }, { angle: 3 }, { amplitude: 30, time: 0.4 }, { size: 8 }];
    map.filters = still2;
    map.renderCanvas(w.renderer);
    assert.deepEqual(w.take(), [['self', 'view']]);
    still2.forEach((f, i) => {
        Object.assign(f, work[i]);
        map.filters = [f];
        map.renderCanvas(w.renderer);
        assert(w.take().some(c => (c[0] === 'mesh' || c[0] === 'draw') && c[1] === 'view'), 'filter ' + i);
    });
    // Split colours: one draw each, and no empty column at the border.
    map.filters = [{ enabled: true, red: [0, -0.7], green: [-0.7, 0.7], blue: [0.7, 0.7] }];
    map.renderCanvas(w.renderer);
    c = w.take().filter(x => x[0] === 'matrix');
    for (let k = 0; k < 3; k++) {
        const one = c.filter(x => x[12][k * 5] === 1);
        assert.equal(one.reduce((n, x) => n + x[10] * x[11], 0), 816 * 624);
        assert(one.every(x => x[4] >= 0 && x[5] >= 0 && x[4] + x[6] <= 816 && x[5] + x[7] <= 624));
    }
    assert.equal(c.filter(x => x[10] * x[11] > 5000).length, 3);
    // Rays: one draw that adds light, nothing read from the screen.
    map.filters = [still2[0]];
    map.renderCanvas(w.renderer);
    c = w.take();
    assert.deepEqual(c.map(x => x.slice(0, 2).concat(x[3])), [['self', 'view', undefined], ['mesh', 'view', 'lighter']]);
    // A strip is kept until the light has moved.
    map.renderCanvas(w.renderer);
    assert.equal(w.take()[1][2], c[1][2]);
    still2[0].time = 40;
    map.renderCanvas(w.renderer);
    assert.notEqual(w.take()[1][2], c[1][2]);

    // A failing draw gives the screen back to the renderer.
    sprite.filters = [colorFilter([9, 0, 0, 0], none, 255)];
    Object.getPrototypeOf(sprite).renderCanvas = () => { throw new Error('draw'); };
    assert.throws(() => sprite.renderCanvas(w.renderer), /draw/);
    assert.equal(w.renderer.context.canvas.name, 'view');
    sprite.filters = null;
    assert(!sprite.hasOwnProperty('renderCanvas'));
}

// AdjustmentFilter and OldFilmFilter on canvases of one opaque colour, against
// the shaders' formulas.
{
    const cut = v => Math.max(0, Math.min(1, v));
    const canvas = rgb => {
        const c = { width: 1, height: 1, rgb }, x = {
            canvas: c, globalAlpha: 1, globalCompositeOperation: 'source-over', fillStyle: '#000000',
            save() {}, restore() {}, setTransform() {}, beginPath() {}, rect() {}, clip() {}, clearRect() {},
            createImageData: (w, h) => ({ data: new Uint8ClampedArray(w * h * 4) }), putImageData() {},
            blend(from) {
                const a = this.globalAlpha, op = this.globalCompositeOperation;
                assert(['source-over', 'source-atop', 'lighter', 'multiply', 'difference', '__hrpg-subtract'].includes(op), op);
                c.rgb = c.rgb.map((d, i) => op === 'lighter' ? cut(d + a * from[i]) : op === '__hrpg-subtract' ? cut(d - a * from[i]) :
                    d + a * ((op === 'multiply' ? d * from[i] : op === 'difference' ? Math.abs(d - from[i]) : from[i]) - d));
            },
            fillRect() {
                const f = this.fillStyle, op = this.globalCompositeOperation;
                assert(op !== 'multiply', 'the Vita does not queue it');
                this.blend(f[0] === '#' ? [1, 3, 5].map(i => parseInt(f.substr(i, 2), 16) / 255) : f.match(/\d+/g).map(v => v / 255));
            },
            drawImage(src) {
                assert(!['difference', '__hrpg-subtract'].includes(this.globalCompositeOperation), 'the Vita does not queue it');
                this.blend(src.rgb);
            },
            __hrpgMatrixBlit(src, sx, sy, sw, sh, dx, dy, dw, dh, m) {
                assert.equal(this.globalCompositeOperation, 'source-over');
                assert.equal(m[12], 1);
                c.rgb = [0, 4, 8].map(i => cut(src.rgb[0] * m[i] + src.rgb[1] * m[i + 1] + src.rgb[2] * m[i + 2] + m[i + 3]));
            },
            __hrpgTintBlit(src, sx, sy, w, h, br, bg, bb, ba, r, g, b, grey) {
                const l = src.rgb[0] * 0.299 + src.rgb[1] * 0.587 + src.rgb[2] * 0.114;
                c.rgb = src.rgb.map(v => v + (l - v) * grey / 255);
            },
        };
        c.getContext = () => x;
        return c;
    };
    class DisplayObject {}
    class Container extends DisplayObject { renderCanvas(r) { r.context.canvas.rgb = this.rgb; } }
    class Spriteset_Base extends Container {}
    const sandbox = { PIXI: { DisplayObject, Container }, Spriteset_Base, console: { log() {} },
                      document: { createElement: () => canvas([0, 0, 0]) } };
    sandbox.window = sandbox;
    vm.runInNewContext(code, sandbox);
    const show = (rgb, filter) => {
        const view = canvas(rgb), map = new Spriteset_Base();
        view.width = 816; view.height = 624;
        Object.assign(map, { visible: true, renderable: true, worldAlpha: 1, rgb });
        map.filters = [filter];
        map.renderCanvas({ view, context: view.getContext(), blendModes: ['source-over'] });
        return view.rgb;
    };
    const near = (a, b, what) => a.forEach((v, i) => assert(Math.abs(v - b[i]) < 0.02, what + ' ' + a + ' / ' + b));
    const colours = [[0.8, 0.4, 0.1], [0.2, 0.3, 0.7], [1, 1, 1], [0, 0, 0], [0.5, 0.5, 0.5]];
    for (const c of colours) {
        const l = c[0] * 0.299 + c[1] * 0.587 + c[2] * 0.114, grey = c[0] * 0.2125 + c[1] * 0.7154 + c[2] * 0.0721;
        for (const [sat, con, bri, red] of [[1.8, 1, 1, 1], [1, 1.8, 1, 1.8], [0.8, 0.7, 1.05, 1], [1.4, 1.5, 0.5, 1], [1, 1, 0.5, 1.5]])
            near(show(c, { gamma: 1, saturation: sat, contrast: con, brightness: bri, red, green: 1, blue: 1, alpha: 1 }),
                c.map((v, i) => cut(((grey + (v - grey) * sat - 0.5) * con + 0.5) * bri * (i ? 1 : red))), 'adjust');
        const film = { sepia: 0.4, noise: 0, noiseSize: 1, scratch: 0.7, scratchDensity: 0, scratchWidth: 1, seed: 0,
                       vignetting: 0, vignettingAlpha: 1, vignettingBlur: 0.3 };
        const brown = [112, 66, 20].map(v => v / 255).map(b => l + 0.4 * ((l <= 0.5 ? 2 * b * l : 1 - 2 * (1 - l) * (1 - b)) - l));
        near(show(c, film), brown, 'film');
        // The plugin's seed starts at 0: the noise is then the same everywhere.
        near(show(c, { ...film, noise: 0.4 }), brown.map(v => cut(v - 0.2)), 'film, seed 0');
    }
    const any = (type, params) => sandbox.__hrpgAnyFilterDrawn(new Map([['x', { _filterType: type, currentParams: params }]]));
    assert.equal(any('adjustment', [1, 1.2, 1, 1, 1, 1, 1, 1]), true);
    assert.equal(any('godray', [0, 1, 2, 0.5]), true);
    assert.equal(any('ascii', [8]), false);
    assert.equal(any('oldfilm', [0.3, 0.4, 0.3]), true);
}
console.log('canvas filters: OK');
