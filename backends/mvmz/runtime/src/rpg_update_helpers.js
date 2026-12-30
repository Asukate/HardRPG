/* Avoid redundant depth sorting in RPG Maker MV/MZ tile maps.
 * Load after the engine scripts, before game plugins register their hooks.
 */
(function () {
    'use strict';
    const tp = Tilemap.prototype, sort = tp._sortChildren, compare = tp._compareChildOrder;
    const arraySort = Array.prototype.sort;
    tp._sortChildren = function () {
        const children = this.children;
        if (this._compareChildOrder !== compare || children.sort !== arraySort)
            return sort.apply(this, arguments);
        let pz, py, pi;
        for (let i = 0; i < children.length; i++) {
            const child = children[i], z = child.z, y = child.y, id = child.spriteId;
            // Non-numeric keys can make the stock comparator non-transitive.
            if (typeof z !== 'number' || z !== z || typeof y !== 'number' || y !== y ||
                (i && (pz > z || (pz === z && py > y))))
                return sort.apply(this, arguments);
            if (i && pz === z && py === y) {
                // Layers with no spriteId compare as equal at the same depth.
                // Mixed groups and explicit ID properties keep the stock path.
                const missingIds = pi === undefined && id === undefined &&
                    !('spriteId' in children[i - 1]) && !('spriteId' in child);
                if (!missingIds && (typeof pi !== 'number' || pi !== pi ||
                    typeof id !== 'number' || id !== id || pi > id))
                    return sort.apply(this, arguments);
            }
            pz = z; py = y; pi = id;
        }
    };
    tp._sortChildren.__hrpgSortHelper = true;

    // In Chromium/NW.js the <script> tags inserted by PluginManager.setup run
    // only after the setup loop returns, so every plugin sees the complete
    // PluginManager._scripts list and all parameters while it evaluates.
    // Scripts load synchronously here, so run the game's own setup with
    // loadScript queued, then load the queued scripts in order. MV3D reads
    // PluginManager._scripts at eval time to pick its own parameter set (#73).
    // The game's setup must still be the one that runs: Magical Girl Konoha
    // replaces it with one that also loads 36 KonohaSystem/* #include modules
    // (#70), which a stock re-implementation silently dropped.
    if (typeof PluginManager !== 'undefined' &&
        typeof PluginManager.setup === 'function' &&
        typeof PluginManager.loadScript === 'function') {
        const origSetup = PluginManager.setup;
        // Plugins wrap MV's functions and keep the original in a closure, so
        // later nobody can tell what such a chain ends in. For the functions
        // the speedups ask about, note every version as it appears: the game's
        // own first, then one entry for each plugin that replaced it.
        const watched = {
            Sprite_Character: ['update', 'updateBitmap', 'isImageChanged', 'updateFrame', 'updatePosition', 'updateOther',
                'updateAnimation', 'setupAnimation', 'updateBalloon', 'setupBalloon', 'updateVisibility', 'isBalloonPlaying', 'isAnimationPlaying'],
            Sprite: ['update'],
            Sprite_Picture: ['update', 'updateBitmap'],
            Scene_Battle: ['commandSkill'],
            BattleManager: ['endTurn']
        };
        const layers = globalThis.__hrpgLayers = {};
        const owner = c => { const o = globalThis[c]; return o && (c === 'BattleManager' ? o : o.prototype); };
        const noteLayers = function (plugin) {
            for (const c in watched) {
                const o = owner(c);
                if (!o) continue;
                for (const k of watched[c]) {
                    const list = layers[c + '.' + k] || (layers[c + '.' + k] = []), f = o[k];
                    if (typeof f === 'function' && (!list.length || list[list.length - 1].f !== f)) list.push({ f: f, plugin: plugin });
                }
            }
        };
        // MV's own "choose a skill type". A stand-in with the same source text
        // calls whatever __hrpgStock holds, so the battle speedups can still
        // replace it after plugins have wrapped it.
        const standIn = function (o, k) {
            if (!o || typeof o[k] !== 'function') return;
            const home = globalThis.__hrpgStock || (globalThis.__hrpgStock = {}), f = o[k];
            home[k] = f;
            o[k] = function () { return home[k].apply(this, arguments); };
            o[k].toString = () => Function.prototype.toString.call(f);
        };
        PluginManager.setup = function (plugins) {
            standIn(owner('Scene_Battle'), 'commandSkill');
            noteLayers('');
            const realLoad = this.loadScript;
            const queued = [];
            this.loadScript = function (name) { queued.push(name); };
            try {
                origSetup.apply(this, arguments);
            } finally {
                this.loadScript = realLoad;
            }
            for (let i = 0; i < queued.length; i++) { this.loadScript(queued[i]); noteLayers(queued[i]); }
            if (globalThis.__hrpgLimitSkeletons) globalThis.__hrpgLimitSkeletons();
        };
    }
})();

