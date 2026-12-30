// Pixi filters on the canvas renderer.
//
// Filters are WebGL shaders and Pixi's CanvasRenderer ignores them. MZ draws
// its screen tint, flash, fades, window tone and sprite colours with one
// (ColorFilter), and effect plugins (Olivia Horror Effects, Filter Controller)
// use Pixi's and pixi-filters' ones. Here an object with filters is drawn and
// then reworked with canvas operations that follow each shader's formula.
// Only operations the Vita backend runs on the GPU are used, no pixel reads.
//
// Assigning obj.filters gives that object its own renderCanvas, so objects
// without filters cost nothing. Filters not handled here stay undrawn.
(function() {
    'use strict';
    if (typeof PIXI === 'undefined' || !PIXI.DisplayObject || window.__hrpgNoCanvasFilters) return;
    var TAU = Math.PI * 2;

    // ---- scratch canvases ---------------------------------------------------
    // The Vita backend draws canvases below 512 x 512 on the CPU, which would
    // read the screen back: none is smaller.
    var pool = {}, clock = 0;
    function scratch(name, w, h) {
        w = Math.max(512, Math.ceil(w)); h = Math.max(512, Math.ceil(h));
        var s = pool[name];
        if (!s) {
            var c = document.createElement('canvas');
            c.width = w; c.height = h;
            s = pool[name] = { canvas: c, ctx: c.getContext('2d'), w: w, h: h, opaque: false, used: 0 };
        } else if (s.w < w || s.h < h) {
            s.canvas.width = s.w = Math.max(s.w, w);
            s.canvas.height = s.h = Math.max(s.h, h);
        }
        s.used = clock;
        return s;
    }
    function dropIdle() {
        clock++;
        for (var k in pool) {
            if (clock - pool[k].used < 2) continue;
            if (pool[k].canvas.__hrpgRelease) pool[k].canvas.__hrpgRelease();
            delete pool[k];
        }
    }
    if (typeof SceneManager !== 'undefined' && SceneManager.onSceneStart) {
        var onSceneStart = SceneManager.onSceneStart;
        SceneManager.onSceneStart = function() { dropIdle(); return onSceneStart.apply(this, arguments); };
    }
    function plain(ctx) {
        ctx.setTransform(1, 0, 0, 1, 0, 0);
        ctx.globalAlpha = 1;
        ctx.globalCompositeOperation = 'source-over';
        ctx.imageSmoothingEnabled = true;
        ctx.imageSmoothingQuality = 'high';     // filtered in both directions
    }
    // A copy of the area r of S, at the origin of the scratch canvas.
    function copyOf(name, S, r) {
        var T = scratch(name, r.w, r.h);
        plain(T.ctx);
        T.ctx.clearRect(0, 0, r.w, r.h);
        T.ctx.drawImage(S.canvas, r.x, r.y, r.w, r.h, 0, 0, r.w, r.h);
        return T;
    }
    function wipe(S, r) {
        if (S.opaque) { S.ctx.fillStyle = '#000000'; S.ctx.fillRect(r.x, r.y, r.w, r.h); }
        else S.ctx.clearRect(r.x, r.y, r.w, r.h);
    }
    // Lays a translucent image over what S shows, not over its empty parts.
    function overlay(S, r, img, sx, sy, sw, sh, dx, dy, dw, dh) {
        S.ctx.globalCompositeOperation = S.opaque ? 'source-over' : 'source-atop';
        S.ctx.drawImage(img, sx, sy, sw, sh, dx, dy, dw, dh);
        S.ctx.globalCompositeOperation = 'source-over';
    }
    function dim(S, r, keep) {
        if (keep >= 1) return;
        S.ctx.globalCompositeOperation = 'source-atop';
        S.ctx.globalAlpha = 1 - Math.max(0, keep);
        S.ctx.fillStyle = '#000000';
        S.ctx.fillRect(r.x, r.y, r.w, r.h);
        S.ctx.globalAlpha = 1;
        S.ctx.globalCompositeOperation = 'source-over';
    }

    // ---- colour (MZ's ColorFilter): hue, tone, blend colour, brightness -----
    function colorOf(f) {
        var u = f.uniforms, t = u.colorTone || [0, 0, 0, 0], b = u.blendColor || [0, 0, 0, 0];
        return { hue: u.hue || 0, t: t, b: b, l: u.brightness === undefined ? 255 : u.brightness };
    }
    function toned(c) { return !!(c.t[0] || c.t[1] || c.t[2] || c.t[3] || c.b[3] > 0); }
    function tint(ctx, src, sx, sy, w, h, c) {
        ctx.__hrpgTintBlit(src, sx, sy, w, h,
            c.b[0] | 0, c.b[1] | 0, c.b[2] | 0, Math.max(0, Math.min(255, Math.round(c.b[3]))),
            c.t[0] | 0, c.t[1] | 0, c.t[2] | 0, Math.max(0, Math.min(255, Math.round(c.t[3]))));
    }

    // ---- blur ---------------------------------------------------------------
    // Gaussian of deviation sx, sy: shrink by about the deviation, average
    // three neighbours each way there, and enlarge smoothly. A neighbour counts
    // a third, less for a deviation under a pixel: Pixi's weak blurs came out
    // far too soft.
    function average(S, w, h, dx, dy, s) {
        var side = Math.min(1 / 3, s * s / 2);
        var T = scratch(S === pool.small0 ? 'small1' : 'small0', w, h);
        plain(T.ctx);
        T.ctx.clearRect(0, 0, w, h);
        if (!S.opaque) T.ctx.globalCompositeOperation = 'lighter';
        for (var k = 0; k < 3; k++) {
            var o = k === 2 ? -1 : k;
            T.ctx.globalAlpha = k === 0 ? (S.opaque ? 1 : 1 - 2 * side) :
                S.opaque && k === 1 ? side / (1 - side) : side;
            T.ctx.drawImage(S.canvas, 0, 0, w, h, o * dx, o * dy, w, h);
            // The row or column left free repeats the border.
            if (!o) continue;
            var x = dx && o < 0 ? w - 1 : 0, y = dy && o < 0 ? h - 1 : 0, bw = dx ? 1 : w, bh = dy ? 1 : h;
            T.ctx.drawImage(S.canvas, x, y, bw, bh, x, y, bw, bh);
        }
        T.opaque = S.opaque;
        plain(T.ctx);
        return T;
    }
    function blurred(S, r, sx, sy) {
        var fx = Math.max(1, sx), fy = Math.max(1, sy);
        var w = Math.max(1, Math.round(r.w / fx)), h = Math.max(1, Math.round(r.h / fy));
        var from = S.canvas, x = r.x, y = r.y, cw = r.w, ch = r.h, k = 0;
        while (cw > w || ch > h || k === 0) {
            var nw = Math.max(w, Math.ceil(cw / 2)), nh = Math.max(h, Math.ceil(ch / 2));
            var T = scratch('small' + (k & 1), nw, nh);
            plain(T.ctx);
            T.ctx.clearRect(0, 0, nw, nh);
            T.ctx.drawImage(from, x, y, cw, ch, 0, 0, nw, nh);
            from = T.canvas; x = y = 0; cw = nw; ch = nh; k++;
        }
        T.opaque = S.opaque;
        if (sx >= 0.4) T = average(T, w, h, 1, 0, sx);
        if (sy >= 0.4) T = average(T, w, h, 0, 1, sy);
        return { canvas: T.canvas, w: w, h: h };
    }
    function blur(S, r, sx, sy) {
        if (sx < 0.4 && sy < 0.4) return;
        var B = blurred(S, r, sx, sy);
        if (!S.opaque) S.ctx.clearRect(r.x, r.y, r.w, r.h);
        S.ctx.drawImage(B.canvas, 0, 0, B.w, B.h, r.x, r.y, r.w, r.h);
    }
    // Blurs a whole opaque canvas once as Pixi 4's BlurFilter(strength) does.
    window.__hrpgBlurCanvas = function(canvas, strength) {
        var deviation = pixiDeviation(strength, 4, 15), ctx = canvas.getContext('2d');
        ctx.save();
        plain(ctx);
        blur({ canvas: canvas, ctx: ctx, opaque: true }, { x: 0, y: 0, w: canvas.width, h: canvas.height },
             deviation, deviation);
        ctx.restore();
    };
    // Pixi's own blur: some passes of a small Gaussian kernel (deviation 2, cut
    // at its size) whose samples lie strength / passes pixels apart. Between two
    // pixels a sample takes a share of both, which softens weak blurs further.
    // Pixi 4 takes the largest kernel its shader can have when it first runs
    // (it never does here).
    var known = {};
    function pixiDeviation(strength, passes, size) {
        var gap = Math.abs(strength) / passes, key = gap + '/' + size, one = known[key];
        if (one === undefined) {
            var sum = 0, spread = 0;
            for (var k = -(size >> 1); k <= size >> 1; k++) {
                var w = Math.exp(-k * k / 8), at = Math.abs(k * gap), n = Math.floor(at);
                sum += w;
                spread += w * (n * n + (at - n) * (2 * n + 1));
            }
            if (Object.keys(known).length > 256) known = {};
            one = known[key] = spread / sum;
        }
        return Math.sqrt(one * passes);
    }
    function passDeviation(p) {
        var strength = p.blur !== undefined ? p.blur : p.strength || 0;
        return pixiDeviation(strength, Math.max(1, p.passes || p.quality || 4),
                             p.kernelSize || (p.firstRun !== undefined ? 15 : 5));
    }
    function kawaseDeviation(f) {
        var v = 0, k = f._kernels || [];
        for (var i = 0; i < k.length; i++) v += (k[i] + 0.5) * (k[i] + 0.5);
        return Math.sqrt(v);
    }

    // ---- plain arithmetic on the colours ------------------------------------
    // Only draws the Vita can queue: images are not subtracted, nor fills multiplied.
    function drop(S, r, v) {
        v = Math.min(255, Math.round(v * 255));
        if (v <= 0) return;
        S.ctx.globalCompositeOperation = '__hrpg-subtract';
        S.ctx.fillStyle = 'rgb(' + v + ',' + v + ',' + v + ')';
        S.ctx.fillRect(r.x, r.y, r.w, r.h);
        S.ctx.globalCompositeOperation = 'source-over';
    }
    function add(S, r, img, amount) {
        S.ctx.globalCompositeOperation = 'lighter';
        for (var a = Math.min(8, amount); a > 0.002; a -= 1) {
            S.ctx.globalAlpha = Math.min(1, a);
            S.ctx.drawImage(img, 0, 0, r.w, r.h, r.x, r.y, r.w, r.h);
        }
        S.ctx.globalAlpha = 1;
        S.ctx.globalCompositeOperation = 'source-over';
    }
    var solids = {}, solidCount = 0;
    function times(S, r, g) {
        var m = Math.max(1, g[0], g[1], g[2]), c = g.map(function(v) { return Math.max(0, Math.round(v / m * 255)); });
        if (c[0] + c[1] + c[2] < 765) {
            var key = 'rgb(' + c.join() + ')', dot = solids[key];
            if (!dot) {
                if (++solidCount > 64) { solids = {}; solidCount = 1; }
                dot = solids[key] = document.createElement('canvas');
                dot.width = dot.height = 4;
                var x = dot.getContext('2d');
                x.fillStyle = key;
                x.fillRect(0, 0, 4, 4);
            }
            S.ctx.globalCompositeOperation = 'multiply';
            S.ctx.drawImage(dot, 1, 1, 2, 2, r.x, r.y, r.w, r.h);
            S.ctx.globalCompositeOperation = 'source-over';
        }
        if (m > 1.002) add(S, r, copyOf('copy', S, r).canvas, m - 1);
    }
    function invert(S, r) {
        S.ctx.globalCompositeOperation = 'difference';
        S.ctx.fillStyle = '#ffffff';
        S.ctx.fillRect(r.x, r.y, r.w, r.h);
        S.ctx.globalCompositeOperation = 'source-over';
    }
    function grey(ctx, src, sx, sy, w, h, amount) {
        ctx.__hrpgTintBlit(src, sx, sy, w, h, 0, 0, 0, 0, 0, 0, 0, Math.min(255, Math.round(amount * 255)));
    }
    // These leave marks in the empty parts of a layer: its shape is put back.
    function shaped(S, r, f) {
        var A = S.opaque ? null : copyOf('shape', S, r);
        f();
        if (!A) return;
        S.ctx.globalCompositeOperation = 'destination-in';
        S.ctx.drawImage(A.canvas, 0, 0, r.w, r.h, r.x, r.y, r.w, r.h);
        S.ctx.globalCompositeOperation = 'source-over';
    }

    // ---- old film (OldFilmFilter): sepia, dark corners, scratches, noise ----
    var SEPIA = [112 / 255, 66 / 255, 20 / 255];
    function film(S, r, f) {
        var s = Math.min(1, f.sepia);
        if (s > 0) shaped(S, r, function() {
            grey(S.ctx, S.canvas, 0, 0, S.canvas.width, S.canvas.height, 1);
            // The brown lies over the grey: twice their product, and above
            // mid grey the part that brings white back to white.
            var T = copyOf('light', S, r), all = { x: 0, y: 0, w: r.w, h: r.h };
            drop(T, all, 0.5);
            times(T, all, SEPIA.map(function(c) { return (1 - 2 * c) / (1 - 2 * SEPIA[2]); }));
            times(S, r, SEPIA.map(function(c) { return 1 - s + 2 * s * c; }));
            add(S, r, T.canvas, 2 * s * (1 - 2 * SEPIA[2]));
        });
        corners(S, r, f, r.h / r.w);
        scratches(S, r, f);
        if (f.noiseSize > 0) noise(S, r, f.noise, f.seed);
    }
    // Upright lines, some lighter and some darker, while the seed is low.
    function scratches(S, r, f) {
        var n = f.scratchDensity, s = f.seed;
        if (!(n > s) || !f.scratch) return;
        var phase = s * 256, cx = s / n, cy = Math.abs(Math.floor(phase) % 2 - s / n), far = s * 0.6 + 0.4;
        var w = Math.max(1, Math.round(f.scratchWidth * (0.75 + s)));
        var k = 1.1 + f.scratch;
        k = f.scratch > 0 ? Math.max(1, Math.min(2, k)) : Math.max(0, Math.min(1, k));
        for (var i = Math.ceil(phase - 0.5); i + 0.5 - phase < n * 10; i++) {
            var x = (i + 0.5 - phase) / (n * 10), h = far * far - (x - cx) * (x - cx);
            if (h <= 0) continue;
            h = Math.sqrt(h);
            var y0 = Math.round(Math.max(0, cy - h) * r.h), y1 = Math.round(Math.min(1, cy + h) * r.h);
            var line = { x: r.x + Math.max(0, Math.min(r.w - w, Math.round(x * r.w - w / 2))), y: r.y + y0, w: w, h: y1 - y0 };
            if (line.h < 1) continue;
            if (k > 1) add(S, line, copyOf('copy', S, line).canvas, k - 1);
            else dim(S, line, k);
        }
    }

    // ---- noise --------------------------------------------------------------
    var NOISE = 256, noiseTiles = null;
    function noise(S, r, amount, seed) {
        if (!(amount > 0)) return;
        if (seed === 0) { drop(S, r, amount / 2); return; }     // every pixel gets the same: the lowest value
        if (!noiseTiles) {
            noiseTiles = [255, 0].map(function(v, k) {
                var c = document.createElement('canvas');
                c.width = c.height = NOISE;
                var x = c.getContext('2d'), d = x.createImageData(NOISE, NOISE), n = k ? 48271 : 16807;
                for (var i = 0; i < d.data.length; i += 4) {
                    n = n * 16807 % 2147483647;
                    d.data[i] = d.data[i + 1] = d.data[i + 2] = v;
                    d.data[i + 3] = Math.max(0, 255 * (n / 2147483647 - 0.5));
                }
                x.putImageData(d, 0, 0);
                return c;
            });
        }
        var s = Math.abs(Math.sin((seed || 0) * 12.9898 + 1) * 43758.5453) % 1;
        S.ctx.save();
        S.ctx.beginPath(); S.ctx.rect(r.x, r.y, r.w, r.h); S.ctx.clip();
        S.ctx.globalAlpha = Math.min(1, amount);
        for (var k = 0; k < 2; k++) {
            var ox = Math.floor(s * NOISE * (k + 1)) % NOISE, oy = Math.floor(s * 7919 * (k + 1)) % NOISE;
            for (var y = r.y - oy; y < r.y + r.h; y += NOISE)
                for (var x = r.x - ox; x < r.x + r.w; x += NOISE)
                    overlay(S, r, noiseTiles[k], 0, 0, NOISE, NOISE, x, y, NOISE, NOISE);
        }
        S.ctx.restore();
    }

    // ---- old television (CRTFilter): noise, scan lines, dark corners --------
    var tables = {}, tableCount = 0;
    function table(key, w, h, alphaAt) {
        var c = tables[key];
        if (c) return c;
        if (++tableCount > 24) { tables = {}; tableCount = 1; }
        c = tables[key] = document.createElement('canvas');
        c.width = w; c.height = h;
        var x = c.getContext('2d'), d = x.createImageData(w, h), i = 3;
        for (var j = 0; j < h; j++)
            for (var k = 0; k < w; k++, i += 4) d.data[i] = Math.max(0, Math.min(255, Math.round(255 * alphaAt(k, j))));
        x.putImageData(d, 0, 0);
        return c;
    }
    function tv(S, r, f) {
        if (f.noise > 0 && f.noiseSize > 0) noise(S, r, f.noise, f.seed);
        var contrast = 0.5 * Math.min(2, f.lineContrast);
        if (f.lineWidth > 0 && contrast > 0) {
            // rgb *= 1 + contrast * cos(...): brighten by 1 + contrast, then
            // darken between the lines.
            var T = copyOf('copy', S, r);
            S.ctx.globalCompositeOperation = 'lighter';
            S.ctx.globalAlpha = Math.min(1, contrast);
            S.ctx.drawImage(T.canvas, 0, 0, r.w, r.h, r.x, r.y, r.w, r.h);
            S.ctx.globalAlpha = 1;
            var len = f.verticalLine ? r.w : r.h;
            var bend = f.curvature > 0 ? 0.935 + 0.03 * f.curvature : 1;
            var step = 1.2 * Math.min(1, 2 / f.lineWidth) * bend, period = TAU / step;
            var size = Math.ceil(len + period) + 2;
            var lines = table(['lines', f.verticalLine, len, step, contrast].join(), f.verticalLine ? size : 4,
                f.verticalLine ? 4 : size, function(x, y) {
                    var v = (f.verticalLine ? x : y) + 0.5;
                    return 1 - (1 + contrast * Math.cos(v * step)) / (1 + contrast);
                });
            // Pixel p of the screen shows cos((p - len / 2) * step - time).
            var at = (-len / 2 - f.time / step) % period;
            if (at < 0) at += period;
            if (f.verticalLine) overlay(S, r, lines, at, 0, len, 4, r.x, r.y, r.w, r.h);
            else overlay(S, r, lines, 0, at, 4, len, r.x, r.y, r.w, r.h);
        }
        corners(S, r, f, 1);
    }
    // Dark towards the corners; `flat` is how much a step down counts.
    function corners(S, r, f, flat) {
        if (!(f.vignetting > 0 && f.vignettingAlpha > 0)) return;
        var W = 96, H = 72, v = f.vignetting, a = f.vignettingAlpha, b = f.vignettingBlur;
        overlay(S, r, table(['corners', v.toFixed(2), a.toFixed(2), b.toFixed(2), flat.toFixed(2)].join(), W, H, function(x, y) {
            var dx = (x + 0.5) / W - 0.5, dy = ((y + 0.5) / H - 0.5) * flat;
            var lit = (Math.SQRT2 * (1 - v) - Math.sqrt(dx * dx + dy * dy) * Math.SQRT2) / (0.00001 + b * Math.SQRT2);
            return (1 - Math.max(0, Math.min(1, lit))) * a;
        }), 0, 0, W, H, r.x, r.y, r.w, r.h);
    }

    // ---- shifted slices and split colours (GlitchFilter, RGBSplitFilter) ----
    function xy(p) { return !p ? [0, 0] : p.x !== undefined ? [p.x, p.y] : [p[0] || 0, p[1] || 0]; }
    function shift(S, r, slices, colors, under) {
        var split = colors.some(function(c) { return Math.abs(c[0]) >= 0.1 || Math.abs(c[1]) >= 0.1; });
        if (!split && !slices.some(function(s) { return Math.abs(s.dx) >= 0.5 || Math.abs(s.dy) >= 0.5; })) return;
        var T = copyOf('copy', S, r);
        S.ctx.save();
        S.ctx.beginPath(); S.ctx.rect(r.x, r.y, r.w, r.h); S.ctx.clip();
        if (under !== 1 || split) wipe(S, r);
        if (split) S.ctx.globalCompositeOperation = 'lighter';
        for (var c = 0; c < (split ? 3 : 1); c++) {
            var ox = split ? -colors[c][0] : 0, oy = split ? -colors[c][1] : 0;
            if (split && S.opaque && slices.length === 1 && !slices[0].dx && !slices[0].dy) { filled(S, T, r, ox, oy, ONE[c]); continue; }
            for (var i = 0; i < slices.length; i++) {
                var s = slices[i], x = r.x + s.dx + ox, y = r.y + s.y + s.dy + oy;
                piece(S, T, s, r.w, x, y, split && ONE[c]);
                if (under === 2 && s.dx) piece(S, T, s, r.w, x + (s.dx > 0 ? -r.w : r.w), y, split && ONE[c]);
            }
        }
        S.ctx.restore();
    }
    // One slice of T; with m in one colour only, and exact between two pixels.
    var ONE = [0, 1, 2].map(function(c) { var m = [0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1]; m[c * 5] = 1; return m; });
    function piece(S, T, s, w, x, y, m) {
        if (!m) { S.ctx.drawImage(T.canvas, 0, s.y, w, s.h, x, y, w, s.h); return; }
        var X = Math.round(x), Y = Math.round(y), u = X - x, v = Y - y;
        if (Math.abs(u) < 0.02) u = 0;
        if (Math.abs(v) < 0.02) v = 0;
        S.ctx.__hrpgMatrixBlit(T.canvas, u, s.y + v, w, s.h, X, Y, w, s.h, m);
    }
    // A filled picture in one colour, moved by (ox, oy) and never leaving r
    // empty: its outermost pixels go on to the border, as thin strips.
    function spans(at, size, o) {
        if (Math.abs(o - Math.round(o)) < 0.02) o = Math.round(o);
        var a = Math.max(0, Math.min(size, Math.ceil(o))), b = Math.max(a, Math.min(size, Math.floor(size + o)));
        return [[at, a, 0.5, 0.001], [at + a, b - a, a - o, b - a], [at + b, size - b, size - 0.5, 0.001]]
            .filter(function(p) { return p[1] > 0; });
    }
    function filled(S, T, r, ox, oy, m) {
        var X = spans(r.x, r.w, ox), Y = spans(r.y, r.h, oy);
        X.forEach(function(x) { Y.forEach(function(y) {
            S.ctx.__hrpgMatrixBlit(T.canvas, x[2], y[2], x[3], y[3], x[0], y[0], x[1], y[1], m);
        }); });
    }
    function glitch(S, r, f) {
        var list = [], y = 0, n = f._slices | 0, dir = (f._direction || 0) * Math.PI / 180;
        for (var i = 0; i < n; i++) {
            var y1 = i === n - 1 ? r.h : Math.min(r.h, Math.round(y + f._sizes[i] * r.h));
            var d = -f._offsets[i] * f.offset;
            if (y1 > y) list.push({ y: y, h: y1 - y, dx: d * Math.cos(dir), dy: d * Math.sin(dir) });
            y = y1;
        }
        if (!list.length) list.push({ y: 0, h: r.h, dx: 0, dy: 0 });     // no slices: only its colours
        var seed = f.seed || 0;
        shift(S, r, list, [xy(f.red), xy(f.green), xy(f.blue)].map(function(c, k) {
            var m = 1 - seed * (0.4 - 0.1 * k);
            return [c[0] * m, c[1] * m];
        }), f.fillMode);
    }

    // ---- colours through a matrix -------------------------------------------
    // AdjustmentFilter (without its gamma), ColorMatrixFilter, ColorOverlayFilter
    // and AlphaFilter: rows for red, green and blue (three factors and a
    // constant), then the opacity. One draw, whatever the values.
    var LUMA = [0.2125, 0.7154, 0.0721], SAME = [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 1];
    var _onBlackBuf = new Array(13);
    var matrices = {
        adjust: function(f) {
            var sat = f.saturation, con = f.contrast, bri = f.brightness;
            var r = f.red * bri, g = f.green * bri, b = f.blue * bri;
            var s1 = 1 - sat, c0 = 0.5 * (1 - con);
            var l0 = s1 * LUMA[0], l1 = s1 * LUMA[1], l2 = s1 * LUMA[2];
            var rc = r * con, gc = g * con, bc = b * con;
            return [
                rc * (sat + l0), rc * l1, rc * l2, r * c0,
                gc * l0, gc * (sat + l1), gc * l2, g * c0,
                bc * l0, bc * l1, bc * (sat + l2), b * c0,
                f.alpha
            ];
        },
        matrix: function(f) {
            var u = f.uniforms, m = u.m, a = u.uAlpha === undefined ? 1 : u.uAlpha, ia = 1 - a;
            return [
                m[0] * a + ia, m[1] * a, m[2] * a, (m[3] + m[4]) * a,
                m[5] * a, m[6] * a + ia, m[7] * a, (m[8] + m[9]) * a,
                m[10] * a, m[11] * a, m[12] * a + ia, (m[13] + m[14]) * a,
                a === 0 ? 1 : m[18] + m[19]
            ];
        },
        over: function(f) {
            var a = f.alpha === undefined ? 1 : f.alpha, c = f.uniforms.color, ia = 1 - a;
            return [ia, 0, 0, c[0] * a, 0, ia, 0, c[1] * a, 0, 0, ia, c[2] * a, 1];
        },
        alpha: function(f) {
            return [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, f.uniforms.uAlpha === undefined ? 1 : f.uniforms.uAlpha];
        }
    };
    function isSame(m) {
        for (var i = 0; i < 13; i++) if (!(Math.abs(m[i] - SAME[i]) < 0.002)) return false;
        return true;
    }
    // a, then b.
    function follow(a, b) {
        return [
            b[0] * a[0] + b[1] * a[4] + b[2] * a[8],
            b[0] * a[1] + b[1] * a[5] + b[2] * a[9],
            b[0] * a[2] + b[1] * a[6] + b[2] * a[10],
            b[0] * a[3] + b[1] * a[7] + b[2] * a[11] + b[3],
            b[4] * a[0] + b[5] * a[4] + b[6] * a[8],
            b[4] * a[1] + b[5] * a[5] + b[6] * a[9],
            b[4] * a[2] + b[5] * a[6] + b[6] * a[10],
            b[4] * a[3] + b[5] * a[7] + b[6] * a[11] + b[7],
            b[8] * a[0] + b[9] * a[4] + b[10] * a[8],
            b[8] * a[1] + b[9] * a[5] + b[10] * a[9],
            b[8] * a[2] + b[9] * a[6] + b[10] * a[10],
            b[8] * a[3] + b[9] * a[7] + b[10] * a[11] + b[11],
            a[12] * b[12]
        ];
    }
    // Takes the neighbouring colour filters at one end of the list as one matrix.
    function takeMatrix(list, atEnd) {
        var m = null, f;
        while (list.length && matrices[kind(f = list[atEnd ? list.length - 1 : 0])]) {
            var own = matrices[kind(f)](f);
            m = !m ? own : atEnd ? follow(own, m) : follow(m, own);
            if (atEnd) list.pop(); else list.shift();
        }
        return m;
    }
    // The scene has no empty parts: opacity shows black behind it.
    function onBlack(m) {
        if (window.__hrpgFlags && window.__hrpgFlags.noRuntimeZeroAlloc) {
            return m.slice(0, 12).map(function(v) { return v * m[12]; }).concat(1);
        }
        var a = m[12], out = _onBlackBuf;
        for (var i = 0; i < 12; i++) out[i] = m[i] * a;
        out[12] = 1;
        return out;
    }
    function recolour(S, r, m) {
        if (isSame(m)) return;
        var T = copyOf('copy', S, r);
        if (!S.opaque) S.ctx.clearRect(r.x, r.y, r.w, r.h);
        S.ctx.__hrpgMatrixBlit(T.canvas, 0, 0, r.w, r.h, r.x, r.y, r.w, r.h, S.opaque ? onBlack(m) : m);
    }

    // ---- bent and stretched pictures ----------------------------------------
    // Rings of triangles around a point. Ring j has radius R[j] and shows the
    // source at radius K[j], turned by A[j]; or, with M, the ramp at M[j].
    // to, from: scale and offset (x, y) of the target and the source.
    function rings(cx, cy, R, K, A, M, n, to, from) {
        var v = new Float32Array((R.length - 1) * n * 24), k = 0, c = [], s = [], i, j;
        function corner(i, j) {
            v[k++] = (cx + R[j] * c[i]) * to[0] + to[2];
            v[k++] = (cy + R[j] * s[i]) * to[1] + to[3];
            if (M) { v[k++] = Math.max(0, Math.min(1, M[j])) * 255 + 0.5; v[k++] = 2; return; }
            var a = A ? A[j] : 0, ca = Math.cos(a), sa = Math.sin(a);
            v[k++] = (cx + K[j] * (c[i] * ca - s[i] * sa)) * from[0] + from[2];
            v[k++] = (cy + K[j] * (c[i] * sa + s[i] * ca)) * from[1] + from[3];
        }
        for (i = 0; i <= n; i++) { c.push(Math.cos(i / n * TAU)); s.push(Math.sin(i / n * TAU)); }
        for (j = 0; j + 1 < R.length; j++)
            for (i = 0; i < n; i++) {
                corner(i, j); corner(i, j + 1); corner(i + 1, j + 1);
                corner(i, j); corner(i + 1, j + 1); corner(i + 1, j);
            }
        return v;
    }
    function mesh(ctx, src, v) { ctx.__hrpgDrawTriangles(src, v, v.length / 4); }
    // Two triangles from corner values: x0, y0, x1, y1 and u, v at the corners.
    function quad(x0, y0, x1, y1, uv) {
        return new Float32Array([
            x0, y0, uv[0], uv[1], x1, y0, uv[2], uv[3], x0, y1, uv[4], uv[5],
            x1, y0, uv[2], uv[3], x1, y1, uv[6], uv[7], x0, y1, uv[4], uv[5]]);
    }
    // Black, clear at the left end and solid at the right one.
    function ramp() { return table('ramp', 256, 4, function(x) { return x / 255; }); }
    function reach(cx, cy, r) {
        return Math.sqrt(Math.pow(Math.max(Math.abs(cx - r.x), Math.abs(cx - r.x - r.w)), 2) +
                         Math.pow(Math.max(Math.abs(cy - r.y), Math.abs(cy - r.y - r.h)), 2));
    }
    // What the effect may touch: a circle inside r.
    function around(cx, cy, far, r) {
        var x = Math.max(r.x, Math.floor(cx - far)), y = Math.max(r.y, Math.floor(cy - far));
        return { x: x, y: y, w: Math.min(r.x + r.w, Math.ceil(cx + far)) - x, h: Math.min(r.y + r.h, Math.ceil(cy + far)) - y };
    }
    function inBox(ctx, b, f) {
        ctx.save();
        ctx.beginPath(); ctx.rect(b.x, b.y, b.w, b.h); ctx.clip();
        f();
        ctx.restore();
        plain(ctx);
    }

    // ---- light rays (GodrayFilter) ------------------------------------------
    // The shader adds one grey value per pixel that depends on a single number
    // d (across the rays), the time, and fades from the top to the bottom. So a
    // line of these values, stretched over the screen, is the whole effect.
    // Tables for whole numbers. With 32-bit rounding: many directions lie right
    // on a border, and the last bit decides which way they point.
    var CELL = null, PERM = null, GRAD = [];
    function gradients() {
        var F = Math.fround, seventh = F(1 / 7);
        CELL = new Uint16Array(480); PERM = new Uint16Array(600);
        for (var c = 0; c < 3; c++) GRAD.push(new Float32Array(289));
        for (var q = 0; q < 600; q++) {
            if (q < 480) CELL[q] = q % 289;
            PERM[q] = (q * 34 + 1) * q % 289;
        }
        for (var p = 0; p < 289; p++) {
            var x = F(p * seventh), y = F(Math.floor(x) * seventh);
            x = F(x - Math.floor(x)); y = F(F(y - Math.floor(y)) - 0.5);
            var z = F(F(0.5 - Math.abs(x)) - Math.abs(y));
            if (z <= 0) { x -= x >= 0 ? 0.5 : -0.5; y -= y >= 0 ? 0.5 : -0.5; }
            var n = 1.79284291400159 - 0.85373472095314 * (x * x + y * y + z * z);
            GRAD[0][p] = x * n; GRAD[1][p] = y * n; GRAD[2][p] = z * n;
        }
    }
    function mod(a, n) { a %= n; return a < 0 ? a + n : a; }
    // `octaves` of Perlin noise at (d + t, d, 3.105 + t), d = d0 + (i + 1/2) * step.
    var N = 1024, sum = null, part = null, C = new Float64Array(12);
    function turbulence(d0, step, t, gain, lac, octaves) {
        if (!PERM) { gradients(); sum = new Float32Array(N); part = new Float32Array(N + 1); }
        sum.fill(0);
        var gx = GRAD[0], gy = GRAD[1], gz = GRAD[2], sc = 1, amount = 2.2;
        for (var o = 0; o < octaves; o++, sc *= lac, amount *= gain) {
            // Wide waves: every few values, and straight lines between them.
            var jump = 1;
            while (jump < 16 && jump * 32 * step * sc <= 1) jump *= 2;
            var z = (3.105 + t) * sc, z0 = Math.floor(z), fz = z - z0, wz = fz * fz * fz * (fz * (fz * 6 - 15) + 10);
            var za = CELL[mod(z0, 480)], zb = CELL[mod(z0 + 1, 480)], ox = NaN, oy = NaN, count = N / jump;
            for (var i = 0; i <= count; i++) {
                var d = d0 + (i * jump + 0.5) * step, x = (d + t) * sc, y = d * sc, x0 = Math.floor(x), y0 = Math.floor(y);
                if (x0 !== ox || y0 !== oy) {
                    ox = x0; oy = y0;
                    // The four corners of this cell, already mixed over z.
                    for (var k = 0; k < 4; k++) {
                        var cx = k & 1, cy = k >> 1;
                        var h = PERM[PERM[CELL[mod(x0 + cx, 480)]] + CELL[mod(y0 + cy, 320)]];
                        var a = PERM[h + za], b = PERM[h + zb];
                        var X = gx[a] + (gx[b] - gx[a]) * wz, Y = gy[a] + (gy[b] - gy[a]) * wz;
                        C[k * 3] = gz[a] * fz * (1 - wz) + gz[b] * (fz - 1) * wz - X * cx - Y * cy;
                        C[k * 3 + 1] = X; C[k * 3 + 2] = Y;
                    }
                }
                var fx = x - x0, fy = y - y0;
                var wx = fx * fx * fx * (fx * (fx * 6 - 15) + 10), wy = fy * fy * fy * (fy * (fy * 6 - 15) + 10);
                var n0 = C[0] + C[1] * fx + C[2] * fy, n1 = C[3] + C[4] * fx + C[5] * fy;
                var n2 = C[6] + C[7] * fx + C[8] * fy, n3 = C[9] + C[10] * fx + C[11] * fy;
                n0 += (n1 - n0) * wx; n2 += (n3 - n2) * wx;
                part[i] = (n0 + (n2 - n0) * wy) * amount;
            }
            for (var j = 0, at = 0; j < count; j++) {
                var v = part[j], up = (part[j + 1] - v) / jump;
                for (var q = 0; q < jump; q++, v += up) sum[at++] += v;
            }
        }
        return sum;
    }
    // The values for this filter now, as a strip: full at the top row, 0 at the bottom one.
    function rayStrip(f, d0, d1, s) {
        var gain = f.gain, lac = f.lacunarity, t = (f.time || 0) * 0.05, k = f.__hrpgRays;
        var same = k && k.d0 === d0 && k.d1 === d1 && k.gain === gain && k.lac === lac;
        // Kept while no value can have moved by more than about two steps of 255.
        if (same && Math.abs(t - k.t) * k.speed * s < 2) return k.strips[k.now];
        if (!k) {
            k = { now: 0, strips: [], speed: 0 };
            // pixi-filters adds up six octaves, Filter Controller's own copy five.
            var code = f.fragmentSrc || (f.program && f.program.fragmentSrc) || '';
            k.octaves = +(/i\s*<\s*(\d+)\.0/.exec(code) || [0, 6])[1];
            // Taking turns: the one drawn last may still be in use.
            for (var i = 0; i < 3; i++) {
                var c = document.createElement('canvas');
                c.width = N; c.height = 3;
                k.strips.push(c);
            }
            k.data = k.strips[0].getContext('2d').createImageData(N, 2);
            for (i = 3; i < k.data.data.length; i += 4) k.data.data[i] = 255;
            Object.defineProperty(f, '__hrpgRays', { value: k, configurable: true });
        }
        k.d0 = d0; k.d1 = d1; k.gain = gain; k.lac = lac; k.t = t;
        k.speed = 0;
        for (var o = 0, w = 1; o < k.octaves; o++, w *= Math.abs(gain * lac)) k.speed += w * 400;
        var line = turbulence(d0, (d1 - d0) / N, t, gain, lac, k.octaves), out = k.data.data;
        // Values above white are stored smaller and drawn stronger.
        var top = 1, j, q;
        for (j = 0; j < N; j++) top = Math.max(top, Math.abs(line[j]) * 0.7);
        k.top = top;
        for (j = 0, q = 0; j < N; j++, q += 4) out[q] = out[q + 1] = out[q + 2] = Math.abs(line[j]) * 178.5 / top + 0.5;
        k.now = (k.now + 1) % 3;
        k.strips[k.now].getContext('2d').putImageData(k.data, 0, 0);
        return k.strips[k.now];
    }
    function rays(S, r, f) {
        var s = f.strength === undefined ? 1 : f.strength, F = r.frame, v, src, i;
        if (!(s > 0)) return;
        var x0 = r.x, y0 = r.y, x1 = r.x + r.w, y1 = r.y + r.h, lo = Infinity, hi = -Infinity;
        function V(y) { return 0.5 + (y - F.y) / F.h; }
        if (f.parallel !== false) {
            var a = (f.angle || 0) * Math.PI / 180, ax = Math.cos(a) / F.w, ay = Math.sin(a) / F.w;
            var d = [[x0, y0], [x1, y0], [x0, y1], [x1, y1]].map(function(p) { return (p[0] - F.x) * ax + (p[1] - F.y) * ay; });
            lo = Math.min.apply(null, d); hi = Math.max.apply(null, d);
            src = rayStrip(f, lo, hi, s);
            var uv = [];
            for (i = 0; i < 4; i++) uv.push((d[i] - lo) / (hi - lo) * N, V(i < 2 ? y0 : y1));
            v = quad(x0, y0, x1, y1, uv);
        } else {
            // From a point: d is the sine of the direction to it.
            var c = xy(f.center), cx = c[0] + F.x, cy = c[1] + F.y, inside = cx > x0 && cx < x1 && cy > y0 && cy < y1;
            var from = 0, to = TAU, far = reach(cx, cy, r) * 1.02, near = 0;
            if (!inside) {
                var mid = Math.atan2((y0 + y1) / 2 - cy, (x0 + x1) / 2 - cx);
                from = Infinity; to = -Infinity;
                [[x0, y0], [x1, y0], [x0, y1], [x1, y1]].forEach(function(p) {
                    var t = Math.atan2(p[1] - cy, p[0] - cx) - mid;
                    t -= Math.round(t / TAU) * TAU;
                    from = Math.min(from, mid + t); to = Math.max(to, mid + t);
                });
                near = Math.sqrt(Math.pow(Math.max(x0 - cx, 0, cx - x1), 2) + Math.pow(Math.max(y0 - cy, 0, cy - y1), 2)) * 0.98;
            }
            var n = Math.max(16, Math.ceil((to - from) * 40)), R = [far * 1.001];
            while (R[R.length - 1] > near + 1 && R.length < 7) R.push(Math.max(near, R[R.length - 1] / 2));
            for (i = 0; i <= n; i++) { var e = Math.sin(from + (to - from) * i / n); lo = Math.min(lo, e); hi = Math.max(hi, e); }
            src = rayStrip(f, lo, hi, s);
            var key = [cx, cy, x0, y0, x1, y1, F.y, F.h].join(), kept = f.__hrpgRays;
            if (kept.key !== key) {
                var m = new Float32Array((R.length - 1) * n * 24), at = 0;
                var put = function(t, q) {
                    var y = cy + Math.sin(t) * q;
                    m[at++] = cx + Math.cos(t) * q; m[at++] = y;
                    m[at++] = (Math.sin(t) - lo) / (hi - lo) * N; m[at++] = V(y);
                };
                for (i = 0; i < n; i++)
                    for (var j = 0; j + 1 < R.length; j++) {
                        var t0 = from + (to - from) * i / n, t1 = from + (to - from) * (i + 1) / n;
                        put(t0, R[j]); put(t1, R[j]); put(t0, R[j + 1]);
                        put(t1, R[j]); put(t1, R[j + 1]); put(t0, R[j + 1]);
                    }
                kept.key = key; kept.mesh = m;
            }
            v = kept.mesh;
        }
        S.ctx.globalCompositeOperation = 'lighter';
        for (s *= f.__hrpgRays.top; s > 0.002; s -= 1) { S.ctx.globalAlpha = Math.min(1, s); mesh(S.ctx, src, v); }
        plain(S.ctx);
    }

    // ---- zoom blur (ZoomBlurFilter) -----------------------------------------
    // The shader averages 32 points from each pixel towards the centre, the
    // middle ones counting most. Here: a few nearby copies averaged first, then
    // up to eight copies of that, at half or quarter size where the blur hides it.
    var TAPS = 8, WIDEST = 1.7;     // copies, and how far apart they may lie
    // Where the copies lie, 0..1 of the way, when only the part up to f counts.
    function tapsAt(f, n) {
        var out = [], all = f * f / 2 - f * f * f / 3;
        for (var i = 0; i < n; i++) {
            var want = all * (i + 0.5) / n, a = 0, b = f;
            for (var k = 0; k < 20; k++) { var m = (a + b) / 2; if (m * m / 2 - m * m * m / 3 < want) a = m; else b = m; }
            out.push(a);
        }
        return out;
    }
    function zoomPlan(f, r) {
        var F = r.frame, c = xy(f.center), cx = c[0] + F.x, cy = c[1] + F.y, s = f.strength;
        var i0 = f.innerRadius > 0 ? f.innerRadius * 0.85 : 0, i1 = i0 / 0.85 * 1.15, rad = f.radius;
        var key = [cx, cy, s, i1, rad, r.x, r.y, r.w, r.h].join(), p = f.__hrpgZoom;
        if (p && p.key === key) return p;
        var far = reach(cx, cy, r) / Math.cos(Math.PI / 32) + 1, most = Math.abs(s) * far, R = [0], i;
        var q = most > 48 ? 4 : 2, w = Math.ceil(r.w / q), h = Math.ceil(r.h / q);
        // How much of the blur there is at a distance.
        function part(d) {
            if (d < i1) return i0 ? Math.max(0, Math.min(1, (d - i0) / (i1 - i0))) : 1;
            return rad >= 0 && d > rad * 0.85 ? Math.max(0, 1 - (d - rad * 0.85) / (rad * 0.3)) : 1;
        }
        // Below about a pixel of the small copy the sharp picture stays.
        function mix(d) { var g = part(d); return (Math.abs(s) * g * g * d / q - 0.4) / 1.6; }
        for (i = 0; i <= 8 && i0; i++) R.push(i0 + (i1 - i0) * i / 8);
        for (i = 0; i <= 8 && rad >= 0; i++) R.push(rad * (0.85 + 0.3 * i / 8));
        R.push(0.4 * q / Math.abs(s), 2 * q / Math.abs(s));
        R = R.filter(function(d) { return d < far; }).sort(function(a, b) { return a - b; });
        R.push(far);
        var small = [w / r.w, h / r.h, -r.x * w / r.w, -r.y * h / r.h];
        var parts = R.map(part), n = Math.max(3, Math.min(TAPS, Math.ceil(most / q / WIDEST)));
        var at = parts.map(function(g) { return tapsAt(g, n); }), fine = Math.min(4, Math.ceil(most / q / n / WIDEST));
        function copies(scale) { return rings(cx, cy, R, R.map(scale), null, null, 32, small, small); }
        p = { key: key, w: w, h: h, q: q, coarse: [], fine: [] };
        for (i = 0; i < n; i++) p.coarse.push(copies(function(d, j) { return d * (1 - s * parts[j] * at[j][i]); }));
        for (i = 0; i < fine && fine > 1; i++) p.fine.push(copies(function(d, j) {
            return d * (1 - s * parts[j] * (at[j][n - 1] - at[j][0]) / (n - 1) * ((i + 0.5) / fine - 0.5));
        }));
        p.mix = R.some(function(d) { return mix(d) < 1; }) ? rings(cx, cy, R, null, null, R.map(mix), 32, small) : null;
        p.cut = rings(cx, cy, R, null, null, R.map(mix), 32, [1, 1, 0, 0]);
        Object.defineProperty(f, '__hrpgZoom', { value: p, configurable: true, writable: true });
        return p;
    }
    function shrink(S, r, w, h) {
        var from = S.canvas, x = r.x, y = r.y, cw = r.w, ch = r.h, T, k = 0;
        do {
            var nw = Math.max(w, Math.ceil(cw / 2)), nh = Math.max(h, Math.ceil(ch / 2));
            T = scratch('small' + (k++ & 1), nw, nh);
            plain(T.ctx);
            T.ctx.clearRect(0, 0, nw, nh);
            T.ctx.drawImage(from, x, y, cw, ch, 0, 0, nw, nh);
            from = T.canvas; x = y = 0; cw = nw; ch = nh;
        } while (cw > w || ch > h);
        T.opaque = S.opaque;
        return T;
    }
    function mean(from, name, p, list, under) {
        var T = scratch(name, p.w, p.h);
        plain(T.ctx);
        T.ctx.clearRect(0, 0, p.w, p.h);
        T.opaque = from.opaque;
        if (under && from.opaque) T.ctx.drawImage(from.canvas, 0, 0, p.w, p.h, 0, 0, p.w, p.h);
        for (var i = 0; i < list.length; i++) {
            T.ctx.globalAlpha = 1 / (i + 1);
            if (!from.opaque && i) {
                // With empty parts: first less of what is there, then the new part.
                T.ctx.globalCompositeOperation = 'destination-out';
                T.ctx.fillStyle = '#000000';
                T.ctx.fillRect(0, 0, p.w, p.h);
                T.ctx.globalCompositeOperation = 'lighter';
            }
            mesh(T.ctx, from.canvas, list[i]);
        }
        plain(T.ctx);
        return T;
    }
    function zoom(S, r, f) {
        var p = zoomPlan(f, r), T = shrink(S, r, p.w, p.h);
        if (p.fine.length) T = mean(T, T === pool.small0 ? 'small1' : 'small0', p, p.fine, true);
        T = mean(T, T === pool.small0 ? 'small1' : 'small0', p, p.coarse, true);
        if (p.mix) {
            T.ctx.globalCompositeOperation = 'destination-in';
            mesh(T.ctx, ramp(), p.mix);
            plain(T.ctx);
        }
        if (!S.opaque) {
            S.ctx.globalCompositeOperation = 'destination-out';
            inBox(S.ctx, r, function() { S.ctx.globalCompositeOperation = 'destination-out'; mesh(S.ctx, ramp(), p.cut); });
            S.ctx.globalCompositeOperation = 'lighter';
        }
        S.ctx.drawImage(T.canvas, 0, 0, p.w, p.h, r.x, r.y, r.w, r.h);
        plain(S.ctx);
    }

    // ---- motion blur (MotionBlurFilter) -------------------------------------
    // The picture and `kernelSize - 1` shifted copies, averaged. Copies less
    // than about two pixels apart are drawn as one, halfway: filtering does the rest.
    function velocity(f) { return xy(f.velocity || f._velocity); }
    function motion(S, r, f) {
        var v = velocity(f), k = (f.kernelSize || 5) - 1, len = Math.sqrt(v[0] * v[0] + v[1] * v[1]), at = [0], i;
        if (!len || k < 1) return;
        for (i = 0; i < k; i++) at.push(i / k - 0.5 - (f.offset || 0) / len);
        at.sort(function(a, b) { return a - b; });
        var n = Math.min(at.length, Math.ceil(len / 3) + 1), groups = [];
        for (i = 0; i < n; i++) {
            var g = at.slice(Math.round(at.length * i / n), Math.round(at.length * (i + 1) / n));
            groups.push({ d: g.reduce(function(a, b) { return a + b; }, 0) / g.length, w: g.length });
        }
        // First the one nearest to the picture itself: it leaves the thinnest border.
        groups.sort(function(a, b) { return Math.abs(a.d) - Math.abs(b.d); });
        var T = copyOf('copy', S, r), total = 0;
        if (!S.opaque) wipe(S, r);
        S.ctx.globalCompositeOperation = S.opaque ? 'source-over' : 'lighter';
        groups.forEach(function(g) {
            total += g.w;
            var u0 = g.d * v[0], v0 = g.d * v[1], u1 = u0 + r.w, v1 = v0 + r.h;
            S.ctx.globalAlpha = S.opaque ? g.w / total : g.w / at.length;
            mesh(S.ctx, T.canvas, quad(r.x, r.y, r.x + r.w, r.y + r.h, [u0, v0, u1, v0, u0, v1, u1, v1]));
        });
        plain(S.ctx);
    }

    // ---- twist (TwistFilter) ------------------------------------------------
    function twist(S, r, f) {
        var c = xy(f.offset), far = f.radius, angle = f.angle, b = around(c[0], c[1], far, r);
        if (!(b.w > 0 && b.h > 0)) return;
        // Rings so close that a straight line between two of them is at most a pixel off.
        var R = [0], A = [angle], least = far / 60;
        for (var d = 0; d < far;) {
            d = Math.min(far, d + Math.max(least, Math.min(far / 6, Math.sqrt(8 / Math.max(d, 8)) * far / (2 * (1 - d / far) * Math.abs(angle) + 0.01))));
            R.push(d); A.push(Math.pow(1 - d / far, 2) * angle);
        }
        var T = copyOf('copy', S, b), whole = [1, 1, 0, 0];
        inBox(S.ctx, b, function() {
            // What turns in from outside the picture is empty there.
            S.ctx.globalCompositeOperation = S.opaque ? 'source-over' : 'destination-out';
            if (!S.opaque || b.w < far * 2 || b.h < far * 2)
                mesh(S.ctx, ramp(), rings(c[0], c[1], [0, far], null, null, [1, 1], 48, whole));
            S.ctx.globalCompositeOperation = 'source-over';
            mesh(S.ctx, T.canvas, rings(c[0], c[1], R, R, A, null, 48, whole, [1, 1, -b.x, -b.y]));
        });
    }

    // ---- shock wave (ShockwaveFilter) ---------------------------------------
    function waveNow(f) {
        var at = (f.time || 0) * f.speed, fade = f.radius > 0 ? 1 - Math.pow(at / f.radius, 2) : 1;
        return { at: at, half: f.wavelength / 2, fade: Math.max(0, fade) };
    }
    function shock(S, r, f) {
        var w = waveNow(f), c = xy(f.center), cx = c[0] + r.frame.x, cy = c[1] + r.frame.y;
        var b = around(cx, cy, w.at + w.half, r), R = [], K = [], M = [], glow = (f.brightness - 1) * w.fade;
        if (!(b.w > 0 && b.h > 0) || w.at - w.half > reach(cx, cy, r)) return;
        for (var i = 0; i <= 16; i++) {
            var x = i / 8 - 1, d = w.at + x * w.half, p = 1 - x * x;
            if (d < 0) { if (i < 16 && w.at + (x + 0.125) * w.half > 0) { x = -w.at / w.half; d = 0; p = 1 - x * x; } else continue; }
            R.push(d); M.push(Math.min(1, Math.abs(glow)) * p);
            K.push(d + 1.25 * Math.sin(x * Math.PI) * p * f.amplitude * w.fade);
        }
        var T = copyOf('copy', S, b), whole = [1, 1, 0, 0], shift = [1, 1, -b.x, -b.y];
        inBox(S.ctx, b, function() {
            if (f.amplitude) {
                if (!S.opaque) {
                    S.ctx.globalCompositeOperation = 'destination-out';
                    mesh(S.ctx, ramp(), rings(cx, cy, [R[0], R[R.length - 1]], null, null, [1, 1], 64, whole));
                    S.ctx.globalCompositeOperation = 'source-over';
                }
                mesh(S.ctx, T.canvas, rings(cx, cy, R, K, null, null, 64, whole, shift));
            }
            if (Math.abs(glow) < 0.004) return;
            if (glow < 0) {
                S.ctx.globalCompositeOperation = 'source-atop';
                mesh(S.ctx, ramp(), rings(cx, cy, R, null, null, M, 64, whole));
                return;
            }
            // Brighter: the ring once more, as strong as it glows, on top of itself.
            T = copyOf('copy', S, b);
            T.ctx.globalCompositeOperation = 'destination-in';
            mesh(T.ctx, ramp(), rings(cx, cy, R.concat(R[R.length - 1] + b.w + b.h), null, null, M.concat(0), 64, shift));
            if (R[0] > 0) mesh(T.ctx, ramp(), rings(cx, cy, [0, R[0]], null, null, [0, 0], 64, shift));
            S.ctx.globalCompositeOperation = 'lighter';
            S.ctx.drawImage(T.canvas, 0, 0, b.w, b.h, b.x, b.y, b.w, b.h);
        });
    }

    // ---- reflection (ReflectionFilter) --------------------------------------
    function reflection(S, r, f) {
        var F = r.frame, edge = f.boundary * F.h, y0 = Math.max(r.y, F.y + edge), y1 = r.y + r.h, x1 = r.x + r.w;
        if (!(y1 > y0)) return;
        var am = xy(f.amplitude), wl = xy(f.waveLength), al = xy(f.alpha), under = F.h - edge + 0.0001 * F.h;
        var waves = am[0] || am[1], n = waves ? Math.max(1, Math.ceil((y1 - y0) / 4)) : 1, v = new Float32Array(n * 24);
        var T = copyOf('copy', S, r), b = { x: r.x, y: y0, w: r.w, h: y1 - y0 };
        function row(y) {
            var at = y - F.y, k = (at - edge) / under, u = 2 * edge - at;
            var a = am[0] + (am[1] - am[0]) * k, len = wl[0] + (wl[1] - wl[0]) * k;
            return [waves ? Math.cos(u * 6.28 / len - (f.time || 0)) * a : 0, (f.mirror === false ? at : u) + F.y - r.y];
        }
        for (var i = 0; i < n; i++) {
            var t = y0 + (y1 - y0) * i / n, u = y0 + (y1 - y0) * (i + 1) / n, p = row(t), q = row(u);
            v.set(quad(r.x, t, x1, u, [p[0], p[1], p[0] + r.w, p[1], q[0], q[1], q[0] + r.w, q[1]]), i * 24);
        }
        // Black where the picture has nothing to show; thinner with `alpha`.
        function level(y) {
            var a = al[0] + (al[1] - al[0]) * (y - F.y - edge) / under;
            return Math.max(0, Math.min(1, S.opaque ? 1 - a : a)) * 255 + 0.5;
        }
        wipe(S, b);
        // Waves leave a gap at the sides: the still reflection shows there.
        if (waves && S.opaque) {
            var e0 = row(y0)[1], e1 = row(y1)[1];
            mesh(S.ctx, T.canvas, quad(r.x, y0, x1, y1, [0, e0, r.w, e0, 0, e1, r.w, e1]));
        }
        mesh(S.ctx, T.canvas, v);
        if (al[0] === 1 && al[1] === 1) return;
        S.ctx.globalCompositeOperation = S.opaque ? 'source-over' : 'destination-in';
        mesh(S.ctx, ramp(), quad(r.x, y0, x1, y1, [level(y0), 2, level(y0), 2, level(y1), 2, level(y1), 2]));
        plain(S.ctx);
    }

    // ---- large pixels (PixelateFilter) --------------------------------------
    function sizeOf(f) { return typeof f.size === 'number' ? [f.size, f.size] : xy(f.size); }
    function pixels(S, r, f) {
        var s = sizeOf(f), sx = Math.max(1, s[0]), sy = Math.max(1, s[1]);
        // Each one shows the point at its top left corner.
        var i0 = Math.floor(r.x / sx), j0 = Math.floor(r.y / sy);
        var w = Math.ceil((r.x + r.w) / sx) - i0, h = Math.ceil((r.y + r.h) / sy) - j0, T = scratch('copy', w, h);
        plain(T.ctx);
        // A little inside, so that the first row and column lie on the picture.
        var u0 = (i0 - 0.5) * sx + 0.02, v0 = (j0 - 0.5) * sy + 0.02, u1 = u0 + w * sx, v1 = v0 + h * sy;
        T.ctx.globalCompositeOperation = 'copy';
        mesh(T.ctx, S.canvas, quad(0, 0, w, h, [u0, v0, u1, v0, u0, v1, u1, v1]));
        inBox(S.ctx, r, function() {
            if (!S.opaque) wipe(S, r);
            S.ctx.imageSmoothingEnabled = false;
            S.ctx.drawImage(T.canvas, 0, 0, w, h, i0 * sx, j0 * sy, w * sx, h * sy);
        });
    }

    // ---- the filters --------------------------------------------------------
    function bloomCut(f) { return f.threshold > 0.15 ? Math.min(0.9, f.threshold) : 0; }
    function zero(p) { p = xy(p); return p[0] === 0 && p[1] === 0; }
    // Filters whose present values change nothing. Games keep them on all the
    // time and turn them up for a moment (OMORI: a blur and a bloom at 0).
    var idle = {
        blur: function(f) { return passDeviation(f.blurXFilter) < 0.4 && passDeviation(f.blurYFilter) < 0.4; },
        kawase: function(f) { return f._blur === 0 || kawaseDeviation(f) < 0.4; },
        noise: function(f) { return !(f.noise > 0); },
        glitch: function(f) { return f.offset === 0 && zero(f.red) && zero(f.green) && zero(f.blue); },
        split: function(f) { return zero(f.red) && zero(f.green) && zero(f.blue); },
        bloom: function(f) { return f.brightness >= 1 && !(f.bloomScale / (1 - bloomCut(f)) > 0.01); },
        adjust: function(f) {
            if (!(window.__hrpgFlags && window.__hrpgFlags.noRuntimeZeroAlloc) &&
                Math.abs(f.saturation - 1) < 0.001 && Math.abs(f.contrast - 1) < 0.001 &&
                Math.abs(f.alpha - 1) < 0.002 &&
                Math.abs(f.red * f.brightness - 1) < 0.001 &&
                Math.abs(f.green * f.brightness - 1) < 0.001 &&
                Math.abs(f.blue * f.brightness - 1) < 0.001) return true;
            return isSame(matrices.adjust(f));
        },
        matrix: function(f) { return isSame(matrices.matrix(f)); },
        over: function(f) { return isSame(matrices.over(f)); },
        alpha: function(f) { return isSame(matrices.alpha(f)); },
        rays: function(f) { return f.strength !== undefined && !(f.strength > 0.002); },
        zoom: function(f) { return Math.abs(f.strength || 0) < 0.001; },
        motion: function(f) { return zero(velocity(f)); },
        twist: function(f) { return !f.angle || !(f.radius > 0); },
        shock: function(f) {
            return !(f.wavelength > 0) || !(waveNow(f).fade > 0) || (!f.amplitude && Math.abs(f.brightness - 1) < 0.004);
        },
        pixels: function(f) { var s = sizeOf(f); return s[0] <= 1 && s[1] <= 1; },
        film: function(f) {
            return !(f.sepia > 0 || (f.noise > 0 && f.noiseSize > 0) || (f.vignetting > 0 && f.vignettingAlpha > 0) ||
                     (f.scratchDensity > f.seed && f.scratch));
        }
    };
    var draw = {
        color: function(S, r, f) {
            var c = colorOf(f);
            // The whole canvas: only that is recoloured in place by the GPU.
            if (toned(c)) tint(S.ctx, S.canvas, 0, 0, S.canvas.width, S.canvas.height, c);
            dim(S, r, c.l / 255);
        },
        blur: function(S, r, f) { blur(S, r, passDeviation(f.blurXFilter), passDeviation(f.blurYFilter)); },
        kawase: function(S, r, f) { var d = f._blur === 0 ? 0 : kawaseDeviation(f); blur(S, r, d, d); },
        noise: function(S, r, f) { noise(S, r, f.noise, f.seed); },
        tv: tv,
        film: film,
        rays: rays,
        zoom: zoom,
        motion: motion,
        twist: twist,
        shock: shock,
        reflection: reflection,
        pixels: pixels,
        glitch: glitch,
        split: function(S, r, f) { shift(S, r, [{ y: 0, h: r.h, dx: 0, dy: 0 }], [xy(f.red), xy(f.green), xy(f.blue)], 0); },
        bloom: function(S, r, f) {
            var cut = bloomCut(f), glow = f.bloomScale / (1 - cut);
            if (!(glow > 0.01)) { dim(S, r, f.brightness); return; }
            var d = Math.max(0.6, kawaseDeviation(f._blurFilter)), B = blurred(S, r, d, d), x = B.canvas.getContext('2d');
            if (cut) {
                // Only bright parts glow.
                x.globalCompositeOperation = '__hrpg-subtract';
                var v = Math.round(cut * 255);
                x.fillStyle = 'rgb(' + v + ',' + v + ',' + v + ')';
                x.fillRect(0, 0, B.w, B.h);
                plain(x);
            }
            dim(S, r, f.brightness);
            S.ctx.globalCompositeOperation = 'lighter';
            for (var a = glow; a > 0.01; a -= 1) {
                S.ctx.globalAlpha = Math.min(1, a);
                S.ctx.drawImage(B.canvas, 0, 0, B.w, B.h, r.x, r.y, r.w, r.h);
            }
            plain(S.ctx);
        },
        // Sharp along the line start-end, blurred away from it. The blurred
        // picture is laid over in bands of growing strength.
        tilt: function(S, r, f) {
            var a = f.start, b = f.end, d = Math.abs(f.blur) * 0.41;
            if (!a || !b || d < 0.4 || !(f.gradientBlur > 0)) return;
            var across = Math.abs(b.x - a.x) < Math.abs(b.y - a.y);   // a vertical line: bands are columns
            var B = blurred(S, r, d, d), T = scratch('copy', r.w, r.h), len = across ? r.w : r.h, mid = across ? (a.x + b.x) / 2 : (a.y + b.y) / 2;
            plain(T.ctx);
            T.ctx.clearRect(0, 0, r.w, r.h);
            T.ctx.drawImage(B.canvas, 0, 0, B.w, B.h, 0, 0, r.w, r.h);
            for (var i = 0, n = Math.ceil(len / 8); i < n; i++) {
                var p0 = Math.round(len * i / n), p1 = Math.round(len * (i + 1) / n);
                var t = Math.min(1, Math.abs((p0 + p1) / 2 - mid) / f.gradientBlur);
                S.ctx.globalAlpha = t * t * (3 - 2 * t);
                if (across) S.ctx.drawImage(T.canvas, p0, 0, p1 - p0, r.h, r.x + p0, r.y, p1 - p0, r.h);
                else S.ctx.drawImage(T.canvas, 0, p0, r.w, p1 - p0, r.x, r.y + p0, r.w, p1 - p0);
            }
            S.ctx.globalAlpha = 1;
        },
        // Waves from the displacement picture's own rows, one band each.
        waves: function(S, r, f) {
            var m = f.maskSprite, map = m && waveMap(m), list = [], step = 6;
            if (!map) return;
            var sy = Math.abs(m.scale.y) || 1, sx = f.scale.x, oy = (m.worldTransform && m.worldTransform.ty) || m.y || 0;
            for (var y = 0; y < r.h; y += step) {
                var p = Math.floor((y + r.y - oy) / sy) % map.length;
                list.push({ y: y, h: Math.min(step, r.h - y), dx: -(map[p < 0 ? p + map.length : p] - 0.5) * sx, dy: 0 });
            }
            shift(S, r, list, [[0, 0], [0, 0], [0, 0]], 1);
        }
    };
    function waveMap(sprite) {
        var bt = sprite.texture && sprite.texture.baseTexture, src = bt && (bt.source || (bt.resource && bt.resource.source));
        if (!src || !(src.width > 1)) return null;
        if (src.__hrpgWaves) return src.__hrpgWaves;
        var c = document.createElement('canvas');
        c.width = 1; c.height = Math.min(1024, src.height);
        var x = c.getContext('2d');
        x.drawImage(src, src.width >> 1, 0, 1, c.height, 0, 0, 1, c.height);
        var d = x.getImageData(0, 0, 1, c.height).data, m = new Float32Array(c.height);
        for (var i = 0; i < m.length; i++) m[i] = d[i * 4] / 255;
        return (src.__hrpgWaves = m);
    }
    // Plugins bring their own copies of pixi-filters: known by their fields.
    function kindOf(f) {
        var u = f.uniforms || {};
        if (typeof f.setColorTone === 'function' && u.colorTone) return 'color';
        if (f.blurXFilter && f.blurYFilter) return 'blur';
        if (f._extractFilter && f._blurFilter) return 'bloom';
        if (f._sizes && f._offsets) return 'glitch';
        if (f._kernels) return 'kawase';
        if (f.gain !== undefined && f.lacunarity !== undefined) return 'rays';
        if (f.innerRadius !== undefined && f.strength !== undefined && f.center) return 'zoom';
        if (f.amplitude !== undefined && f.wavelength !== undefined && f.speed !== undefined) return 'shock';
        if (f.boundary !== undefined && f.waveLength && f.amplitude) return 'reflection';
        if (f.kernelSize !== undefined && (f.velocity || f._velocity)) return 'motion';
        if (f.offset && typeof f.offset === 'object' && f.angle !== undefined && f.radius !== undefined && u.angle !== undefined) return 'twist';
        if (u.m && u.m.length === 20) return 'matrix';
        if (f.tiltShiftXFilter) return 'tilt';
        if (f.maskSprite && f.scale) return 'waves';
        if (f.lineContrast !== undefined) return 'tv';
        if (f.sepia !== undefined && f.scratchDensity !== undefined) return 'film';
        if (f.saturation !== undefined && f.contrast !== undefined && f.gamma !== undefined) return 'adjust';
        if (typeof f.noise === 'number' && f.sepia === undefined) return 'noise';
        if (f.red && f.green && f.blue && typeof f.red === 'object' && f.gamma === undefined) return 'split';
        var name = nameOf(f);
        // These two have little to tell them by: all their settings.
        var own = Object.keys(u).filter(function(k) { return !OF_PIXI.test(k); }).sort().join();
        if ((own === 'color' || own === 'alpha,color') && f.color !== undefined) return 'over';
        if (own === 'size' && f.size !== undefined) return 'pixels';
        if (name === 'AlphaFilter' || name === 'VoidFilter') return 'alpha';
        return '';
    }
    var OF_PIXI = /^(uSampler|filterArea|filterClamp)$/;
    // The class's name in PIXI.filters: plugins' own code is often shortened.
    function nameOf(f) {
        var c = f.constructor, all = PIXI.filters || {};
        for (var k in all) if (all[k] === c) return k;
        return (c && c.name) || 'a filter';
    }
    // Every other filter leaves its object as it is: said once, for reports.
    var said = {};
    function notDrawn(f) {
        var name = nameOf(f), u = Object.keys(f.uniforms || {}).filter(function(k) { return !OF_PIXI.test(k); });
        if (name.length < 3 || name === 'Filter' || name === 'Object') name = 'a filter with ' + (u.join(', ') || 'no settings');
        if (said[name]) return;
        said[name] = true;
        console.log('[filters] not drawn here: ' + name);
    }
    // window.__hrpgFiltersOff = 'rays,zoom': leaves these out.
    var off = {};
    String(window.__hrpgFiltersOff || '').split(',').forEach(function(k) { if (k) off[k] = true; });
    var kinds = typeof WeakMap === 'function' ? new WeakMap() : null;
    function kind(f) {
        var k = kinds && kinds.get(f);
        if (k === undefined || k === null) {
            k = kindOf(f);
            if (off[k]) k = '';
            if (!k) notDrawn(f);
            if (kinds) kinds.set(f, k);
        }
        return k;
    }
    function active(f) {
        if (!f || f.enabled === false) return false;
        var k = kind(f);
        if (matrices[k]) return !idle[k](f);
        if (k !== 'color') return k !== '';
        var c = colorOf(f);
        return toned(c) || c.l < 255;
    }
    // Filter Controller's names of the effects drawn here.
    var NAMES = { blur: 1, noise: 1, glitch: 1, crt: 1, rgbsplit: 1, bloom: 1, tiltshift: 1, displacement: 1,
                  'displacement-w': 1, oldfilm: 1, adjustment: 1, godray: 1, 'godray-np': 1, zoomblur: 1, motionblur: 1,
                  twist: 1, shockwave: 1, 'reflection-m': 1, 'reflection-w': 1, pixelate: 1 };
    window.__hrpgFilterNames = NAMES;
    window.__hrpgAnyFilterDrawn = function(controllers) {
        var any = false;
        if (controllers && controllers.size) controllers.forEach(function(c) { if (NAMES[c._filterType]) any = true; });
        return any;
    };

    // ---- drawing an object with filters -------------------------------------
    // What it draws is all there is below it: rework the target itself.
    function fillsScreen(o) {
        if (typeof Scene_Base !== 'undefined' && o instanceof Scene_Base) return true;
        if (typeof Spriteset_Base === 'undefined') return false;
        if (o instanceof Spriteset_Base || (o.parent instanceof Spriteset_Base && o === o.parent._baseSprite)) return true;
        return isWholeMap(o);
    }
    // The map's tiles and characters, with only the black screen below them.
    function isWholeMap(o) {
        var base = o.parent, set = base && base.parent;
        if (!set || o !== set._tilemap || !(set instanceof Spriteset_Base) || base !== set._baseSprite || window.__hrpgMapFilterLayer) return false;
        if (o.worldAlpha < 1 || !set._blackScreen || !set._blackScreen.visible || (o.filterArea && (o.filterArea.x > 0 || o.filterArea.y > 0))) return false;
        for (var i = 0, black = false; i < base.children.length; i++) {
            var c = base.children[i];
            if (c === o) return black;
            if (c === set._blackScreen) black = true;
            else if (c.visible && c.worldAlpha > 0 && !(c === set._parallax && typeof $gameMap !== 'undefined' && !$gameMap.parallaxName())) return false;
        }
        return false;
    }
    function flush() { if (window.__hrpgDrawFlush) window.__hrpgDrawFlush(); }
    function stockRender(o, renderer) {
        var rc = Object.getPrototypeOf(o).renderCanvas;
        var walk = window.__hrpgWalkFast, B = walk && walk.drawBatch;
        // Same rule as the walker: an unknown renderer gets no batching.
        if (B && B.depth > 0 && rc !== PIXI.Container.prototype.renderCanvas && !rc.__hrpgBatchSafe) {
            flush();
            B.paused++;
            try { rc.call(o, renderer); } finally { B.paused--; }
        } else rc.call(o, renderer);
    }
    // The area the shaders work on: they count from its corner. Pixi 4 widens it
    // by the first filter's padding after cutting it to the screen, Pixi 5 before.
    var PIXI4 = parseInt(PIXI.VERSION || '4', 10) < 5;
    function frameOf(b, filters, W, H) {
        var pad = (filters[0].padding || 0) | 0, before = PIXI4 ? 0 : pad, after = PIXI4 ? pad : 0;
        var x0 = Math.max(0, Math.floor(b.x) - before), y0 = Math.max(0, Math.floor(b.y) - before);
        var x1 = Math.min(W, Math.floor(b.x) + Math.floor(b.width) + before), y1 = Math.min(H, Math.floor(b.y) + Math.floor(b.height) + before);
        return { x: x0 - after, y: y0 - after, w: Math.max(1, x1 - x0 + 2 * after), h: Math.max(1, y1 - y0 + 2 * after) };
    }
    // Draws the object alone on its own canvas.
    function onLayer(o, renderer, real, W, H) {
        depth++;
        var S = scratch('layer' + depth, W, H);
        plain(S.ctx);
        S.ctx.clearRect(0, 0, W, H);
        renderer.context = S.ctx;
        renderer._activeBlendMode = -1;
        try { stockRender(o, renderer); flush(); }
        finally { renderer.context = real; renderer._activeBlendMode = -1; depth--; }
        return S;
    }
    function filteredRender(renderer) {
        var all = this.__hrpgFilters, list = null;
        if (all && renderer.context && !window.__hrpgNoCanvasFilters)
            for (var i = 0; i < all.length; i++) if (active(all[i])) (list || (list = [])).push(all[i]);
        if (!list) return stockRender(this, renderer);
        if (!this.visible || this.worldAlpha <= 0 || !this.renderable) return;
        var real = renderer.context, view = real.canvas || renderer.view, W = view.width, H = view.height;
        var whole = fillsScreen(this), r = { x: 0, y: 0, w: W, h: H, width: W, height: H }, S, m = null;
        if (whole) {
            // On its own layer an idle filter still clips and blends; here it does nothing.
            list = list.filter(function(f) { var no = idle[kind(f)]; return !no || !no(f); });
            r.frame = frameOf(r, all, W, H);
            m = takeMatrix(list, false);
            if (m && !isSame(m)) {
                // Recoloured on its way to the screen: one draw instead of two.
                flush();
                S = onLayer(this, renderer, real, W, H);
                real.save();
                plain(real);
                real.__hrpgMatrixBlit(S.canvas, 0, 0, W, H, 0, 0, W, H, onBlack(m));
                real.restore();
            } else {
                stockRender(this, renderer);
                if (list.length) flush();
            }
            if (!list.length) return;
            S = { canvas: view, ctx: real, opaque: true };
        } else {
            var b = this.filterArea || this.getBounds(), pad = 0;
            for (i = 0; i < list.length; i++) pad = Math.max(pad, kind(list[i]) === 'color' ? 0 : list[i].padding || 0);
            if (this.filterArea) pad = 0;
            r.x = Math.max(0, Math.floor(b.x - pad)); r.y = Math.max(0, Math.floor(b.y - pad));
            r.w = Math.min(W, Math.ceil(b.x + b.width + pad)) - r.x;
            r.h = Math.min(H, Math.ceil(b.y + b.height + pad)) - r.y;
            if (!(r.w > 0 && r.h > 0)) return;
            r.frame = frameOf(b, all, W, H);
            var modes = renderer.blendModes, mode = modes && modes[list[list.length - 1].blendMode];
            // Colours last: changed while the layer is laid down.
            if (!mode || mode === 'source-over' || mode === 'lighter') m = takeMatrix(list, true);
            flush();
            S = onLayer(this, renderer, real, W, H);
        }
        S.ctx.save();
        for (i = 0; i < list.length; i++) {
            plain(S.ctx);
            var k = kind(list[i]);
            if (matrices[k]) recolour(S, r, matrices[k](list[i]));
            else if (!idle[k] || !idle[k](list[i])) draw[k](S, r, list[i]);
        }
        S.ctx.restore();
        if (whole) return;
        real.save();
        plain(real);
        if (mode) real.globalCompositeOperation = mode;
        if (m) real.__hrpgMatrixBlit(S.canvas, r.x, r.y, r.w, r.h, r.x, r.y, r.w, r.h, m);
        else real.drawImage(S.canvas, r.x, r.y, r.w, r.h, r.x, r.y, r.w, r.h);
        real.restore();
    }
    var depth = 0;
    // Flushes batched draws itself before touching the context.
    filteredRender.__hrpgBatchSafe = true;
    function hook(o) { if (o.renderCanvas !== filteredRender) o.renderCanvas = filteredRender; }
    function unhook(o) { if (o.renderCanvas === filteredRender) delete o.renderCanvas; }

    // Pixi 4 keeps the list in _filters behind an accessor, and plugins write
    // that field too; Pixi 5 has a plain field, often pushed to.
    var DO = PIXI.DisplayObject.prototype;
    Object.defineProperty(DO, Object.getOwnPropertyDescriptor(DO, 'filters') ? '_filters' : 'filters', {
        configurable: true, enumerable: true,
        get: function() { return this.__hrpgFilters || null; },
        set: function(v) {
            if (v) { this.__hrpgFilters = v; hook(this); }
            else if (this.__hrpgFilters) { this.__hrpgFilters = null; unhook(this); }
        }
    });

    // ---- MZ sprites with a tone, flash or hue -------------------------------
    // The recoloured frame is kept until the picture or a colour changes.
    if (typeof Sprite === 'function' && Sprite.prototype._updateColorFilter && typeof ColorFilter === 'function') {
        var tintedRender = function(renderer) {
            var bitmap = this._bitmap, tex = this._texture;
            if ((bitmap && bitmap.isReady && !bitmap.isReady()) || !tex || !tex.valid) return;
            var bt = tex.baseTexture, src = bt.source || (bt.resource && bt.resource.source), fr = tex.frame;
            var w = Math.floor(fr.width), h = Math.floor(fr.height);
            if (!src || w <= 0 || h <= 0) return;
            var c = colorOf(this._colorFilter);
            var key = [fr.x, fr.y, w, h, bt.uid, bt.dirtyId, c.hue, c.t.join(), c.b.join(), c.l].join('|');
            var k = this.__hrpgTinted;
            if (!k || k.w !== w || k.h !== h) {
                releaseTinted(this);
                k = this.__hrpgTinted = { w: w, h: h, key: '', canvas: document.createElement('canvas') };
                // Large ones are made big enough for the GPU.
                var big = w * h >= 32768;
                k.canvas.width = big ? Math.max(512, w) : w;
                k.canvas.height = big ? Math.max(512, h) : h;
                k.ctx = k.canvas.getContext('2d');
                k.tex = new PIXI.Texture(new PIXI.BaseTexture(k.canvas, { scaleMode: bt.scaleMode }),
                                         new PIXI.Rectangle(0, 0, w, h));
            }
            if (k.key !== key) {
                k.key = key;
                plain(k.ctx);
                if (c.hue) {
                    k.ctx.clearRect(0, 0, w, h);
                    k.ctx.drawImage(src, fr.x, fr.y, w, h, 0, 0, w, h);
                    k.ctx.__hrpgRotateHue(c.hue);
                    if (toned(c)) tint(k.ctx, k.canvas, 0, 0, k.canvas.width, k.canvas.height, c);
                } else tint(k.ctx, src, fr.x, fr.y, w, h, c);
                dim({ ctx: k.ctx }, { x: 0, y: 0, w: w, h: h }, c.l / 255);
            }
            this._texture = k.tex;
            try { Object.getPrototypeOf(this)._renderCanvas.call(this, renderer); }
            finally { this._texture = tex; }
        };
        var releaseTinted = function(s) {
            var k = s.__hrpgTinted;
            if (!k) return;
            s.__hrpgTinted = null;
            k.tex.destroy(true);
            if (k.canvas.__hrpgRelease) k.canvas.__hrpgRelease();
        };
        var updateColorFilter = Sprite.prototype._updateColorFilter;
        Sprite.prototype._updateColorFilter = function() {
            updateColorFilter.apply(this, arguments);
            var f = this.__hrpgFilters, only = !f || (f.length === 1 && f[0] === this._colorFilter);
            var c = colorOf(this._colorFilter);
            if (!only) { hook(this); delete this._renderCanvas; return; }
            unhook(this);
            if (toned(c) || c.hue || c.l < 255) this._renderCanvas = tintedRender;
            else { delete this._renderCanvas; releaseTinted(this); }
        };
        var destroy = Sprite.prototype.destroy;
        Sprite.prototype.destroy = function() {
            releaseTinted(this);
            return destroy.apply(this, arguments);
        };
    }
    console.log('[filters] canvas filters on');
})();
