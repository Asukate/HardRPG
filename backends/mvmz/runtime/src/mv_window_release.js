// HardRPG: free MV window parts as soon as MV replaces them.
//
// Window._refreshBack/_refreshFrame/_refreshCursor build a new Bitmap every
// time a window moves, changes tone or loads its skin, and drop the old one.
// QuickJS freed the old canvas at once (refcount); V8 keeps it until its next
// full GC. While F&H builds a battle scene that is ~250 dead canvases (window
// sized textures) in one frame, enough to run the Vita out of GPU memory, so
// battlebacks and actors then fail to load.
//
// Only a bitmap this code saw the window make for that part is released, and
// only after the part already shows its replacement, so nothing still drawn
// loses its pixels. A plugin that assigns its own bitmap to a part is left
// alone. Applied at the first Scene_Boot start, after every plugin loaded.
(function() {
    if (typeof Window === 'undefined' || typeof Bitmap === 'undefined') return;
    var stats = window.__hrpgWindowRelease = { released: 0 };

    function preferCpu(bitmap) {
        if (!bitmap || bitmap._url) return;
        if (bitmap.width * bitmap.height > 600000) return;
        var canvas = bitmap.__canvas || bitmap._canvas;
        if (canvas && typeof canvas.__hrpgSetPreferCpu === 'function')
            canvas.__hrpgSetPreferCpu(true);
    }

    // While a scene is released: bitmaps and canvases a global still holds.
    var held = null;
    var lazyParts = null;

    function release(bitmap) {
        if (!bitmap || bitmap._url || bitmap.__hrpgShared) return;
        if (held && (held.has(bitmap) || held.has(bitmap.__canvas || bitmap._canvas))) return;
        if (typeof SceneManager !== 'undefined' && bitmap === SceneManager._backgroundBitmap) return;
        var canvas = bitmap.__canvas || bitmap._canvas;
        if (canvas && !canvas.__hrpgShared && typeof canvas.__hrpgRelease === 'function' && canvas.__hrpgRelease())
            stats.released++;
    }

    function releaseCanvasObj(canvas) {
        if (canvas && !canvas.__hrpgShared && typeof canvas.__hrpgRelease === 'function' && canvas.__hrpgRelease())
            stats.released++;
    }

    function wrapPart(method, spriteKey) {
        var original = Window.prototype[method];
        if (typeof original !== 'function') return;
        Window.prototype[method] = function() {
            var sprite = this[spriteKey];
            var before = sprite && sprite.bitmap;
            window.__hrpgInWinSkin = (window.__hrpgInWinSkin || 0) + 1;
            var result;
            try {
                result = original.apply(this, arguments);
            } finally {
                window.__hrpgInWinSkin--;
            }
            sprite = this[spriteKey];
            var after = sprite && sprite.bitmap;
            if (after && after !== before) {
                // The new bitmap is this part's own until the next refresh.
                if (!after.__hrpgShared) after.__hrpgWindowPart = this;
                if (before && !before.__hrpgShared && before.__hrpgWindowPart === this) {
                    before.__hrpgWindowPart = null;
                    release(before);
                }
            }
            return result;
        };
    }

    // The bitmaps a display object made for itself: a window's parts and
    // contents, a tilemap's layers, a light mask.
    function ownBitmaps(node) {
        var out = node._isWindow ? [
            node._windowBackSprite && node._windowBackSprite.bitmap,
            node._windowFrameSprite && node._windowFrameSprite.bitmap,
            node._windowCursorSprite && node._windowCursorSprite.bitmap,
            node._backSprite && node._backSprite.bitmap,
            node._frameSprite && node._frameSprite.bitmap,
            node._cursorSprite && node._cursorSprite.bitmap,
            node._windowContentsSprite ? node._windowContentsSprite.bitmap : node.contents,
            node.contentsBack
        ] : [];
        out.push(node._lowerBitmap, node._upperBitmap, node._maskBitmap);
        return out.filter(Boolean);
    }

    function releaseNode(node) {
        if (lazyParts && node && node.__hrpgPartsDirty) lazyParts.forget(node);
        ownBitmaps(node).forEach(release);
        if (node._canvas && node._tintTexture) {
            releaseCanvasObj(node._canvas);
            node._canvas = null;
            node._context = null;
            node._tintTexture = null;
        }
        if (node._canvasPattern && node._canvasPattern.__patternSource) {
            releaseCanvasObj(node._canvasPattern.__patternSource);
            node._canvasPattern = null;
        }
    }

    function walkScene(node, depth, seen, visit) {
        if (!node || depth > 8 || node.__hrpgStashed || seen.has(node)) return;
        seen.add(node);
        visit(node);
        var ch = node.children;
        if (ch && ch.length) {
            for (var i = 0; i < ch.length; i++) walkScene(ch[i], depth + 1, seen, visit);
        }
        // Scene_Map.terminate() calls removeChild() on _spriteset, _windowLayer,
        // _mapNameWindow, and _fadeSprite before detachReservation() runs, so
        // walking scene.children alone misses the largest Tilemap/Lightmask
        // canvases. Inspect scene-owned display-object fields at root depth too.
        if (depth === 0) {
            var keys = Object.keys(node);
            for (var k = 0; k < keys.length; k++) {
                var key = keys[k];
                if (key === 'parent' || key === '_parent' || key === 'children') continue;
                var val = node[key];
                if (!val || typeof val !== 'object') continue;
                if (val._isWindow || Array.isArray(val.children) ||
                    val._lowerBitmap || val._upperBitmap || val._maskBitmap) {
                    walkScene(val, 1, seen, visit);
                }
            }
        }
    }

    function releaseSceneTree(node, depth) {
        walkScene(node, depth, new Set(), releaseNode);
    }

    var bigTables = typeof WeakSet === 'function' ? new WeakSet() : null;
    // Pictures a plugin keeps for later: in $gameTemp and the like, directly or
    // in a list there, or in a global of its own.
    function heldByGlobals() {
        var out = new Set();
        function add(v) {
            if (v instanceof Bitmap) { out.add(v); out.add(v.__canvas || v._canvas); }
            else if (typeof v.getContext === 'function') out.add(v);
            else return false;
            return true;
        }
        function look(o, depth) {
            // Tables of texts, thousands of names each: listing them only to
            // leave them out was most of the cost of every scene change.
            if (bigTables && bigTables.has(o)) return;
            if (typeof __hrpgIsLazyDict === 'function' && __hrpgIsLazyDict(o)) return;
            if (Array.isArray(o) && o.length <= 500) {
                for (var n = 0; n < o.length; n++) if (o[n] && typeof o[n] === 'object') field(o[n], depth);
                return;
            }
            var keys = Object.keys(o);
            if (keys.length > 500) {
                // Not looked into, whatever it holds. Remembered unless it is
                // a list of pictures, which may get shorter.
                if (bigTables && ![keys[0], keys[keys.length >> 1], keys[keys.length - 1]].some(function(k) {
                    var d = Object.getOwnPropertyDescriptor(o, k), v = d && d.value;
                    return v && typeof v === 'object' && (v instanceof Bitmap || typeof v.getContext === 'function');
                })) bigTables.add(o);
                return;
            }
            for (var i = 0; i < keys.length; i++) {
                var d = Object.getOwnPropertyDescriptor(o, keys[i]), v = d && d.value;
                if (v && typeof v === 'object') field(v, depth);
            }
        }
        function field(v, depth) {
            if (add(v) || depth <= 0) return;
            var proto = Object.getPrototypeOf(v);
            if (Array.isArray(v) || proto === Object.prototype || proto === null) look(v, depth - 1);
        }
        Object.keys(window).forEach(function(name) {
            var d = Object.getOwnPropertyDescriptor(window, name), v = d && d.value;
            if (!v || (typeof v !== 'object' && !/Manager$|^Graphics$/.test(name))) return;
            if (typeof v === 'object' && add(v)) return;
            if (/^\$game|Manager$|^Graphics$/.test(name)) look(v, 1);
            else if (Object.getPrototypeOf(v) === Object.prototype && !/^\$data/.test(name)) look(v, 0);
        });
        return out;
    }

    // A scene that destroys its display objects while it ends (some games'
    // Scene_Map.terminate, some plugins) leaves nothing to walk afterwards:
    // note what they own before, and free it once they are destroyed. Pixi
    // clears `transform` in destroy(), and such an object cannot be drawn again.
    var leaving = null;
    function noteLeavingScene(scene) {
        var owned = [];
        walkScene(scene, 0, new Set(), function(node) {
            var bitmaps = ownBitmaps(node);
            for (var i = 0; i < bitmaps.length; i++) {
                var b = bitmaps[i];
                // Of a window only what it was seen to make: a plugin can give it
                // a bitmap that is also shown elsewhere.
                if (!node._isWindow || b.__hrpgWindowPart === node || b.__hrpgWindowContents === node ||
                    b.__hrpgWindowContentsBack === node) owned.push(node, b);
            }
        });
        leaving = { scene: scene, owned: owned };
    }
    function releaseDestroyed(scene) {
        var owned = leaving && leaving.scene === scene ? leaving.owned : [];
        leaving = null;
        for (var i = 0; i < owned.length; i += 2) {
            var canvas = owned[i + 1].__canvas || owned[i + 1]._canvas;
            if (owned[i].transform === null && canvas && canvas.width > 1) release(owned[i + 1]);
        }
    }

    // A menu keeps a picture of the map behind it. An event that shows a picture and opens a menu a
    // few frames later (Kana.exe: 10 frames, then black text on what should be a white picture) counts
    // on a PC having loaded it by then. Here the map stays for as long as such a picture loads, 1.5 s at most.
    function installPictureWait() {
        if (typeof SceneManager === 'undefined' || typeof SceneManager.isCurrentSceneBusy !== 'function' ||
            typeof Scene_Map !== 'function' || typeof Scene_MenuBase !== 'function') return;
        var loading = function(scene) {
            var box = scene._spriteset && scene._spriteset._pictureContainer;
            var list = box && box.children || [];
            for (var i = 0; i < list.length; i++) {
                var c = list[i], b = c.bitmap || c._bitmap;
                if (c.visible && c.opacity > 0 && b && typeof b.isReady === 'function' && !b.isReady() &&
                    !(typeof b.isError === 'function' && b.isError())) return true;
            }
            return false;
        };
        var waiting = null, since = 0, after = 0;
        var busy = SceneManager.isCurrentSceneBusy;
        SceneManager.isCurrentSceneBusy = function() {
            var r = busy.apply(this, arguments);
            if (r || !this._scene || !(this._nextScene instanceof Scene_MenuBase) ||
                !(this._scene instanceof Scene_Map) || window.__hrpgNoPictureWait) return r;
            if (waiting !== this._nextScene) {
                if (!loading(this._scene)) return r;
                waiting = this._nextScene;
                since = Date.now();
                after = 0;
            }
            if (Date.now() - since > 1500) return r;
            if (loading(this._scene)) return true;
            return after++ < 2; // drawn once before the picture of the map is taken
        };
    }

    function normSrc(fn) {
        return typeof fn === 'function' ? Function.prototype.toString.call(fn).replace(/\s+/g, '') : '';
    }

    var winBatchRec = new Float64Array(512 * 16);
    var winBatchSrcs = [];
    function ensureWinBatchCap(n) {
        if (n * 16 > winBatchRec.length) {
            var len = winBatchRec.length;
            while (len < n * 16) len *= 2;
            winBatchRec = new Float64Array(len);
        }
    }
    function pushWinBlit(idx, img, sx, sy, sw, sh, dx, dy, dw, dh) {
        var o = idx * 16;
        winBatchRec[o] = sx; winBatchRec[o + 1] = sy; winBatchRec[o + 2] = sw; winBatchRec[o + 3] = sh;
        winBatchRec[o + 4] = dx; winBatchRec[o + 5] = dy; winBatchRec[o + 6] = dw; winBatchRec[o + 7] = dh;
        winBatchRec[o + 8] = 1; winBatchRec[o + 9] = 0; winBatchRec[o + 10] = 0; winBatchRec[o + 11] = 1;
        winBatchRec[o + 12] = 0; winBatchRec[o + 13] = 0;
        winBatchRec[o + 14] = 1; winBatchRec[o + 15] = 0;
        winBatchSrcs[idx] = img;
        return idx + 1;
    }

    var kCursorSrc = 'function(){varpad=this._padding;varx=this._cursorRect.x+pad-this.origin.x;vary=this._cursorR' +
        'ect.y+pad-this.origin.y;varw=this._cursorRect.width;varh=this._cursorRect.height;varm=4;varx' +
        '2=Math.max(x,pad);vary2=Math.max(y,pad);varox=x-x2;varoy=y-y2;varw2=Math.min(w,this._width-p' +
        'ad-x2);varh2=Math.min(h,this._height-pad-y2);varbitmap=newBitmap(w2,h2);this._windowCursorSp' +
        'rite.bitmap=bitmap;this._windowCursorSprite.setFrame(0,0,w2,h2);this._windowCursorSprite.mov' +
        'e(x2,y2);if(w>0&&h>0&&this._windowskin){varskin=this._windowskin;varp=96;varq=48;bitmap.blt(' +
        'skin,p+m,p+m,q-m*2,q-m*2,ox+m,oy+m,w-m*2,h-m*2);bitmap.blt(skin,p+m,p+0,q-m*2,m,ox+m,oy+0,w-' +
        'm*2,m);bitmap.blt(skin,p+m,p+q-m,q-m*2,m,ox+m,oy+h-m,w-m*2,m);bitmap.blt(skin,p+0,p+m,m,q-m*' +
        '2,ox+0,oy+m,m,h-m*2);bitmap.blt(skin,p+q-m,p+m,m,q-m*2,ox+w-m,oy+m,m,h-m*2);bitmap.blt(skin,' +
        'p+0,p+0,m,m,ox+0,oy+0,m,m);bitmap.blt(skin,p+q-m,p+0,m,m,ox+w-m,oy+0,m,m);bitmap.blt(skin,p+' +
        '0,p+q-m,m,m,ox+0,oy+h-m,m,m);bitmap.blt(skin,p+q-m,p+q-m,m,m,ox+w-m,oy+h-m,m,m);}}';
    function installBatchedWindowParts() {
        var batchedBack = false, batchedFrame = false;
        var origBack = Window.prototype._refreshBack;
        var backSrc = normSrc(origBack);
        if (backSrc.indexOf('this._windowBackSprite.bitmap=bitmap;') !== -1 &&
            backSrc.indexOf('bitmap.blt(this._windowskin,0,p,p,p,x,y,p,p)') !== -1 &&
            backSrc.indexOf('bitmap.adjustTone(tone[0],tone[1],tone[2])') !== -1) {
            Window.prototype._refreshBack = function() {
                var m = this._margin;
                var w = this._width - m * 2;
                var h = this._height - m * 2;
                var skin = this._windowskin;
                var tone = this._colorTone;
                var t0 = tone ? (tone[0] || 0) : 0;
                var t1 = tone ? (tone[1] || 0) : 0;
                var t2 = tone ? (tone[2] || 0) : 0;
                var prev = this._windowBackSprite && this._windowBackSprite.bitmap;
                if (prev && prev.__hrpgBackKey &&
                    prev.__hrpgBackW === w && prev.__hrpgBackH === h &&
                    prev.__hrpgBackSkin === skin && prev.__hrpgBackReady === (!!skin && skin.isReady()) &&
                    prev.__hrpgBackT0 === t0 && prev.__hrpgBackT1 === t1 && prev.__hrpgBackT2 === t2) {
                    this._windowBackSprite.setFrame(0, 0, w, h);
                    this._windowBackSprite.move(m, m);
                    return;
                }
                var bitmap = new Bitmap(w, h);
                preferCpu(bitmap);
                this._windowBackSprite.bitmap = bitmap;
                this._windowBackSprite.setFrame(0, 0, w, h);
                this._windowBackSprite.move(m, m);
                var skinReady = !!(skin && skin.isReady());
                if (w > 0 && h > 0 && skinReady) {
                    var p = 96;
                    var srcImg = skin.__canvas || skin._image || skin._canvas;
                    var ctx = bitmap._context;
                    if (srcImg && ctx && typeof ctx.__hrpgDrawBatch === 'function' &&
                        skin.width >= p && skin.height >= p * 2) {
                        var cols = Math.ceil(w / p);
                        var rows = Math.ceil(h / p);
                        ensureWinBatchCap(1 + cols * rows);
                        var cnt = 0;
                        cnt = pushWinBlit(cnt, srcImg, 0, 0, p, p, 0, 0, w, h);
                        for (var y = 0; y < h; y += p) {
                            for (var x = 0; x < w; x += p) {
                                cnt = pushWinBlit(cnt, srcImg, 0, p, p, p, x, y, p, p);
                            }
                        }
                        ctx.__hrpgDrawBatch(winBatchSrcs, winBatchRec, cnt);
                        for (var i = 0; i < cnt; i++) winBatchSrcs[i] = null;
                        bitmap._setDirty();
                    } else {
                        bitmap.blt(skin, 0, 0, p, p, 0, 0, w, h);
                        for (var y2 = 0; y2 < h; y2 += p) {
                            for (var x2 = 0; x2 < w; x2 += p) {
                                bitmap.blt(skin, 0, p, p, p, x2, y2, p, p);
                            }
                        }
                    }
                    if (t0 !== 0 || t1 !== 0 || t2 !== 0) {
                        bitmap.adjustTone(t0, t1, t2);
                    }
                }
                bitmap.__hrpgBackKey = true;
                bitmap.__hrpgBackW = w;
                bitmap.__hrpgBackH = h;
                bitmap.__hrpgBackSkin = skin;
                bitmap.__hrpgBackReady = skinReady;
                bitmap.__hrpgBackT0 = t0;
                bitmap.__hrpgBackT1 = t1;
                bitmap.__hrpgBackT2 = t2;
            };
            batchedBack = true;
        }
        var origFrame = Window.prototype._refreshFrame;
        var frameSrc = normSrc(origFrame);
        if (frameSrc.indexOf('this._windowFrameSprite.bitmap=bitmap;') !== -1 &&
            frameSrc.indexOf('bitmap.blt(skin,p+m,0+0,p-m*2,m,m,0,w-m*2,m)') !== -1) {
            Window.prototype._refreshFrame = function() {
                var w = this._width;
                var h = this._height;
                var m = 24;
                var skin = this._windowskin;
                var prev = this._windowFrameSprite && this._windowFrameSprite.bitmap;
                var skinReady = !!(skin && skin.isReady());
                if (prev && prev.__hrpgFrameKey &&
                    prev.__hrpgFrameW === w && prev.__hrpgFrameH === h &&
                    prev.__hrpgFrameSkin === skin && prev.__hrpgFrameReady === skinReady) {
                    this._windowFrameSprite.setFrame(0, 0, w, h);
                    return;
                }
                var bitmap = new Bitmap(w, h);
                preferCpu(bitmap);
                this._windowFrameSprite.bitmap = bitmap;
                this._windowFrameSprite.setFrame(0, 0, w, h);
                if (w > 0 && h > 0 && skinReady) {
                    var p = 96, q = 96;
                    var srcImg = skin.__canvas || skin._image || skin._canvas;
                    var ctx = bitmap._context;
                    if (srcImg && ctx && typeof ctx.__hrpgDrawBatch === 'function' &&
                        skin.width >= p + q && skin.height >= q) {
                        ensureWinBatchCap(8);
                        var cnt = 0;
                        if (w - m * 2 > 0) {
                            cnt = pushWinBlit(cnt, srcImg, p + m, 0, p - m * 2, m, m, 0, w - m * 2, m);
                            cnt = pushWinBlit(cnt, srcImg, p + m, q - m, p - m * 2, m, m, h - m, w - m * 2, m);
                        }
                        if (h - m * 2 > 0) {
                            cnt = pushWinBlit(cnt, srcImg, p, m, m, p - m * 2, 0, m, m, h - m * 2);
                            cnt = pushWinBlit(cnt, srcImg, p + q - m, m, m, p - m * 2, w - m, m, m, h - m * 2);
                        }
                        cnt = pushWinBlit(cnt, srcImg, p, 0, m, m, 0, 0, m, m);
                        cnt = pushWinBlit(cnt, srcImg, p + q - m, 0, m, m, w - m, 0, m, m);
                        cnt = pushWinBlit(cnt, srcImg, p, q - m, m, m, 0, h - m, m, m);
                        cnt = pushWinBlit(cnt, srcImg, p + q - m, q - m, m, m, w - m, h - m, m, m);
                        ctx.__hrpgDrawBatch(winBatchSrcs, winBatchRec, cnt);
                        for (var i = 0; i < cnt; i++) winBatchSrcs[i] = null;
                        bitmap._setDirty();
                    } else {
                        bitmap.blt(skin, p + m, 0, p - m * 2, m, m, 0, w - m * 2, m);
                        bitmap.blt(skin, p + m, q - m, p - m * 2, m, m, h - m, w - m * 2, m);
                        bitmap.blt(skin, p, m, m, p - m * 2, 0, m, m, h - m * 2);
                        bitmap.blt(skin, p + q - m, m, m, p - m * 2, w - m, m, m, h - m * 2);
                        bitmap.blt(skin, p, 0, m, m, 0, 0, m, m);
                        bitmap.blt(skin, p + q - m, 0, m, m, w - m, 0, m, m);
                        bitmap.blt(skin, p, q - m, m, m, 0, h - m, m, m);
                        bitmap.blt(skin, p + q - m, q - m, m, m, w - m, h - m, m, m);
                    }
                }
                bitmap.__hrpgFrameKey = true;
                bitmap.__hrpgFrameW = w;
                bitmap.__hrpgFrameH = h;
                bitmap.__hrpgFrameSkin = skin;
                bitmap.__hrpgFrameReady = skinReady;
            };
            batchedFrame = true;
        }
        // Every refresh of a window made a new cursor picture, also for windows
        // without a cursor: most canvases of a menu change. The same cursor on
        // the same skin only moves.
        var origCursor = Window.prototype._refreshCursor;
        if (normSrc(origCursor) === kCursorSrc) {
            Window.prototype._refreshCursor = function() {
                var sprite = this._windowCursorSprite, prev = sprite && sprite.bitmap;
                var r = this._cursorRect, pad = this._padding, skin = this._windowskin;
                var x = r.x + pad - this.origin.x, y = r.y + pad - this.origin.y;
                var x2 = Math.max(x, pad), y2 = Math.max(y, pad);
                var w2 = Math.min(r.width, this._width - pad - x2), h2 = Math.min(r.height, this._height - pad - y2);
                var ready = !!(skin && skin.isReady()), k = prev && prev.__hrpgCursorKey;
                if (k && k.owner === this && prev.__hrpgWindowPart === this && !window.__hrpgNoKeptCursor &&
                    k.w === r.width && k.h === r.height && k.w2 === w2 && k.h2 === h2 &&
                    k.ox === x - x2 && k.oy === y - y2 && k.skin === skin && k.ready === ready &&
                    prev._canvas && prev._canvas.width === k.cw) {
                    sprite.setFrame(0, 0, w2, h2);
                    sprite.move(x2, y2);
                    return;
                }
                origCursor.apply(this, arguments);
                var b = sprite.bitmap;
                if (b && b !== prev && b._canvas) b.__hrpgCursorKey = {
                    owner: this, w: r.width, h: r.height, w2: w2, h2: h2, ox: x - x2, oy: y - y2,
                    skin: skin, ready: ready, cw: b._canvas.width
                };
            };
        }
        if (batchedBack || batchedFrame) {
            console.log('[win-release] batched window parts on (back=' + batchedBack + ' frame=' + batchedFrame + ')');
        }
    }

    // ---- Lists drawn once while a scene is made -----------------------------
    //
    // A new scene draws its lists several times before its first picture: when
    // a window is made, when it learns its actor, and again when the scene
    // starts. Only the last one is ever seen: 10-20% of the script time of a
    // menu change. So while a scene is made, Window_Selectable's drawing waits
    // until something looks at the window's contents, or until the scene has
    // started, and a second one takes the place of the first.
    //
    // A scene does not start before its pictures are loaded, and drawing is
    // what asks for some of them. So a list is drawn at once when a picture its
    // kind of window used last time is not loaded; should a list that waited
    // need one that is not there, it is drawn again when it is.
    //
    // A scene that has to wait for its pictures draws its lists in the second
    // frame of that wait. The first menu of a game spent 13 frames waiting on the
    // Vita and drew for 250 ms after them, where 0.7.5 drew first; and drawing
    // is what asks for the pictures that came last.
    // Off: window.__hrpgNoLateLists = true, window.__hrpgNoWaitLists = true.
    var kListSrc = {
        'function(){if(this.contents){this.contents.clear();this.drawAllItems();}}': 'refresh',
        'function(){if(this.contents){this.clear();this.drawAllItems();}}': 'refresh',
        'function(){if(this.contents){this.contents.clear();this.contentsBack.clear();this.drawAllItems();}}': 'paint'
    };
    var kCreateContentsSrc = [
        'function(){this.contents=newBitmap(this.contentsWidth(),this.contentsHeight());this.resetFontSettings();}',
        'function(){constwidth=this.contentsWidth();constheight=this.contentsHeight();this.destroyContents();this.contents=newBitmap(width,height);this.contentsBack=newBitmap(width,height);this.resetFontSettings();}',
        'function(){if(this.contents){this.contents.resize(this.contentsWidth(),this.contentsHeight());this.clear();}else{this.contents??=newBitmap(this.contentsWidth(),this.contentsHeight());}this.resetFontSettings();}'
    ];
    var late = null;
    function installLateLists() {
        if (typeof Window_Selectable === 'undefined' || typeof WeakRef !== 'function' ||
            typeof SceneManager === 'undefined' || typeof SceneManager.onSceneStart !== 'function' ||
            typeof SceneManager.changeScene !== 'function' || typeof ImageManager === 'undefined' ||
            typeof ImageManager.loadBitmap !== 'function' || typeof SceneManager.snap !== 'function') return;
        var P = Window_Selectable.prototype;
        var name = kListSrc[normSrc(P.paint)] === 'paint' ? 'paint' : 'refresh';
        var stock = P[name];
        if (kListSrc[normSrc(stock)] !== name) return;
        var cd = Object.getOwnPropertyDescriptor(Window.prototype, 'contents');
        var bd = Object.getOwnPropertyDescriptor(Window.prototype, 'contentsBack');
        if (!cd || !cd.get || !cd.set || !cd.configurable || name === 'paint' && (!bd || !bd.get || !bd.configurable)) return;

        var pending = new Set(), making = false, waits = 0, images = new Map();
        var st = window.__hrpgLateLists = { waited: 0, replaced: 0, again: 0, early: 0 };

        // Draw now, noting the pictures it asks for.
        function draw(w) {
            pending.delete(w);
            var used = [], load = ImageManager.loadBitmap, own = Object.prototype.hasOwnProperty.call(ImageManager, 'loadBitmap');
            var note = function() {
                var b = load.apply(this, arguments);
                if (b && used.indexOf(b) < 0) used.push(b);
                return b;
            };
            ImageManager.loadBitmap = note;
            try { stock.call(w); }
            finally {
                if (ImageManager.loadBitmap === note) {
                    if (own) ImageManager.loadBitmap = load; else delete ImageManager.loadBitmap;
                }
            }
            images.set(w.constructor, used.length > 40 ? null : used.map(function(b) { return new WeakRef(b); }));
            return used;
        }
        function drawLate(w) {
            pending.delete(w);
            if (w.transform === null) return;
            var scene = SceneManager._scene;
            draw(w).forEach(function(b) {
                if (b.isReady() || typeof b.addLoadListener !== 'function') return;
                b.addLoadListener(function() {
                    if (w.transform === null || SceneManager._scene !== scene || !w.parent) return;
                    st.again++;
                    w.refresh();
                });
            });
        }
        function picturesThere(w) {
            var refs = images.get(w.constructor);
            return refs === undefined || !!refs && refs.every(function(r) { var b = r.deref(); return !!b && b.isReady(); });
        }
        // Pictures put beside the contents (Karryn's Prison) count as contents.
        function guardSprite(w) {
            var sp = w._windowContentsSprite;
            if (!sp || sp.__hrpgLateGuard) return;
            sp.__hrpgLateGuard = true;
            var add = sp.addChild;
            sp.addChild = function() {
                if (pending.size && pending.has(w)) drawLate(w);
                return add.apply(this, arguments);
            };
        }
        var karryn = name === 'refresh' && normSrc(stock).indexOf('this.clear()') > 0;

        P[name] = function() {
            if (!making || window.__hrpgNoLateLists) {
                if (pending.size) pending.delete(this);
                return stock.call(this);
            }
            if (!cd.get.call(this)) return;
            if (pending.has(this)) st.replaced++;
            else if (!picturesThere(this)) { draw(this); return; }
            else st.waited++;
            if (karryn) guardSprite(this);
            pending.delete(this);
            pending.add(this);
        };
        function watch(key, d) {
            Object.defineProperty(Window.prototype, key, {
                get: function() {
                    if (pending.size && pending.has(this)) drawLate(this);
                    return d.get.call(this);
                },
                set: function(v) {
                    if (pending.size && pending.has(this)) drawLate(this);
                    d.set.call(this, v);
                },
                enumerable: d.enumerable, configurable: true
            });
        }
        watch('contents', cd);
        if (name === 'paint') watch('contentsBack', bd);

        function drawAll() { pending.forEach(drawLate); }
        late = {
            begin: function() { pending.clear(); making = true; waits = 0; },
            // The contents are about to be replaced, and the drawing with them.
            drop: function(w) { if (pending.size) pending.delete(w); }
        };
        var onStart = SceneManager.onSceneStart;
        SceneManager.onSceneStart = function() {
            making = false;
            if (pending.size) drawAll();
            return onStart.apply(this, arguments);
        };
        var update = SceneManager.updateScene;
        if (typeof update === 'function') SceneManager.updateScene = function() {
            var r = update.apply(this, arguments);
            // Still not started. Once only: later drawing waits for the start.
            if (making && ++waits === 2 && pending.size && !window.__hrpgNoWaitLists) {
                st.early += pending.size;
                drawAll();
            }
            return r;
        };
        var snap = SceneManager.snap;
        SceneManager.snap = function() {
            if (pending.size) drawAll();
            return snap.apply(this, arguments);
        };
        console.log('[win-release] lists of a new scene are drawn once (' + name + ')');
    }

    // ---- Coalesce Window._refreshAllParts during construction & hide --------
    //
    // Constructing a Window_Base triggers _refreshAllParts 3-5 times (move,
    // loadWindowskin, updatePadding, updateTone, subclass resize/move). Each
    // call rebuilds back/frame/cursor bitmaps or Pixi sprites and plugin
    // scrollbars, even for windows that start hidden (80%+ of battle windows).
    // Defer those refreshes until construction/scene-build finishes and the
    // window is actually visible. Leaves Window.prototype.updateTransform
    // untouched so pixi_walk_fast.js keeps its fast path.
    // Off: ux0:/data/runtime_eager_window_parts.flag (window.__hrpgFlags.noLazyWinParts).
    function installLazyWindowParts(isMz) {
        if (typeof Window === 'undefined' || !Window.prototype ||
            typeof Window.prototype._refreshAllParts !== 'function' ||
            typeof Set !== 'function') return null;
        if (window.__hrpgNoLazyWinParts || (window.__hrpgFlags && window.__hrpgFlags.noLazyWinParts)) return null;

        var dirty = new Set();
        var partsMaking = false;
        var st = window.__hrpgLazyWinParts = { skipped: 0, flushed: 0 };

        function disabled() {
            return !!(window.__hrpgNoLazyWinParts || (window.__hrpgFlags && window.__hrpgFlags.noLazyWinParts));
        }
        function isShown(w) {
            return !!w.visible && (w._openness === undefined || w._openness > 0 || !!w._opening);
        }
        // A closed window is still updated every frame. A plugin's own update
        // of a part may read its bitmap (VisuStella's message cursor does), so
        // only windows that use the engine's updates wait for back, frame and
        // cursor. The arrows and the pause sign only point at the window skin:
        // those are never put off.
        var updates = ['_updateCursor', '_updateFrame'].filter(function(n) {
            return typeof Window.prototype[n] === 'function';
        });
        var ownUpdates = updates.some(function(n) {
            return /\b(call|apply|bitmap|texture)\b|_0x/.test(Function.prototype.toString.call(Window.prototype[n]));
        });
        if (ownUpdates) return null;
        var stockUpdates = updates.map(function(n) { return Window.prototype[n]; });
        function engineUpdates(w) {
            for (var i = 0; i < updates.length; i++) if (w[updates[i]] !== stockUpdates[i]) return false;
            return true;
        }
        function shouldDefer(w) {
            if (!w || w.__hrpgFlushingParts || disabled() || !engineUpdates(w)) return false;
            return (w.__hrpgInitDepth > 0) || partsMaking || !isShown(w);
        }
        function flushOne(w) {
            if (!w || !w.__hrpgPartsDirty) return;
            dirty.delete(w);
            w.__hrpgPartsScene = null;
            if (w._destroyed || w.transform === null) {
                w.__hrpgPartsDirty = false;
                return;
            }
            w.__hrpgPartsDirty = false;
            w.__hrpgFlushingParts = true;
            st.flushed++;
            try {
                w._refreshAllParts();
            } finally {
                w.__hrpgFlushingParts = false;
            }
        }
        function flushVisible() {
            if (!dirty.size) return;
            var list = [];
            dirty.forEach(function(w) {
                if (!w || w._destroyed || w.transform === null || !w.__hrpgPartsDirty) {
                    dirty.delete(w);
                    if (w) w.__hrpgPartsScene = null;
                } else if (isShown(w)) {
                    list.push(w);
                }
            });
            for (var i = 0; i < list.length; i++) flushOne(list[i]);
        }
        function wrapRefreshAll(proto) {
            if (!proto || !Object.prototype.hasOwnProperty.call(proto, '_refreshAllParts')) return;
            var orig = proto._refreshAllParts;
            if (typeof orig !== 'function' || orig.__hrpgLazyParts) return;
            var wrapped = function() {
                var selfMethod = this && this._refreshAllParts;
                var subclassOverride = (typeof selfMethod === 'function' && !selfMethod.__hrpgLazyParts);
                if (!subclassOverride && shouldDefer(this)) {
                    this.__hrpgPartsDirty = true;
                    this.__hrpgPartsScene = (typeof SceneManager !== 'undefined') ? SceneManager._scene : null;
                    dirty.add(this);
                    st.skipped++;
                    if (typeof this._refreshArrows === 'function') this._refreshArrows();
                    if (typeof this._refreshPauseSign === 'function') this._refreshPauseSign();
                    return;
                }
                this.__hrpgPartsDirty = false;
                this.__hrpgPartsScene = null;
                dirty.delete(this);
                return orig.apply(this, arguments);
            };
            wrapped.__hrpgLazyParts = true;
            proto._refreshAllParts = wrapped;
        }
        wrapRefreshAll(Window.prototype);
        if (typeof Window_Base === 'function') wrapRefreshAll(Window_Base.prototype);
        if (typeof Window_Selectable === 'function') wrapRefreshAll(Window_Selectable.prototype);

        // When _refreshAllParts is already pending, individual part refreshes
        // (setTone -> _refreshBack, setCursorRect -> _refreshCursor, etc.) will
        // run when _refreshAllParts flushes.
        var subParts = isMz ? ['_refreshFrame', '_refreshCursor']
                            : ['_refreshBack', '_refreshFrame', '_refreshCursor'];
        subParts.forEach(function(m) {
            var orig = Window.prototype[m];
            if (typeof orig !== 'function' || orig.__hrpgLazySub) return;
            var w = function() {
                if (this.__hrpgPartsDirty && !this.__hrpgFlushingParts && !disabled()) {
                    st.skipped++;
                    return;
                }
                return orig.apply(this, arguments);
            };
            w.__hrpgLazySub = true;
            Window.prototype[m] = w;
        });

        if (typeof Window_Base === 'function' && Window_Base.prototype) {
            if (typeof Window_Base.prototype.initialize === 'function') {
                var origWbInit = Window_Base.prototype.initialize;
                Window_Base.prototype.initialize = function() {
                    this.__hrpgInitDepth = (this.__hrpgInitDepth || 0) + 1;
                    try { return origWbInit.apply(this, arguments); }
                    finally {
                        this.__hrpgInitDepth--;
                        if (this.__hrpgInitDepth === 0 && this.__hrpgPartsDirty && !partsMaking && isShown(this)) {
                            flushOne(this);
                        }
                    }
                };
            }
            if (typeof Window_Base.prototype.show === 'function') {
                var origShow = Window_Base.prototype.show;
                Window_Base.prototype.show = function() {
                    var r = origShow.apply(this, arguments);
                    if (this.__hrpgPartsDirty && !partsMaking && isShown(this)) flushOne(this);
                    return r;
                };
            }
            if (typeof Window_Base.prototype.open === 'function') {
                var origOpen = Window_Base.prototype.open;
                Window_Base.prototype.open = function() {
                    var r = origOpen.apply(this, arguments);
                    if (this.__hrpgPartsDirty && !partsMaking && isShown(this)) flushOne(this);
                    return r;
                };
            }
        }
        if (typeof SceneManager !== 'undefined') {
            if (typeof SceneManager.onSceneStart === 'function') {
                var origOnStart = SceneManager.onSceneStart;
                SceneManager.onSceneStart = function() {
                    partsMaking = false;
                    flushVisible();
                    return origOnStart.apply(this, arguments);
                };
            }
            if (typeof SceneManager.renderScene === 'function') {
                var origRenderScene = SceneManager.renderScene;
                SceneManager.renderScene = function() {
                    if (dirty.size) flushVisible();
                    return origRenderScene.apply(this, arguments);
                };
            }
            if (typeof SceneManager.snap === 'function') {
                var origSnap = SceneManager.snap;
                SceneManager.snap = function() {
                    if (dirty.size) flushVisible();
                    return origSnap.apply(this, arguments);
                };
            }
        }
        if (typeof Bitmap === 'function' && typeof Bitmap.snap === 'function' && !Bitmap.snap.__hrpgLazyPartsSnap) {
            var origBmSnap = Bitmap.snap;
            var wrappedBmSnap = function() {
                if (dirty.size) flushVisible();
                return origBmSnap.apply(this, arguments);
            };
            wrappedBmSnap.__hrpgLazyPartsSnap = true;
            if (origBmSnap.__hrpgOrigSnap) wrappedBmSnap.__hrpgOrigSnap = origBmSnap.__hrpgOrigSnap;
            Bitmap.snap = wrappedBmSnap;
        }
        console.log('[win-release] lazy window part refreshes on');
        return {
            begin: function() { partsMaking = true; },
            end: function() { partsMaking = false; },
            forget: function(w) {
                if (!w) return;
                dirty.delete(w);
                w.__hrpgPartsDirty = false;
                w.__hrpgPartsScene = null;
            },
            prune: function(leavingScene) {
                if (!dirty.size) return;
                dirty.forEach(function(w) {
                    if (!w || w._destroyed || w.transform === null || !w.__hrpgPartsDirty) {
                        dirty.delete(w);
                        if (w) w.__hrpgPartsScene = null;
                    } else if (leavingScene && w.__hrpgPartsScene === leavingScene && !w.__hrpgStashed) {
                        dirty.delete(w);
                        w.__hrpgPartsScene = null;
                    }
                });
            }
        };
    }

    // ---- MV: the map's message windows stay over a menu or a battle ----------
    //
    // Opening the menu threw away the message window and the ones that belong
    // to it (gold, choices, numbers, items, a plugin's text log), and closing it
    // made them all again: up to half of the map's return, for windows nobody
    // had opened. They already live from one message to the next, so the same
    // ones go into the new Scene_Map: only closed and idle ones, in the same
    // game, and not over a visit to the options. The game's own
    // createMessageWindow runs whenever there are none.
    var keptMessage = null;
    // A picture the cache still has may have lost its place in graphics memory.
    // Say so while the new scene is built, when the render thread is idle, not
    // at its first draw, when the game waits for it. MV 1.5+ preloads
    // (request..., reserve...) past loadBitmap; those are left alone.
    function installRestoreAhead() {
        var ahead = window.__hrpgRestoreAhead, own = Object.prototype.hasOwnProperty;
        if (typeof ahead !== 'function' || typeof ImageManager === 'undefined' || typeof SceneManager === 'undefined' ||
            typeof ImageManager.loadBitmap !== 'function' || typeof SceneManager.onSceneStart !== 'function') return;
        var load = ImageManager.loadBitmap, start = SceneManager.onSceneStart, asked = new Set(), tilesets = new Map();
        function willDraw(b) {
            var s = SceneManager._scene;
            if (!s || asked.has(b) ||
                !(typeof SceneManager._sceneStarted === 'boolean' ? !SceneManager._sceneStarted : s._started === false)) return;
            asked.add(b);
            var c = b.__canvas || (own.call(b, '_canvas') ? b._canvas : null) || b._image;
            if (c) ahead(c);
        }
        ImageManager.loadBitmap = function(folder, filename) {
            var b = load.apply(this, arguments);
            if (b) {
                willDraw(b);
                if (folder === 'img/tilesets/' && typeof WeakRef === 'function') tilesets.set(filename, new WeakRef(b));
            }
            return b;
        };
        // A map's file names its tileset, and the map is set up before it asks
        // for those pictures: start with the ones there already.
        var onLoad = typeof DataManager !== 'undefined' && DataManager.onLoad;
        if (typeof onLoad === 'function') DataManager.onLoad = function(object) {
            if (tilesets.size && object && typeof $dataMap !== 'undefined' && object === $dataMap) {
                var set = typeof $dataTilesets !== 'undefined' && $dataTilesets && $dataTilesets[object.tilesetId];
                if (set && Array.isArray(set.tilesetNames)) set.tilesetNames.forEach(function(name) {
                    var ref = name && tilesets.get(name), b = ref && ref.deref();
                    if (b) willDraw(b);
                });
            }
            return onLoad.apply(this, arguments);
        };
        ImageManager.loadBitmap.__hrpgOrig = load;
        SceneManager.onSceneStart = function() {
            if (asked.size) { asked.clear(); ahead(); }
            return start.apply(this, arguments);
        };
    }

    // A scene starts when no picture is loading any more, and that counted the
    // ones the map before it still loads: characters, tiles and parallaxes the
    // menu never shows held it back for some 12 frames on the Vita. A menu or a
    // battle now waits for what was asked for since it was called.
    // window.__hrpgNoOwnPictures = true turns this off.
    function installOwnPictures() {
        if (window.__hrpgNoOwnPictures || typeof ImageManager === 'undefined' || typeof SceneManager === 'undefined' ||
            typeof SceneManager.goto !== 'function' || typeof ImageManager.isReady !== 'function' ||
            typeof ImageManager.loadBitmap !== 'function' || typeof Scene_MenuBase !== 'function') return;
        var kMv = 'function(){returnthis._imageCache.isReady();}';
        var kMvCache = 'function(){varitems=this._items;return!Object.keys(items).some(function(key){' +
            'return!items[key].bitmap.isRequestOnly()&&!items[key].bitmap.isReady();});}';
        var kMz = 'function(){for(constcacheof[this._cache,this._system]){for(consturlincache){constbitmap=cache[url];' +
            'if(bitmap.isError()){this.throwLoadError(bitmap);}if(!bitmap.isReady()){returnfalse;}}}returntrue;}';
        var bare = function(f) { return String(f).replace(/\s+/g, ''); };
        var stock = ImageManager.isReady, cacheReady = typeof ImageCache === 'function' && ImageCache.prototype.isReady;
        var mv = bare(stock) === kMv && !!cacheReady && bare(cacheReady) === kMvCache, mz = !mv && bare(stock) === kMz;
        if (!mv && !mz) return;
        var kMapOnly = /^img\/(characters|tilesets|parallaxes)\//, left = new Set(), next = null;
        var st = window.__hrpgOwnPictures = { passed: 0 };
        function picture(e) { return mv ? e.bitmap : e; }
        function waits(b) { return !(mv && b.isRequestOnly()) && !b.isReady(); }
        function lists() { return mv ? [ImageManager._imageCache._items] : [ImageManager._cache, ImageManager._system]; }
        var go = SceneManager.goto;
        SceneManager.goto = function(sceneClass) {
            left.clear();
            next = null;
            var P = sceneClass && sceneClass.prototype;
            if (P && (P instanceof Scene_MenuBase || typeof Scene_Battle === 'function' &&
                      (sceneClass === Scene_Battle || P instanceof Scene_Battle))) {
                next = sceneClass;
                lists().forEach(function(items) {
                    for (var key in items) {
                        if (kMapOnly.test(key) && waits(picture(items[key]))) left.add(picture(items[key]));
                    }
                });
            }
            return go.apply(this, arguments);
        };
        // Asked for again: the new scene shows it.
        ['loadBitmap', 'loadNormalBitmap', 'loadBitmapFromUrl'].forEach(function(name) {
            var load = ImageManager[name];
            if (typeof load !== 'function') return;
            ImageManager[name] = function() {
                var b = load.apply(this, arguments);
                if (left.size) left.delete(b);
                return b;
            };
            ImageManager[name].__hrpgOrig = load.__hrpgOrig || load;
        });
        ImageManager.isReady = function() {
            var s = left.size ? SceneManager._scene : null;
            if (!s || s.constructor !== next) return stock.apply(this, arguments);
            if (typeof SceneManager._sceneStarted === 'boolean' ? SceneManager._sceneStarted : s._started) {
                left.clear();
                return stock.apply(this, arguments);
            }
            var all = lists();
            for (var i = 0; i < all.length; i++) {
                for (var key in all[i]) {
                    var b = picture(all[i][key]);
                    if (mz && b.isError()) this.throwLoadError(b);
                    if (waits(b) && !left.has(b)) return false;
                }
            }
            st.passed++;
            left.clear();
            return true;
        };
        ImageManager.isReady.__hrpgOrig = stock;
        console.log('[own-pictures] menus and battles do not wait for the map\'s pictures');
    }

    // The picture behind a menu and the one it is blurred with are kept, but
    // the first menu had to make both: 25 ms each on the Vita for the drawing
    // target alone. They are made while the game starts.
    // window.__hrpgNoBootCanvases = true turns this off.
    function installBootCanvases(make) {
        if (typeof Scene_Boot !== 'function' || typeof Scene_Boot.prototype.start !== 'function') return;
        var start = Scene_Boot.prototype.start;
        Scene_Boot.prototype.start = function() {
            var r = start.apply(this, arguments);
            if (!window.__hrpgNoBootCanvases && !window.__hrpgNoReuseBgSnap) {
                try {
                    make();
                    if (typeof window.__hrpgMakeBlurCanvas === 'function')
                        window.__hrpgMakeBlurCanvas(Graphics.width, Graphics.height);
                } catch (e) { console.log('[win-release] boot canvases: ' + e); }
            }
            return r;
        };
    }

    function installKeptMessage() {
        if (typeof Scene_Map !== 'function' || typeof Window_Message !== 'function' ||
            typeof WeakMap !== 'function' || typeof Scene_Map.prototype.terminate !== 'function' ||
            typeof Scene_Map.prototype.createMessageWindow !== 'function') return;
        var made = new WeakMap(), kept = [null, null];      // the map's, a battle's own
        var st = window.__hrpgKeptMessage = { made: 0, reused: 0, refused: 0, shared: false };
        var B = typeof Scene_Battle === 'function' ? Scene_Battle.prototype : null;
        // MV's own createMessageWindow is the same for the map and for battles.
        // Then a battle takes the map's windows and gives them back after it,
        // unless a plugin builds them another way for a battle.
        var kStockCreate = 'function(){this._messageWindow=newWindow_Message();this.addWindow(this._messageWindow);' +
            'this._messageWindow.subWindows().forEach(function(window){this.addWindow(window);},this);}';
        var bare = function(f) { return String(f).replace(/\s+/g, ''); };
        var share = !!B && typeof B.terminate === 'function' && bare(Scene_Map.prototype.createMessageWindow) === kStockCreate &&
            bare(B.createMessageWindow) === kStockCreate;
        st.shared = share;
        var sameInBattle = new Map();
        var kBuilds = /^(initialize|initMembers|createSubWindows|createContents|windowWidth|windowHeight|maxCols|numVisibleRows|standard\w+|textPadding|lineHeight|contentsWidth|contentsHeight|loadWindowskin|updatePlacement|updateBackOpacity|updatePadding|updateTone|updateBackgroundType|resetFontSettings|initWindowId)$/;

        // Nothing that builds this window asks whether it is in a battle.
        function buildsSame(w) {
            var c = Object.getPrototypeOf(w);
            if (sameInBattle.has(c)) return sameInBattle.get(c);
            var ok = true;
            for (var p = c; ok && p && p !== Object.prototype; p = Object.getPrototypeOf(p)) {
                Object.getOwnPropertyNames(p).forEach(function(key) {
                    if (!kBuilds.test(key)) return;
                    var d = Object.getOwnPropertyDescriptor(p, key);
                    if (!d || typeof d.value !== 'function') return;
                    var src = String(d.value);
                    if (/inBattle|Scene_Battle|Scene_Map|BattleManager/.test(src) ||
                        key !== 'createSubWindows' && /SceneManager\s*\.\s*_scene/.test(src)) ok = false;
                });
            }
            sameInBattle.set(c, ok);
            return ok;
        }

        function idle(w, was) {
            return !w._destroyed && w.transform !== null && w._openness === was.openness && !w._opening && !w._closing &&
                (w._openness === 0 || !w.visible) && w.active === was.active && (was.visible || !w.visible) && !w._textState;
        }
        function drop(slot) {
            if (!kept[slot]) return;
            var list = kept[slot].windows;
            kept[slot] = null;
            list.forEach(function(e) {
                e.w.__hrpgStashed = false;
                releaseSceneTree(e.w, 1);
                if (typeof e.w.destroy === 'function' && !e.w._destroyed) {
                    try { e.w.destroy(); } catch (err) {}
                }
            });
        }
        function mayStay(next, from) {
            if (typeof next !== 'object' || !next) return false;
            if (from && from instanceof Scene_Battle) return next instanceof Scene_Map;
            if (typeof Scene_Options === 'function' && next instanceof Scene_Options) return false;
            if (typeof Scene_Load === 'function' && next instanceof Scene_Load) return false;
            return typeof Scene_MenuBase === 'function' && next instanceof Scene_MenuBase ||
                typeof Scene_Battle === 'function' && next instanceof Scene_Battle;
        }

        function hook(P, inBattle) {
            var create = P.createMessageWindow, terminate = P.terminate;
            P.createMessageWindow = function() {
                var slot = 0;
                if (inBattle) {
                    // Without windows it can use from the map, a battle has its own from the last one.
                    if (window.__hrpgNoSharedMessage) { drop(1); return create.apply(this, arguments); }
                    if (!share || !kept[0] || !kept[0].windows.every(function(e) { return buildsSame(e.w); })) slot = 1;
                    else drop(1);
                }
                var k = kept[slot];
                var layer = this._windowLayer;
                if (window.__hrpgNoKeptMessage || !layer || !Array.isArray(layer.children)) {
                    drop(slot);
                    return create.apply(this, arguments);
                }
                if (k && k.system === $gameSystem && k.windows.every(function(e) { return idle(e.w, e); })) {
                    kept[slot] = null;
                    for (var i = 0; i < k.fields.length; i += 2) this[k.fields[i]] = k.fields[i + 1];
                    k.windows.forEach(function(e) {
                        e.w.__hrpgStashed = false;
                        // One that hides itself while it has nothing to show does so again.
                        e.w.visible = e.visible;
                        if (e.blink !== undefined) e.w._animationCount = e.blink;
                        // (YEP_X_MessageBacklog puts its window on the scene itself.)
                        if (e.onScene) this.addChild(e.w); else this.addWindow(e.w);
                    }, this);
                    made.set(this, k);
                    st.reused++;
                    return;
                }
                drop(slot);
                var self = this, had = {}, there = new Set(layer.children.concat(this.children));
                Object.keys(this).forEach(function(key) { had[key] = self[key]; });
                var r = create.apply(this, arguments);
                st.made++;
                var fields = [], ok = this._windowLayer === layer;
                Object.keys(this).forEach(function(key) {
                    var v = self[key];
                    if (key === '_boundsID' || key === 'children') return;
                    if (Object.prototype.hasOwnProperty.call(had, key) && had[key] === v) return;
                    // Only windows: anything else may be about this one scene.
                    if (!v || !v._isWindow) ok = false;
                    fields.push(key, v);
                });
                var windows = [];
                [layer, this].forEach(function(place) {
                    place.children.forEach(function(c) {
                        if (there.has(c)) return;
                        // (A plugin that numbers a scene's windows as they are made would miss these.)
                        if (!c._isWindow || typeof c.initWindowId === 'function') ok = false;
                        windows.push({ w: c, onScene: place === self, active: c.active, visible: c.visible, openness: c._openness,
                            blink: c._animationCount });
                    });
                });
                if (!windows.length) ok = false;
                if (ok) made.set(this, {
                    system: $gameSystem, fields: fields, windows: windows, slot: slot
                });
                return r;
            };
            P.terminate = function() {
                var k = made.get(this), self = this, layer = this._windowLayer, next = SceneManager._nextScene;
                if (k && layer && mayStay(next, inBattle && this) && !window.__hrpgNoKeptMessage &&
                    !(typeof $gameMessage === 'object' && $gameMessage && $gameMessage.isBusy())) {
                    if (k.windows.every(function(e) { return e.w.parent === (e.onScene ? self : layer) && idle(e.w, e); })) {
                        drop(k.slot);
                        // Off the scene before it ends: closed, they are in no picture of it.
                        k.windows.forEach(function(e) { e.w.parent.removeChild(e.w); e.w.__hrpgStashed = true; });
                        kept[k.slot] = k;
                    } else st.refused++;
                }
                made.delete(this);
                return terminate.apply(this, arguments);
            };
        }
        hook(Scene_Map.prototype, false);
        if (B && typeof B.createMessageWindow === 'function' && typeof B.terminate === 'function') hook(B, true);
        keptMessage = {
            sceneChanged: function(scene) {
                if (scene && !(scene instanceof Scene_Map) && !mayStay(scene)) { drop(0); drop(1); }
            }
        };
        console.log('[win-release] map message windows kept over menus and battles');
    }

    function apply() {
        if (Window.__hrpgReleaseApplied) return;
        Window.__hrpgReleaseApplied = true;
        var isMz = (typeof Utils !== 'undefined' && Utils.RPGMAKER_NAME === 'MZ') ||
                   typeof Window.prototype._createBackSprite === 'function';
        if (!isMz) {
            installBatchedWindowParts();
            wrapPart('_refreshBack', '_windowBackSprite');
            wrapPart('_refreshFrame', '_windowFrameSprite');
            wrapPart('_refreshCursor', '_windowCursorSprite');
        } else {
            // MZ: leave _refreshBack unwrapped here so mz_adapter_late.js can
            // match stock Window.prototype._refreshBack and bake it into a
            // single preferCpu quad; wrap _frameSprite / _cursorSprite for
            // immediate release + preferCpu on stock/plugin frame bitmaps.
            wrapPart('_refreshFrame', '_frameSprite');
            wrapPart('_refreshCursor', '_cursorSprite');
        }
        if (typeof Window_Base !== 'undefined' && typeof Window_Base.prototype.createContents === 'function') {
            var origCreateContents = Window_Base.prototype.createContents;
            var createsNew = kCreateContentsSrc.indexOf(normSrc(origCreateContents)) >= 0;
            Window_Base.prototype.createContents = function() {
                if (late && createsNew) late.drop(this);
                var before = this.contents;
                var beforeCanvas = before && !before._url ? (before.__canvas || before._canvas) : null;
                var beforeBack = this.contentsBack;
                var beforeBackCanvas = beforeBack && !beforeBack._url ? (beforeBack.__canvas || beforeBack._canvas) : null;
                var r = origCreateContents.apply(this, arguments);
                var after = this.contents;
                if (after && after !== before) {
                    after.__hrpgWindowContents = this;
                    if (before && before.__hrpgWindowContents === this) {
                        before.__hrpgWindowContents = null;
                        if (beforeCanvas) releaseCanvasObj(beforeCanvas);
                        else release(before);
                    }
                }
                var afterBack = this.contentsBack;
                if (afterBack && afterBack !== beforeBack) {
                    preferCpu(afterBack);
                    afterBack.__hrpgWindowContentsBack = this;
                    if (beforeBack && beforeBack.__hrpgWindowContentsBack === this) {
                        beforeBack.__hrpgWindowContentsBack = null;
                        if (beforeBackCanvas) releaseCanvasObj(beforeBackCanvas);
                        else release(beforeBack);
                    }
                }
                return r;
            };
        }
        // Release scene canvases AFTER Scene_Base.terminate() completes (so
        // Scene_Map.terminate -> SceneManager.snapForBackground() captures the
        // intact Tilemap and Lightmask for the pause menu background), and
        // BEFORE the next scene's create() allocates new VRAM render targets.
        function releaseSceneOnce(scene) {
            if (!scene || scene.__hrpgSceneReleased) return;
            scene.__hrpgSceneReleased = true;
            held = heldByGlobals();
            try {
                releaseSceneTree(scene, 0);
                releaseDestroyed(scene);
            } finally {
                held = null;
            }
        }
        // Mark any Bitmap created/resized inside Window._refreshBack/_refreshFrame/_refreshCursor
        // as preferCpu BEFORE the first blt() so write-once window skins never pay
        // a 40-58 ms sceGxmCreateRenderTarget stall (covers MV resize and MZ _createCanvas).
        if (typeof Bitmap !== 'undefined' && Bitmap.prototype) {
            if (typeof Bitmap.prototype.resize === 'function' && !Bitmap.prototype.__hrpgResizeHooked) {
                Bitmap.prototype.__hrpgResizeHooked = true;
                var origBmResize = Bitmap.prototype.resize;
                Bitmap.prototype.resize = function(w, h) {
                    var r = origBmResize.apply(this, arguments);
                    if (window.__hrpgInWinSkin > 0) preferCpu(this);
                    return r;
                };
                // mv_image_adopt.js: this wrapper is ours, not a plugin's.
                Bitmap.prototype.resize.__hrpgOrig = origBmResize;
            }
            if (typeof Bitmap.prototype._createCanvas === 'function' && !Bitmap.prototype.__hrpgCreateCanvasHooked) {
                Bitmap.prototype.__hrpgCreateCanvasHooked = true;
                var origBmCreateCanvas = Bitmap.prototype._createCanvas;
                Bitmap.prototype._createCanvas = function(w, h) {
                    var r = origBmCreateCanvas.apply(this, arguments);
                    if (window.__hrpgInWinSkin > 0) preferCpu(this);
                    return r;
                };
            }
        }
        if (typeof SceneManager !== 'undefined' && typeof SceneManager.snapForBackground === 'function') {
            var origSnapBg = SceneManager.snapForBackground;
            var inSnapForBg = 0;
            var reusableBg = null;
            var reusableRt = null;
            var hookedBitmapSnap = false;
            var snapProbe = Bitmap && Bitmap.snap ? (Bitmap.snap.__hrpgOrigSnap || Bitmap.snap) : null;
            if (typeof Bitmap !== 'undefined' && typeof Bitmap.snap === 'function' &&
                typeof Graphics !== 'undefined' && typeof Graphics.isWebGL === 'function' &&
                !Graphics.isWebGL() && normSrc(snapProbe).indexOf('PIXI.RenderTexture.create') >= 0) {
                var origBitmapSnap = Bitmap.snap;
                var sizeBg = function(w, h) {
                    if (reusableBg && reusableBg.width === w && reusableBg.height === h) return;
                    if (reusableBg) release(reusableBg);
                    reusableBg = new Bitmap(w, h);
                    reusableRt = {
                        width: w,
                        height: h,
                        _canvasRenderTarget: {
                            canvas: reusableBg._canvas,
                            context: reusableBg._context,
                            resolution: 1
                        }
                    };
                };
                installBootCanvases(function() {
                    if (!(Graphics.width * Graphics.height >= 262144)) return;
                    sizeBg(Graphics.width, Graphics.height);
                    // A clear of a new canvas does nothing: draw, then clear.
                    reusableBg._context.fillRect(0, 0, 1, 1);
                    reusableBg._context.clearRect(0, 0, Graphics.width, Graphics.height);
                });
                Bitmap.snap = function(stage) {
                    if (inSnapForBg > 0 && !window.__hrpgNoReuseBgSnap &&
                        Graphics._renderer && typeof Graphics._renderer.render === 'function' &&
                        Graphics.width > 0 && Graphics.height > 0) {
                        if (stage && stage === SceneManager._scene &&
                            typeof window.__hrpgFlushMapVisuals === 'function') {
                            window.__hrpgFlushMapVisuals();
                        }
                        var w = Graphics.width, h = Graphics.height;
                        sizeBg(w, h);
                        var ctx = reusableBg._context;
                        ctx.setTransform(1, 0, 0, 1, 0, 0);
                        ctx.clearRect(0, 0, w, h);
                        if (stage) {
                            Graphics._renderer.render(stage, reusableRt);
                            if (stage.worldTransform && typeof stage.worldTransform.identity === 'function') {
                                stage.worldTransform.identity();
                            }
                        }
                        reusableBg._setDirty();
                        return reusableBg;
                    }
                    return origBitmapSnap.apply(this, arguments);
                };
                hookedBitmapSnap = true;
                console.log('[win-release] persistent Bitmap.snap FBO reuse on');
            }
            SceneManager.snapForBackground = function() {
                var prevBg = this._backgroundBitmap;
                inSnapForBg++;
                var r;
                try {
                    r = origSnapBg.apply(this, arguments);
                } finally {
                    inSnapForBg--;
                }
                if (prevBg && prevBg !== this._backgroundBitmap && prevBg !== reusableBg) release(prevBg);
                return r;
            };
            if (!hookedBitmapSnap) console.log('[win-release] snapForBackground release hook on');
        }
        if (typeof Scene_Base !== 'undefined' && typeof Scene_Base.prototype.detachReservation === 'function') {
            var origDetach = Scene_Base.prototype.detachReservation;
            Scene_Base.prototype.detachReservation = function() {
                var r = origDetach.apply(this, arguments);
                releaseSceneOnce(this);
                return r;
            };
        }
        // Persistent Spriteset_Map stash across Scene_MenuBase transitions
        // (MV & MZ): avoids destroying and rebuilding Tilemap layers, character
        // sprites, picture sprites, and lighting on every pause/item/equip close.
        //
        // A plugin child a surviving sprite still points at (YEP
        // EventMiniLabel's windows live in Sprite_Character._miniLabel,
        // balloons and animations in their owner's fields) belongs to the
        // stash and must not be destroyed with the scene's own extras: the
        // sprite keeps using it after the menu closes (a destroyed window
        // has this.transform === null, so positionMiniLabel throws).
        function spritesetChildIsOwned(sp, extra) {
            var chars = sp._characterSprites;
            if (!chars || !chars.length) return false;
            for (var i = 0; i < chars.length; i++) {
                var c = chars[i];
                if (!c || c === extra) continue;
                var keys = Object.keys(c);
                for (var k = 0; k < keys.length; k++) {
                    var key = keys[k];
                    if (key === 'parent' || key === 'children' || key === '_bitmap' || key === '_character') continue;
                    var v = c[key];
                    if (v === extra) return true;
                    if (Array.isArray(v) && v.indexOf(extra) !== -1) return true;
                }
            }
            return false;
        }
        var stashedMap = null;
        window.__hrpgStashedMapSpriteset = function() { return stashedMap && stashedMap.spriteset; };
        function discardStashedMap() {
            if (!stashedMap) return;
            var s = stashedMap.spriteset;
            stashedMap = null;
            if (s) {
                s.__hrpgStashed = false;
                releaseSceneTree(s, 1);
                if (typeof s.destroy === 'function' && !s._destroyed) {
                    try { s.destroy(); } catch (e) {}
                }
            }
        }
        function isMenuStashTarget(nextScene) {
            if (!nextScene || typeof Scene_MenuBase !== 'function') return false;
            if (!(nextScene instanceof Scene_MenuBase)) return false;
            if (typeof Scene_Load === 'function' && nextScene instanceof Scene_Load) return false;
            return true;
        }
        if (typeof Scene_Map === 'function' && Scene_Map.prototype &&
            typeof Scene_Map.prototype.createSpriteset === 'function' &&
            typeof Scene_Map.prototype.terminate === 'function' &&
            !window.__hrpgNoMapStash) {
            // MV 1.0-1.2 (Pixi 2) gave DisplayObject setStageReference but no
            // removeStageReference; only containers have it. The stock game
            // never detaches a map's sprites, the stash does, and ToneSprite
            // is a bare DisplayObject: opening the menu threw (#113).
            var doProto = typeof PIXI === 'object' && PIXI && PIXI.DisplayObject && PIXI.DisplayObject.prototype;
            if (doProto && typeof doProto.setStageReference === 'function' &&
                typeof doProto.removeStageReference !== 'function') {
                doProto.removeStageReference = function() {
                    if (this._interactive && this.stage) this.stage.dirty = true;
                    this.stage = null;
                };
            }
            var csSrc = normSrc(Scene_Map.prototype.createSpriteset);
            var csStockMv = 'function(){this._spriteset=newSpriteset_Map();this.addChild(this._spriteset);}';
            var csStockMz = 'function(){this._spriteset=newSpriteset_Map();this.addChild(this._spriteset);this._spriteset.update();}';
            // A plugin around it (Karryn's Prison: MOG_BattleHud) runs as it
            // always does, and is handed the kept sprites where the stock
            // function makes new ones. Only when it left the sprites as they
            // were made: what it had added to them would be there twice.
            var csPlain = csSrc === csStockMv || csSrc === csStockMz;
            var csWrapped = !csPlain && !isMz && !window.__hrpgNoWrappedMapStash &&
                typeof Spriteset_Map === 'function' && window.Spriteset_Map === Spriteset_Map;
            if (csPlain || csWrapped) {
                var origCreateSpriteset = Scene_Map.prototype.createSpriteset;
                var KeptClass = window.Spriteset_Map;
                var shapeOf = function(sp) {
                    var list = [];
                    [sp, sp._baseSprite, sp._tilemap].forEach(function(o) {
                        if (!o) return;
                        Object.keys(o).forEach(function(k) { list.push(k, o[k]); });
                        (o.children || []).forEach(function(c) { list.push(c); });
                    });
                    return list;
                };
                var sameShape = function(a, b) {
                    if (a.length !== b.length) return false;
                    for (var i = 0; i < a.length; i++) {
                        if (a[i] === b[i] || a[i] !== a[i] && b[i] !== b[i]) continue;
                        // Being added to the scene sets these.
                        if (/^(_?parent|stage|_bounds.*|_lastBoundsID|_boundsID)$/.test(String(a[i - 1]))) continue;
                        return false;
                    }
                    return true;
                };
                // Runs the plugins' createSpriteset with `make` in place of the class.
                var withMaker = function(scene, make) {
                    window.Spriteset_Map = make;
                    make.prototype = KeptClass.prototype;
                    try { return origCreateSpriteset.call(scene); }
                    finally { if (window.Spriteset_Map === make) window.Spriteset_Map = KeptClass; }
                };
                // Some cores destroy the sprites as the map ends (Karryn's Prison).
                var keepAlive = null;
                var spDestroy = KeptClass && KeptClass.prototype.destroy;
                if (csWrapped && typeof spDestroy === 'function') {
                    KeptClass.prototype.destroy = function() {
                        if (keepAlive !== null && keepAlive === this) return;
                        return spDestroy.apply(this, arguments);
                    };
                }
                var origMapTerminate = Scene_Map.prototype.terminate;
                Scene_Map.prototype.terminate = function() {
                    var sp = this._spriteset;
                    var shouldStash = sp && !sp._destroyed &&
                        typeof SceneManager !== 'undefined' && isMenuStashTarget(SceneManager._nextScene) &&
                        typeof $gameMap === 'object' && $gameMap && Array.isArray($gameMap._events) &&
                        (csPlain || sp.__hrpgKeepable === true && !window.__hrpgNoWrappedMapStash);
                    var r;
                    if (shouldStash) keepAlive = sp;
                    try { r = origMapTerminate.apply(this, arguments); }
                    finally { keepAlive = null; }
                    if (shouldStash && sp && !sp._destroyed) {
                        discardStashedMap();
                        if (typeof sp.__hrpgBaseChildren === 'number' && Array.isArray(sp.children) &&
                            sp.children.length > sp.__hrpgBaseChildren) {
                            // Children the old Scene_Map added itself (fade sprite,
                            // dark covers, family tree window) are rebuilt by the
                            // next Scene_Map and are dropped so they do not stack.
                            // Ones a spriteset character still owns stay.
                            var extras = sp.children.slice(sp.__hrpgBaseChildren);
                            for (var xi = 0; xi < extras.length; xi++) {
                                var extra = extras[xi];
                                if (!extra || spritesetChildIsOwned(sp, extra)) continue;
                                sp.removeChild(extra);
                                releaseSceneTree(extra, 1);
                                if (typeof extra.destroy === 'function' && !extra._destroyed) {
                                    try { extra.destroy(); } catch (e) {}
                                }
                            }
                        }
                        if (sp.parent === this) this.removeChild(sp);
                        sp.__hrpgStashed = true;
                        stashedMap = {
                            spriteset: sp,
                            mapRef: $gameMap,
                            mapId: $gameMap.mapId(),
                            tilesetId: $gameMap._tilesetId,
                            eventsLen: $gameMap._events.length
                        };
                    }
                    return r;
                };
                Scene_Map.prototype.createSpriteset = function() {
                    if (stashedMap) {
                        var st = stashedMap;
                        var ok = typeof $gameMap === 'object' && $gameMap &&
                            st.mapRef === $gameMap &&
                            st.mapId === $gameMap.mapId() &&
                            st.tilesetId === $gameMap._tilesetId &&
                            Array.isArray($gameMap._events) &&
                            st.eventsLen === $gameMap._events.length &&
                            st.spriteset && !st.spriteset._destroyed;
                        if (ok) {
                            stashedMap = null;
                            var s = st.spriteset;
                            s.__hrpgStashed = false;
                            var got;
                            if (csPlain) {
                                this._spriteset = s;
                                this.addChild(s);
                            } else {
                                got = withMaker(this, function() { return s; });
                            }
                            // YEP_GridFreeDoodads takes its sprites off as the
                            // map ends and only makes them with new characters.
                            if (Array.isArray(s._doodads) && s._doodads.length &&
                                typeof s.createDoodads === 'function' &&
                                s._doodads.some(function(d) { return d && !d.parent; })) s.createDoodads();
                            if (typeof s.update === 'function') s.update();
                            return got;
                        }
                        discardStashedMap();
                    }
                    if (!csPlain) {
                        var made = null, before = null, count = 0, base = 0;
                        var ret = withMaker(this, function() {
                            made = new KeptClass();
                            count++;
                            base = made.children.length;
                            before = shapeOf(made);
                            return made;
                        });
                        if (count === 1 && made && made === this._spriteset) {
                            var after = shapeOf(made);
                            made.__hrpgBaseChildren = base;
                            // (its own parent and the stage are set as it is added)
                            made.__hrpgKeepable = sameShape(before, after);
                        }
                        return ret;
                    }
                    var out = origCreateSpriteset.call(this);
                    if (this._spriteset && Array.isArray(this._spriteset.children)) {
                        this._spriteset.__hrpgBaseChildren = this._spriteset.children.length;
                    }
                    return out;
                };
                console.log('[win-release] persistent Spriteset_Map menu stash on');
            }
        }
        if (!isMz) installKeptMessage();
        installLateLists();
        lazyParts = installLazyWindowParts(isMz);
        installRestoreAhead();
        installOwnPictures();
        installPictureWait();
        if (typeof SceneManager !== 'undefined' && typeof SceneManager.changeScene === 'function') {
            var origChangeScene = SceneManager.changeScene;
            SceneManager.changeScene = function() {
                var prev = this._scene;
                if (this.isSceneChanging() && !this.isCurrentSceneBusy()) {
                    if (prev) noteLeavingScene(prev);
                    if (late && this._nextScene) late.begin();
                    if (lazyParts && this._nextScene) lazyParts.begin();
                }
                var r;
                try {
                    r = origChangeScene.apply(this, arguments);
                } catch (e) {
                    if (lazyParts) lazyParts.end();
                    leaving = null;
                    throw e;
                }
                leaving = null;
                if (prev && this._scene !== prev) {
                    releaseSceneOnce(prev);
                    if (lazyParts) lazyParts.prune(prev);
                    if (stashedMap && this._scene &&
                        !(typeof Scene_Map === 'function' && this._scene instanceof Scene_Map) &&
                        !isMenuStashTarget(this._scene)) {
                        discardStashedMap();
                    }
                    if (keptMessage) keptMessage.sceneChanged(this._scene);
                }
                return r;
            };
        }
        console.log('[win-release] window + post-terminate scene canvas release on');
    }

    // ---- Battle images: load before the fight, free after it ----------------
    //
    // A skill animation sheet (F&H: 960x768 or 960x1152) stays in the image
    // cache after its battle. Over a long session they fill the Vita's
    // texture memory, and then every new sheet fails to get a texture: each
    // failed draw cost ~1.1 s (F&H2 fights at 5 fps after a map tour).
    //
    // So each fight loads what it can use while it starts (the loading wait
    // and the battle transition hide it, and the first attack then draws at
    // full speed), and every Scene_Map start frees the battle images nothing
    // on screen still draws: skill animations, enemies, battle backgrounds.
    // Map character sheets stay cached (the 24M pixel cache cap exists to
    // keep them across battles). A freed image simply loads again next time.
    var battleImg = window.__hrpgBattleImages = {
        flushes: 0, released: 0, releasedPx: 0, preloads: 0, preloaded: 0
    };
    var kFlushFolders = ['img/animations/', 'img/enemies/', 'img/sv_enemies/',
                         'img/battlebacks1/', 'img/battlebacks2/'];
    var kMaxPreloadSheets = 24, kFirstSheets = 8;

    function isFlushKey(key) {
        for (var i = 0; i < kFlushFolders.length; i++) {
            if (key.indexOf(kFlushFolders[i]) !== -1) return true;
        }
        return false;
    }

    // Every bitmap the given display tree (or a scene's own fields) draws.
    function collectInUse(node, depth, used, seen) {
        if (!node || typeof node !== 'object' || depth > 14) return;
        if (seen.indexOf(node) !== -1) return;
        seen.push(node);
        var b = node._bitmap;
        if (b) used.push(b);
        if (node._bitmap1) used.push(node._bitmap1);
        if (node._bitmap2) used.push(node._bitmap2);
        if (Array.isArray(node.bitmaps)) {
            for (var t = 0; t < node.bitmaps.length; t++) if (node.bitmaps[t]) used.push(node.bitmaps[t]);
        }
        var ch = node.children;
        if (ch && ch.length) {
            for (var i = 0; i < ch.length; i++) collectInUse(ch[i], depth + 1, used, seen);
        }
        if (depth === 0) {
            var keys = Object.keys(node);
            for (var k = 0; k < keys.length; k++) {
                var key = keys[k];
                if (key === 'parent' || key === '_parent' || key === 'children') continue;
                var val = node[key];
                if (val && typeof val === 'object' && Array.isArray(val.children))
                    collectInUse(val, 1, used, seen);
            }
        }
    }

    function releaseCachedBitmap(b) {
        if (!b || b.__hrpgShared) return 0;
        var px = (b.width * b.height) || 0;
        var cvs = [b.__canvas, b._canvas, b._image && b._image.__canvas];
        for (var i = 0; i < cvs.length; i++) {
            var cv = cvs[i];
            if (cv && !cv.__hrpgShared && typeof cv.__hrpgRelease === 'function') cv.__hrpgRelease();
        }
        return px;
    }

    // MV keeps ImageCache entries ({bitmap, reservationId}) keyed path:hue;
    // MZ keeps bitmaps in ImageManager._cache keyed by url.
    function cacheEntries() {
        var out = [];
        if (typeof ImageManager === 'undefined') return out;
        var mv = ImageManager._imageCache && ImageManager._imageCache._items;
        if (mv) {
            Object.keys(mv).forEach(function(k) {
                var it = mv[k];
                if (it && !it.reservationId) out.push({ store: mv, key: k, bitmap: it.bitmap });
            });
        } else if (ImageManager._cache && typeof ImageManager._cache === 'object') {
            var mz = ImageManager._cache;
            Object.keys(mz).forEach(function(k) { out.push({ store: mz, key: k, bitmap: mz[k] }); });
        }
        return out;
    }

    function flushBattleImages(scene, why) {
        if (window.__hrpgBattleImagesOff) return;
        var entries = cacheEntries().filter(function(e) { return isFlushKey(e.key); });
        if (!entries.length) return;
        var used = [];
        collectInUse(scene, 0, used, []);
        var stashed = typeof window.__hrpgStashedMapSpriteset === 'function' ? window.__hrpgStashedMapSpriteset() : null;
        if (stashed) collectInUse(stashed, 1, used, []);
        var n = 0, px = 0;
        for (var i = 0; i < entries.length; i++) {
            var e = entries[i], b = e.bitmap;
            if (b && used.indexOf(b) !== -1) continue;
            if (b && typeof b.isReady === 'function' && !b.isReady()) continue; // still loading
            delete e.store[e.key];
            px += releaseCachedBitmap(b);
            n++;
        }
        battleImg.flushes++;
        battleImg.released += n;
        battleImg.releasedPx += px;
        if (n) console.log('[battle-img] ' + why + ': freed ' + n + ' images (' +
                           (px / 1e6).toFixed(1) + 'M px), kept ' + (entries.length - n) + ' in use');
    }

    // Animation ids a fight can show, in two lists. "first": what the
    // opening turns use (the enemies' skills, also enemies a troop event turns
    // them into, troop "Show Battle Animation" commands, normal attacks). The
    // fight waits for these. "later": the rest of the party's skills and
    // battle items, loaded one at a time once the fight runs (Trench Face:
    // waiting for all of them froze the battle start 1.4 s).
    function battleAnimationIds() {
        var first = [], later = [], seenIds = {};
        function add(list, id) {
            if (id > 0 && !seenIds[id] && $dataAnimations[id]) { seenIds[id] = true; list.push(id); }
        }
        function addSkill(list, sid) { var s = $dataSkills[sid]; if (s) add(list, s.animationId); }
        var enemyIds = [];
        $gameTroop.members().forEach(function(m) { enemyIds.push(m.enemyId()); });
        var troop = $gameTroop.troop && $gameTroop.troop();
        if (troop && troop.pages) {
            troop.pages.forEach(function(p) {
                (p.list || []).forEach(function(c) {
                    if (c.code === 336 && c.parameters) enemyIds.push(c.parameters[1]);
                    if (c.code === 337 && c.parameters) add(first, c.parameters[1]);
                });
            });
        }
        enemyIds.forEach(function(eid) {
            var en = $dataEnemies[eid];
            if (en && en.actions) en.actions.forEach(function(a) { addSkill(first, a.skillId); });
        });
        var members = $gameParty.battleMembers();
        members.forEach(function(a) {
            if (typeof a.attackAnimationId1 === 'function') add(first, a.attackAnimationId1());
            if (typeof a.attackAnimationId2 === 'function') add(first, a.attackAnimationId2());
        });
        members.forEach(function(a) {
            a.skills().forEach(function(s) { if (s) add(later, s.animationId); });
        });
        $gameParty.items().forEach(function(it) {
            if (it && (it.occasion === 0 || it.occasion === 1)) add(later, it.animationId);
        });
        return { first: first, later: later };
    }

    // Only files that exist: a missing one would put MV's "Loading Error"
    // screen up for a sheet the fight might never have shown. Looking for a
    // file that is not there is the slow case on the memory card (65-200 ms),
    // so a game with encrypted pictures is asked for the encrypted one first,
    // and no name is looked up twice.
    var sheetFound = {};
    function animationSheetExists(name) {
        var key = '$' + name;
        if (key in sheetFound) return sheetFound[key];
        var fe = window.__hrpgFileExists;
        var p = 'img/animations/' + name + '.png';
        return sheetFound[key] = !!(typeof Decrypter !== 'undefined' && Decrypter.hasEncryptedImages &&
            typeof Decrypter.extToEncryptExt === 'function' && fe(Decrypter.extToEncryptExt(p)) ||
            fe(p) || fe(p + '_'));
    }

    var laterSheets = [];
    function sheetNames(ids, out) {
        for (var i = 0; i < ids.length; i++) {
            var an = $dataAnimations[ids[i]];
            var names = [[an.animation1Name, an.animation1Hue], [an.animation2Name, an.animation2Hue]];
            for (var j = 0; j < 2; j++) {
                if (!names[j][0]) continue;
                var dup = false;
                for (var k = 0; k < out.length; k++) if (out[k][0] === names[j][0] && out[k][1] === (names[j][1] || 0)) dup = true;
                if (!dup) out.push([names[j][0], names[j][1] || 0]);
            }
        }
        return out;
    }
    function loadSheet(sheet) {
        if (!animationSheetExists(sheet[0])) return false;
        // Its texture is made as it loads. Do not draw from it here: a small
        // target is drawn by the CPU, which decodes the whole sheet again on
        // the game thread (0.3-0.7 s each in Demons Roots).
        ImageManager.loadAnimation(sheet[0], sheet[1]);
        return true;
    }

    function preloadBattleAnimations() {
        laterSheets = [];
        if (window.__hrpgBattleImagesOff || typeof window.__hrpgFileExists !== 'function') return;
        if (typeof ImageManager === 'undefined' || typeof ImageManager.loadAnimation !== 'function') return;
        var ids;
        try { ids = battleAnimationIds(); } catch (e) { return; }
        var first = sheetNames(ids.first, []), sheets = 0;
        for (var i = 0; i < first.length; i++) {
            if (sheets < kFirstSheets) { if (loadSheet(first[i])) sheets++; }
            else laterSheets.push(first[i]);
        }
        var later = sheetNames(ids.later, first.slice());
        for (var j = first.length; j < later.length && laterSheets.length < kMaxPreloadSheets; j++)
            laterSheets.push(later[j]);
        battleImg.preloads++;
        battleImg.preloaded += sheets;
        console.log('[battle-img] preload ' + sheets + ' animation sheets now, ' + laterSheets.length + ' during the fight');
    }

    // One later sheet every 20 frames while the fight runs.
    if (typeof Scene_Battle !== 'undefined' && Scene_Battle.prototype &&
        typeof Scene_Battle.prototype.update === 'function') {
        var battleUpdate = Scene_Battle.prototype.update;
        var laterTick = 0;
        Scene_Battle.prototype.update = function() {
            var r = battleUpdate.apply(this, arguments);
            if (laterSheets.length && ++laterTick >= 20) {
                laterTick = 0;
                try { loadSheet(laterSheets.shift()); } catch (e) { laterSheets = []; }
            }
            return r;
        };
    }

    if (typeof BattleManager !== 'undefined' && typeof BattleManager.setup === 'function') {
        var origSetup = BattleManager.setup;
        BattleManager.setup = function() {
            var r = origSetup.apply(this, arguments);
            preloadBattleAnimations();
            return r;
        };
    }
    if (typeof Scene_Map !== 'undefined' && Scene_Map.prototype &&
        typeof Scene_Map.prototype.start === 'function') {
        var mapStartFlush = Scene_Map.prototype.start;
        Scene_Map.prototype.start = function() {
            var r = mapStartFlush.apply(this, arguments);
            try { flushBattleImages(this, 'map start'); } catch (e) {}
            return r;
        };
    }

    var bootStart = Scene_Boot.prototype.start;
    Scene_Boot.prototype.start = function() {
        apply();
        return bootStart.apply(this, arguments);
    };
    if (typeof Scene_Title !== 'undefined' && Scene_Title.prototype &&
        typeof Scene_Title.prototype.start === 'function') {
        var titleStart = Scene_Title.prototype.start;
        Scene_Title.prototype.start = function() {
            apply();
            return titleStart.apply(this, arguments);
        };
    }
    if (typeof Scene_Map !== 'undefined' && Scene_Map.prototype &&
        typeof Scene_Map.prototype.start === 'function') {
        var mapStart = Scene_Map.prototype.start;
        Scene_Map.prototype.start = function() {
            apply();
            return mapStart.apply(this, arguments);
        };
    }
})();