/* PictureSpine.js loads every animation skeleton it lists at the title screen.
 * Magical Girl Konoha lists 230 (64 MB of JSON), more than the Vita's script
 * memory (#70). The plugin has its own "disable auto loading" option: a
 * skeleton is then loaded when it is first shown, and its sprite waits for it.
 * Turn it on for long lists, and keep only the newest skeletons. A sprite on
 * screen holds its own reference, so dropping an entry never affects it; the
 * plugin loads it again the next time ({} is its own "not loaded" mark).
 */
(function () {
    'use strict';
    if (typeof PluginManager === 'undefined' || typeof PluginManager.setParameters !== 'function') return;
    const KEEP = 24, set = PluginManager.setParameters;
    let limited = false;
    PluginManager.setParameters = function (name, parameters) {
        if (name === 'PictureSpine' && parameters && 'disable auto loading' in parameters) {
            let files = [];
            try { files = JSON.parse(parameters['json file']); } catch (e) { /* the plugin copes */ }
            if (Array.isArray(files) && files.length > KEEP) {
                limited = true;
                parameters = Object.assign({}, parameters, {'disable auto loading': 'true'});
            }
        }
        return set.call(this, name, parameters);
    };
    globalThis.__hrpgLimitSkeletons = function () {
        const Spine = globalThis.Game_Spine;
        if (!limited || !Spine || typeof Spine.loadSkeleton !== 'function' ||
            typeof Spine.spineData !== 'function' || typeof Spine.fullName !== 'function') return;
        limited = false;
        const load = Spine.loadSkeleton, recent = [];
        Spine.loadSkeleton = function (name) {
            const full = this.fullName(name), data = this.spineData();
            if (data[full] && !('animations' in data[full])) {
                recent.push(full);
                for (let i = 0; recent.length > KEEP && i < recent.length - 1;) {
                    // null = still loading: leave it for the next time.
                    if (data[recent[i]]) data[recent.splice(i, 1)[0]] = {}; else i++;
                }
            }
            return load.apply(this, arguments);
        };
    };
})();

/* Event loops that only wait for a button or a switch.
 * "Loop { If OK is pressed: Break Loop }" with no Wait inside runs until
 * checkFreeze stops it: 100,000 commands every frame. A PC browser does that
 * in a few milliseconds; the Vita needs seconds per frame, so the game looks
 * frozen and a short button press is lost (Escaped Chasm, issue 64).
 * When every command that can run before Repeat Above only reads state
 * (conditional branches, comments), nothing it reads can change before the
 * next frame, so running the body once per frame gives the same result as
 * running it 100,000 times. Such a loop yields at Repeat Above.
 * Commands that do something are fine when a Break Loop always follows them in
 * the same branch: once they run, the loop is over (In Stars and Time, #75).
 * A Script condition is usually a plain check, but it may call anything, so
 * those loops get SCRIPT_TRIES passes a frame; one that visibly changes
 * something, or asks for a random number or the time, is left alone.
 */
(function () {
    'use strict';
    if (typeof Game_Interpreter === 'undefined') return;
    const proto = Game_Interpreter.prototype, repeat = proto.command413;
    if (typeof repeat !== 'function') return;
    // 0 end, 108/408 comment, 111 branch, 411 else, 412 end branch, 113 break, 112 loop.
    const READ_ONLY = new Set([0, 108, 408, 111, 411, 412, 113, 112]);
    const JUMPS = new Set([112, 118, 119, 413]);   // loops and labels
    const CHANGES = /\+\+|--|(^|[^=!<>])=(?![=>])|<<=|>>=|random|Date|\bnow\b|\bnew\b|=>|function|\b(?:push|pop|shift|unshift|splice|delete)\b/i;
    const SCRIPT_TRIES = 16;
    const NEVER = 0, ONCE = 1, SCRIPT = 2;
    const loopKinds = new WeakMap();   // list -> Map(loop index -> kind)
    const passes = new WeakMap();      // interpreter -> {frame, index, count}

    // Does the branch holding the command at i always reach a Break Loop after it?
    function endsInBreak(list, i, loopIndent) {
        const indent = list[i].indent;
        if (indent <= loopIndent + 1) return false;
        for (; i < list.length; i++) {
            const c = list[i];
            if (!c || c.indent < indent || JUMPS.has(c.code)) return false;
            if (c.indent === indent && c.code === 113) return true;
        }
        return false;
    }

    function loopKind(list, start) {
        const loop = list[start];
        if (!loop || loop.code !== 112) return NEVER;
        let kind = ONCE, nested = false, effects = false;
        for (let i = start + 1; i < list.length; i++) {
            const c = list[i];
            if (!c) return NEVER;
            if (c.code === 413 && c.indent === loop.indent) return nested && effects ? NEVER : kind;
            if (c.code === 112) nested = true;
            if (!READ_ONLY.has(c.code)) {
                if (!endsInBreak(list, i, loop.indent)) return NEVER;
                effects = true;
            } else if (c.code === 111) {
                if (!c.parameters) return NEVER;
                if (c.parameters[0] === 12) {
                    if (CHANGES.test(String(c.parameters[1]))) return NEVER;
                    kind = SCRIPT;
                }
            }
        }
        return NEVER;
    }

    proto.command413 = function () {
        const result = repeat.apply(this, arguments);
        const list = this._list, index = this._index;
        if (!result || !Array.isArray(list)) return result;
        let known = loopKinds.get(list);
        if (!known) loopKinds.set(list, known = new Map());
        let kind = known.get(index);
        if (kind === undefined) known.set(index, kind = loopKind(list, index));
        if (kind === NEVER) return result;
        // false ends this frame's update; the loop resumes at its start next frame.
        if (kind === ONCE) return false;
        const frame = Graphics.frameCount;
        let p = passes.get(this);
        if (!p) passes.set(this, p = {frame: -1, index: -1, count: 0});
        if (p.frame !== frame || p.index !== index) { p.frame = frame; p.index = index; p.count = 0; }
        return ++p.count >= SCRIPT_TRIES ? false : result;
    };
})();

// Keep the last four maps in memory, so closing the menu or going back through
// a door does not read and parse the file again. The stock engine parses a fresh
// copy every time, and plugins rely on it: they write into $dataMap while the
// map is running (an event's note turned into a number, tiles changed, events
// added). A map that no longer matches its stamp is therefore loaded again.
(function () {
    'use strict';
    // Every value but the command lists: reading those would parse deferred ones.
    // The stock fields are read by name. V8 is quick at that, while a loop over
    // the keys took 200-260 ms for Fear & Hunger's first map (894 pages), at
    // every load. An object with other keys than the stock ones gets that loop.
    const count = o => o !== null && typeof o === 'object' ? Object.keys(o).length : -1;
    function mapStamp(map) {
        const out = [];
        function values(o, deep) {
            for (const k in o) {
                if (k === 'list' || k === 'data' || k === 'events' || k === 'pages') continue;
                const v = o[k];
                out.push(k);
                if (v === null || typeof v !== 'object') out.push(v);
                else if (Array.isArray(v)) out.push(v.length);
                else if (deep) values(v, false);
            }
        }
        const plain = v => v === null || typeof v !== 'object';
        function page(p) {
            const c = p && p.conditions, i = p && p.image, r = p && p.moveRoute;
            if (count(p) !== 13 || count(c) !== 13 || count(i) !== 5 || count(r) !== 4 ||
                !plain(c.selfSwitchCh) || !plain(i.characterName)) {
                out.push('other');
                values(p, true);
                return;
            }
            out.push(p.directionFix, p.moveFrequency, p.moveSpeed, p.moveType, p.priorityType, p.stepAnime,
                     p.through, p.trigger, p.walkAnime,
                     c.actorId, c.actorValid, c.itemId, c.itemValid, c.selfSwitchCh, c.selfSwitchValid,
                     c.switch1Id, c.switch1Valid, c.switch2Id, c.switch2Valid,
                     c.variableId, c.variableValid, c.variableValue,
                     i.tileId, i.characterName, i.direction, i.pattern, i.characterIndex,
                     r.repeat, r.skippable, r.wait);
        }
        values(map, true);
        const events = map.events || [];
        out.push(events.length);
        for (let i = 0; i < events.length; i++) {
            const ev = events[i];
            if (!ev) { out.push(null); continue; }
            values(ev, true);
            const pages = ev.pages || [];
            out.push(pages.length);
            for (let j = 0; j < pages.length; j++) page(pages[j]);
        }
        // One call into V8 for the copy; comparing waits for the next visit.
        return {tiles: new Int32Array(map.data || []), values: out};
    }

    function same(a, b) {
        if (a.length !== b.length) return false;
        for (let i = 0; i < a.length; i++) if (a[i] !== b[i]) return false;
        return true;
    }
    const sameStamp = (a, b) => same(a.values, b.values) && same(a.tiles, b.tiles);

    // Plugins keep what they work out on the map and its events (Yanfly's
    // footstep sounds on every map of Fear & Hunger 2), and each visit read the
    // file again for it. A copy without the added fields is as good as new;
    // the stamp then tells whether anything else changed. New objects, as
    // deleting fields would make V8 slow with the map from then on.
    const keyCount = o => o ? Object.keys(o).length : 0;
    function firstKeys(o, n) {
        const keys = Object.keys(o);
        if (keys.length <= n) return o;
        const copy = {};
        for (let i = 0; i < n; i++) copy[keys[i]] = o[keys[i]];
        return copy;
    }
    function withoutAdded(kept) {
        const events = kept.map.events;
        const map = firstKeys(kept.map, kept.keys);
        if (!Array.isArray(events) || events.length !== kept.eventKeys.length) return map;
        let clean = null;
        for (let i = 0; i < events.length; i++) {
            const ev = events[i];
            if (!ev || typeof ev !== 'object') continue;
            const e = firstKeys(ev, kept.eventKeys[i]);
            if (e !== ev) (clean || (clean = events.slice()))[i] = e;
        }
        if (!clean) return map;
        const copy = map === kept.map ? Object.assign({}, map) : map;
        copy.events = clean;
        return copy;
    }

    // Called once the plugins are loaded. Returns false when there is nothing to do.
    globalThis.__hrpgInstallMapCache = function (limit) {
        if (typeof DataManager === 'undefined' || typeof DataManager.loadMapData !== 'function' ||
            typeof DataManager.onLoad !== 'function' || DataManager.__vitaMapCache) return false;
        DataManager.__vitaMapCache = true;
        const load = DataManager.loadMapData, onLoad = DataManager.onLoad;
        const maps = new Map();
        let pending = 0;
        DataManager.loadMapData = function (mapId) {
            pending = mapId > 0 ? mapId : 0;
            const kept = pending && maps.get(mapId);
            if (kept) {
                maps.delete(mapId);
                // Off: ux0:/data/runtime_no_map_clean.flag
                if (!(window.__hrpgFlags && window.__hrpgFlags.noMapClean)) kept.map = withoutAdded(kept);
                if (sameStamp(mapStamp(kept.map), kept.stamp)) {
                    maps.set(mapId, kept);
                    window.$dataMap = kept.map;
                    pending = 0;
                    return;
                }
            }
            if (kept) console.log('[map-cache] map ' + mapId + ' was changed: read again');
            return load.apply(this, arguments);
        };
        DataManager.onLoad = function (object) {
            const r = onLoad.apply(this, arguments);
            if (object && object === window.$dataMap && pending > 0) {
                maps.delete(pending);
                maps.set(pending, {map: object, stamp: mapStamp(object), keys: keyCount(object),
                                   eventKeys: (object.events || []).map(keyCount)});
                while (maps.size > limit) maps.delete(maps.keys().next().value);
                pending = 0;
            }
            return r;
        };
        return true;
    };
})();
