// HardRPG MV logic speedups. Same game state, less repeated work.
// Applied once, after every plugin has loaded (the runtime calls
// __hrpgApplyLogicFast() from Scene_Boot.start).
function __hrpgApplyLogicFast() {
    if (window.__hrpgLogicFast) return;
    window.__hrpgLogicFast = true;
    try { __hrpgApplyCharLogicFast(); } catch (e) { console.log('[logic-fast] character shortcuts failed: ' + e); }

    var pureEpoch = 0;
    function src(f) { return f ? String(f).replace(/\s+/g, '') : ''; }
    function srcNoComments(f) {
        return f ? String(f).replace(/\/\*[\s\S]*?\*\//g, '').replace(/\/\/[^\n]*/g, '').replace(/\s+/g, '') : '';
    }
    function srcLet(f) {
        return f ? String(f).replace(/\/\*[\s\S]*?\*\//g, '').replace(/\/\/[^\n]*/g, '').replace(/\b(?:const|let)\b/g, 'var').replace(/\s+/g, '') : '';
    }
    function sameFn(a, b) {
        return a === b || !!(a && a.__profOriginal === b);
    }
    // The game's own Sprite_Character methods, before any of the replacements
    // below (mv_natives.js runs first and keeps the update it replaced).
    var gameCharSprite = {};
    if (typeof Sprite_Character === 'function') {
        CHAR_SPRITE_STEPS.forEach(function(k) { gameCharSprite[k] = Sprite_Character.prototype[k]; });
        var walkUpdate = gameCharSprite.update;   // pixi_walk_fast.js may have loaded first
        if (walkUpdate && walkUpdate.__hrpgGameUpdate) gameCharSprite.update = walkUpdate.__hrpgGameUpdate;
        var nReplaced = window.__mvNatives && window.__mvNatives.replaced;
        if (nReplaced && nReplaced['Sprite_Character.update']) gameCharSprite.update = nReplaced['Sprite_Character.update'];
    }

    // A. Image preloading. MV re-scans an event's whole command list (and every
    // common event it calls) for images each time its interpreter starts, which
    // for parallel events is nearly every tick. Worse, stock requestImages walks
    // inside untaken `111` conditional branches, so parallel outfit common events
    // (e.g. F&H CE 39..65) queue 40+ huge character/face sheets for actors not in
    // the party (29 MB VRAM + 35 s of decode stalls on map entry). Scan each list
    // at most once, and for large branching lists only prefetch top-level images
    // before the first conditional branch (later branches load on demand).
    var requestImages = Game_Interpreter.requestImages;
    if (typeof requestImages === 'function') {
        var scanned = new WeakSet();
        var reqSrc = srcNoComments(requestImages);
        var stockReq = reqSrc === 'function(list,commonList){if(!list)return;list.forEach(function(command){varparams=command.parameters;switch(command.code){case101:ImageManager.requestFace(params[0]);break;case117:varcommonEvent=$dataCommonEvents[params[0]];if(commonEvent){if(!commonList){commonList=[];}if(!commonList.contains(params[0])){commonList.push(params[0]);Game_Interpreter.requestImages(commonEvent.list,commonList);}}break;case129:varactor=$gameActors.actor(params[0]);if(actor&&params[1]===0){varname=actor.characterName();ImageManager.requestCharacter(name);}break;case205:if(params[1]){params[1].list.forEach(function(command){varparams=command.parameters;if(command.code===Game_Character.ROUTE_CHANGE_IMAGE){ImageManager.requestCharacter(params[0]);}});}break;case212:case337:if(params[1]){varanimation=$dataAnimations[params[1]];varname1=animation.animation1Name;varname2=animation.animation2Name;varhue1=animation.animation1Hue;varhue2=animation.animation2Hue;ImageManager.requestAnimation(name1,hue1);ImageManager.requestAnimation(name2,hue2);}break;case216:if(params[0]===0){$gamePlayer.followers().forEach(function(follower){varname=follower.characterName();ImageManager.requestCharacter(name);});}break;case231:ImageManager.requestPicture(params[1]);break;case282:vartileset=$dataTilesets[params[0]];tileset.tilesetNames.forEach(function(tilesetName){ImageManager.requestTileset(tilesetName);});break;case283:if($gameParty.inBattle()){ImageManager.requestBattleback1(params[0]);ImageManager.requestBattleback2(params[1]);}break;case284:if(!$gameParty.inBattle()){ImageManager.requestParallax(params[0]);}break;case322:ImageManager.requestCharacter(params[1]);ImageManager.requestFace(params[3]);ImageManager.requestSvActor(params[5]);break;case323:varvehicle=$gameMap.vehicle(params[0]);if(vehicle){ImageManager.requestCharacter(params[1]);}break;case336:varenemy=$dataEnemies[params[1]];varname=enemy.battlerName;varhue=enemy.battlerHue;if($gameSystem.isSideView()){ImageManager.requestSvEnemy(name,hue);}else{ImageManager.requestEnemy(name,hue);}break;}});}' ||
                       reqSrc === 'function(list,commonList){if(!list)return;list.forEach(function(command){varparams=command.parameters;switch(command.code){case101:ImageManager.requestFace(params[0]);break;case117:varcommonEvent=$dataCommonEvents[params[0]];if(commonEvent){if(!commonList){commonList=[];}if(!commonList.contains(params[0])){commonList.push(params[0]);Game_Interpreter.requestImages(commonEvent.list,commonList);}}break;case205:params[1].list.forEach(function(command){varparams=command.parameters;if(command.code===Game_Character.ROUTE_CHANGE_IMAGE){ImageManager.requestCharacter(params[0]);}});break;case231:ImageManager.requestPicture(params[1]);break;case322:ImageManager.requestCharacter(params[1]);ImageManager.requestFace(params[3]);ImageManager.requestSvActor(params[5]);break;case323:varvehicle=$gameMap.vehicle(params[0]);if(vehicle){ImageManager.requestCharacter(params[1]);}break;case332:varanimation=$dataAnimations[params[1]];if(animation){if(animation.animation1Name){ImageManager.requestAnimation(animation.animation1Name,animation.animation1Hue);}if(animation.animation2Name){ImageManager.requestAnimation(animation.animation2Name,animation.animation2Hue);}}break;}});}';
        Game_Interpreter.requestImages = function(list, commonList) {
            if (!list) return;
            if (commonList === undefined) {
                if (scanned.has(list)) return;
                scanned.add(list);
            }
            if (stockReq && list.length > 32 &&
                !(typeof Utils !== 'undefined' && Utils.RPGMAKER_NAME === 'MZ')) {
                var head = [];
                for (var i = 0; i < list.length && head.length < 16; i++) {
                    var cmd = list[i];
                    if (!cmd || cmd.code === 111) break;
                    if (cmd.indent === 0) head.push(cmd);
                }
                if (head.length === 0) return;
                return requestImages.call(this, head, commonList);
            }
            return requestImages.call(this, list, commonList);
        };
    }

    // B. Event refresh. Every switch/variable/self switch write asks the map to
    // re-check every event's page conditions, even when the value did not
    // change. Skip writes that store exactly the value already stored; any real
    // change still goes through every plugin's setValue and refreshes.
    var metaRe = /<(?:Global|Global Meta|Local|Local Meta|Meta)>/i;
    function metaIds(names) {
        var out = [];
        for (var i = 0; i < names.length; i++) out[i] = !!(names[i] && metaRe.test(names[i]));
        return out;
    }
    var metaSw = null, metaVar = null;
    var swShadow = new Uint8Array(4096);
    var varShadow = new Float64Array(4096);
    var varTag = new Uint8Array(4096); // 0=unset/0, 1=finite number, 2=non-numeric
    var swShadowSrc = null, varShadowSrc = null;
    function growSwShadow(need) {
        var cap = swShadow.length;
        while (cap <= need) cap <<= 1;
        var next = new Uint8Array(cap);
        next.set(swShadow);
        swShadow = next;
    }
    function growVarShadow(need) {
        var cap = varShadow.length;
        while (cap <= need) cap <<= 1;
        var nv = new Float64Array(cap), nt = new Uint8Array(cap);
        nv.set(varShadow); nt.set(varTag);
        varShadow = nv; varTag = nt;
    }
    function syncShadows() {
        var gs = typeof $gameSwitches === 'object' && $gameSwitches ? $gameSwitches._data : null;
        if (gs && gs !== swShadowSrc) {
            swShadowSrc = gs;
            if (gs.length > swShadow.length) growSwShadow(gs.length);
            swShadow.fill(0);
            for (var si = 0, sl = gs.length; si < sl; si++) {
                if (gs[si]) swShadow[si] = 1;
            }
        }
        var gv = typeof $gameVariables === 'object' && $gameVariables ? $gameVariables._data : null;
        if (gv && gv !== varShadowSrc) {
            varShadowSrc = gv;
            if (gv.length > varShadow.length) growVarShadow(gv.length);
            varShadow.fill(0);
            varTag.fill(0);
            for (var vi = 0, vl = gv.length; vi < vl; vi++) {
                var val = gv[vi];
                if (typeof val === 'number' && val === val) {
                    varShadow[vi] = val; varTag[vi] = 1;
                } else if (val !== undefined && val !== null) {
                    varTag[vi] = 2;
                }
            }
        }
    }
    var sync = {
        swDirty: [],
        varDirty: [],
        ssDirty: [],
        inTrackedSet: 0,
        externalRefresh: true,
        actorEpoch: 1,
        metaSw: function() { if (!metaSw && typeof $dataSystem === 'object' && $dataSystem) metaSw = metaIds($dataSystem.switches); return metaSw; },
        metaVar: function() { if (!metaVar && typeof $dataSystem === 'object' && $dataSystem) metaVar = metaIds($dataSystem.variables); return metaVar; },
        syncShadows: syncShadows,
        getSwShadow: function() { return swShadow; },
        getVarShadow: function() { return varShadow; },
        getVarTag: function() { return varTag; },
        checkCeMemo: null,
        checkEvMemo: null
    };
    if (typeof Game_Map === 'function' && typeof Game_Map.prototype.requestRefresh === 'function') {
        var origReqRef = Game_Map.prototype.requestRefresh;
        Game_Map.prototype.requestRefresh = function() {
            if (!sync.inTrackedSet) sync.externalRefresh = true;
            return origReqRef.apply(this, arguments);
        };
    }
    var swClear = Game_Switches.prototype.clear;
    if (typeof swClear === 'function') {
        Game_Switches.prototype.clear = function() {
            swShadowSrc = null;
            return swClear.apply(this, arguments);
        };
    }
    var varClear = Game_Variables.prototype.clear;
    if (typeof varClear === 'function') {
        Game_Variables.prototype.clear = function() {
            varShadowSrc = null;
            return varClear.apply(this, arguments);
        };
    }
    var swSet = Game_Switches.prototype.setValue;
    Game_Switches.prototype.setValue = function(id, value) {
        if (!metaSw) metaSw = metaIds($dataSystem.switches);
        var bVal = !!value;
        var r;
        if (id > 0 && !metaSw[id]) {
            if (!!this._data[id] === bVal && this._data[id] === value) return;
            sync.swDirty.push(id);
            sync.inTrackedSet++;
            try { r = swSet.apply(this, arguments); }
            finally { sync.inTrackedSet--; }
        } else {
            sync.externalRefresh = true;
            r = swSet.apply(this, arguments);
        }
        if (this._data === swShadowSrc && id >= 0 && (id | 0) === id) {
            if (id >= swShadow.length) growSwShadow(id);
            swShadow[id] = this._data[id] ? 1 : 0;
        }
        return r;
    };
    var varSet = Game_Variables.prototype.setValue;
    Game_Variables.prototype.setValue = function(id, value) {
        if (!metaVar) metaVar = metaIds($dataSystem.variables);
        var r;
        if (id > 0 && !metaVar[id]) {
            if (this._data[id] === value) return;
            sync.varDirty.push(id);
            sync.inTrackedSet++;
            try { r = varSet.apply(this, arguments); }
            finally { sync.inTrackedSet--; }
        } else {
            sync.externalRefresh = true;
            r = varSet.apply(this, arguments);
        }
        if (this._data === varShadowSrc && id >= 0 && (id | 0) === id) {
            if (id >= varShadow.length) growVarShadow(id);
            var nv = this._data[id];
            if (typeof nv === 'number' && nv === nv) {
                varShadow[id] = nv; varTag[id] = 1;
            } else if (nv === undefined || nv === null) {
                varShadow[id] = 0; varTag[id] = 0;
            } else {
                varTag[id] = 2;
            }
        }
        return r;
    };
    var ssSet = Game_SelfSwitches.prototype.setValue;
    Game_SelfSwitches.prototype.setValue = function(key, value) {
        if (!!this._data[key] === !!value) return;
        sync.ssDirty.push(String(key));
        sync.inTrackedSet++;
        try { return ssSet.apply(this, arguments); }
        finally { sync.inTrackedSet--; }
    };
    // Check stock actor-image setters BEFORE hookActorEpoch wraps them.
    if (typeof Game_Actor === 'function') {
        var gap0 = Game_Actor.prototype;
        sync.setBattlerStock = srcLet(gap0.setBattlerImage) === 'function(battlerName){this._battlerName=battlerName;}';
        sync.setCharStock = srcLet(gap0.setCharacterImage) === 'function(characterName,characterIndex){this._characterName=characterName;this._characterIndex=characterIndex;}';
        sync.setFaceStock = srcLet(gap0.setFaceImage) === 'function(faceName,faceIndex){this._faceName=faceName;this._faceIndex=faceIndex;}';
    }
    // Track party/actor/equipment/skill/state/scene mutations for pure parallel CE memoization.
    (function hookActorEpoch() {
        function bump(obj, names) {
            if (!obj) return;
            for (var i = 0; i < names.length; i++) {
                var k = names[i], orig = obj[k];
                if (typeof orig !== 'function') continue;
                (function(fn, key) {
                    obj[key] = function() {
                        sync.actorEpoch++;
                        return fn.apply(this, arguments);
                    };
                })(orig, k);
            }
        }
        if (typeof Game_Party === 'function')
            bump(Game_Party.prototype, ['addActor', 'removeActor', 'gainItem', 'loseItem', 'setupStartingMembers', 'setupBattleTest', 'swapOrder']);
        if (typeof Game_Actor === 'function')
            bump(Game_Actor.prototype, ['initEquips', 'changeEquip', 'forceChangeEquip', 'clearEquipments', 'changeEquipById', 'learnSkill', 'forgetSkill', 'changeClass', 'setup', 'changeLevel', 'levelUp', 'levelDown', 'setCharacterImage', 'setFaceImage', 'setBattlerImage']);
        if (typeof Game_BattlerBase === 'function')
            bump(Game_BattlerBase.prototype, ['addNewState', 'eraseState', 'clearStates', 'die', 'revive', 'recoverAll', 'setHp', 'setMp', 'setTp', 'addParam', 'addBuff', 'removeBuff']);
        if (typeof Game_Battler === 'function')
            bump(Game_Battler.prototype, ['addState', 'removeState']);
        if (typeof DataManager !== 'undefined')
            bump(DataManager, ['extractSaveContents']);
        if (typeof SceneManager !== 'undefined')
            bump(SceneManager, ['goto', 'push', 'pop']);
        if (typeof BattleManager !== 'undefined')
            bump(BattleManager, ['setup', 'endBattle']);
        // Track $gamePlayer.refresh() so repeated no-op "$gamePlayer.refresh();"
        // calls inside parallel outfit common events can be skipped safely.
        sync.lastPlayerRefreshEpoch = -1;
        sync.lastPlayerObj = null;
        sync.wrappedPlayerRefresh = null;
        if (typeof Game_Player === 'function' && Game_Player.prototype &&
            typeof Game_Player.prototype.refresh === 'function') {
            var origPlayerRefresh = Game_Player.prototype.refresh;
            sync.wrappedPlayerRefresh = function() {
                var r = origPlayerRefresh.apply(this, arguments);
                sync.lastPlayerRefreshEpoch = sync.actorEpoch;
                sync.lastPlayerObj = this;
                return r;
            };
            Game_Player.prototype.refresh = sync.wrappedPlayerRefresh;
            var origSetImage = Game_Player.prototype.setImage;
            if (typeof origSetImage === 'function') {
                Game_Player.prototype.setImage = function() {
                    sync.lastPlayerRefreshEpoch = -1;
                    return origSetImage.apply(this, arguments);
                };
            }
        }
    })();

    // C. "Actor has skill" checks. Stock hasSkill builds the actor's whole skill
    // list (learned + every equipment/state/class trait) to test one id. Answer
    // the same question directly. Only when the functions it relies on are
    // still MV's/MZ's own, so plugins that change skills keep their behavior.
    var stock = {
        hasSkill: 'function(skillId){returnthis.skills().contains($dataSkills[skillId]);}',
        hasSkillMZ: 'function(skillId){returnthis.skills().includes($dataSkills[skillId]);}',
        skills: 'function(){varlist=[];this._skills.concat(this.addedSkills()).forEach(function(id){if(!list.contains($dataSkills[id])){list.push($dataSkills[id]);}});returnlist;}',
        skillsMZ: 'function(){varlist=[];for(varidofthis._skills.concat(this.addedSkills())){if(!list.includes($dataSkills[id])){list.push($dataSkills[id]);}}returnlist;}',
        addedSkills: 'function(){returnthis.traitsSet(Game_BattlerBase.TRAIT_SKILL_ADD);}',
        traitsSet: 'function(code){returnthis.traits(code).reduce(function(r,trait){returnr.concat(trait.dataId);},[]);}',
        traitsSetMZ: 'function(code){returnthis.traits(code).reduce((r,trait)=>r.concat(trait.dataId),[]);}',
        traits: 'function(code){returnthis.allTraits().filter(function(trait){returntrait.code===code;});}',
        traitsMZ: 'function(code){returnthis.allTraits().filter(trait=>trait.code===code);}',
        allTraits: 'function(){returnthis.traitObjects().reduce(function(r,obj){returnr.concat(obj.traits);},[]);}',
        allTraitsMZ: 'function(){returnthis.traitObjects().reduce((r,obj)=>r.concat(obj.traits),[]);}'
    };
    var A = Game_Actor.prototype;
    if ((srcLet(A.hasSkill) === stock.hasSkill || srcLet(A.hasSkill) === stock.hasSkillMZ) &&
        (srcLet(A.skills) === stock.skills || srcLet(A.skills) === stock.skillsMZ) &&
        srcLet(A.addedSkills) === stock.addedSkills &&
        (srcLet(A.traitsSet) === stock.traitsSet || srcLet(A.traitsSet) === stock.traitsSetMZ) &&
        (srcLet(A.traits) === stock.traits || srcLet(A.traits) === stock.traitsMZ) &&
        (srcLet(A.allTraits) === stock.allTraits || srcLet(A.allTraits) === stock.allTraitsMZ)) {
        var stockHasSkill = A.hasSkill;
        var ADD = Game_BattlerBase.TRAIT_SKILL_ADD;
        var BB = Game_BattlerBase.prototype;
        var toSrc = srcLet(A.traitObjects);
        var walkStock = (toSrc === 'function(){varobjects=Game_Battler.prototype.traitObjects.call(this);objects=objects.concat([this.actor(),this.currentClass()]);varequips=this.equips();for(vari=0;i<equips.length;i++){varitem=equips[i];if(item){objects.push(item);}}returnobjects;}' ||
                         toSrc === 'function(){varobjects=Game_Battler.prototype.traitObjects.call(this);objects.push(this.actor(),this.currentClass());for(varitemofthis.equips()){if(item){objects.push(item);}}returnobjects;}') &&
            Game_Battler.prototype.traitObjects === BB.traitObjects &&
            srcLet(BB.traitObjects) === 'function(){returnthis.states();}' &&
            (srcLet(BB.states) === 'function(){returnthis._states.map(function(id){return$dataStates[id];});}' ||
             srcLet(BB.states) === 'function(){returnthis._states.map(id=>$dataStates[id]);}') &&
            (srcLet(A.equips) === 'function(){returnthis._equips.map(function(item){returnitem.object();});}' ||
             srcLet(A.equips) === 'function(){returnthis._equips.map(item=>item.object());}') &&
            srcLet(A.actor) === 'function(){return$dataActors[this._actorId];}' &&
            srcLet(A.currentClass) === 'function(){return$dataClasses[this._classId];}';
        function adds(obj, target) {
            var traits = obj.traits;
            for (var k = 0; k < traits.length; k++) {
                var t = traits[k];
                if (t.code === ADD && $dataSkills[t.dataId] === target) return true;
            }
            return false;
        }
        var GIt = Game_Item.prototype;
        var memoOk = walkStock && typeof WeakMap === 'function' && typeof Set === 'function' &&
            !window.__hrpgNoSkillMemo &&
            srcLet(GIt.object) === 'function(){if(this.isSkill()){return$dataSkills[this._itemId];}elseif(this.isItem()){return$dataItems[this._itemId];}elseif(this.isWeapon()){return$dataWeapons[this._itemId];}elseif(this.isArmor()){return$dataArmors[this._itemId];}else{returnnull;}}' &&
            srcLet(GIt.isSkill).replace(/"/g, "'") === "function(){returnthis._dataClass==='skill';}" &&
            srcLet(GIt.isItem).replace(/"/g, "'") === "function(){returnthis._dataClass==='item';}" &&
            srcLet(GIt.isWeapon).replace(/"/g, "'") === "function(){returnthis._dataClass==='weapon';}" &&
            srcLet(GIt.isArmor).replace(/"/g, "'") === "function(){returnthis._dataClass==='armor';}";
        var FLs = window.__hrpgFlags || (window.__hrpgFlags = {});
        var addMemo = memoOk ? new WeakMap() : null, memoHits = 0, memoBuilds = 0;
        var lastSkillActor = null, lastSkillEpoch = 0, lastSkillAllSet = null;
        window.__hrpgSkillMemoStats = function() { return {hits: memoHits, builds: memoBuilds, on: memoOk}; };
        function memoValid(actor, m) {
            if (pureEpoch !== 0 && m.epoch === pureEpoch) return true;
            if (m.tables[0] !== $dataSkills || m.tables[1] !== $dataStates || m.tables[2] !== $dataActors ||
                m.tables[3] !== $dataClasses || m.tables[4] !== $dataItems || m.tables[5] !== $dataWeapons ||
                m.tables[6] !== $dataArmors) return false;
            if (actor._actorId !== m.actorId || actor._classId !== m.classId) return false;
            var sk = actor._skills, msk = m.skills;
            if (sk.length !== msk.length) return false;
            for (var s0 = 0; s0 < sk.length; s0++) if (sk[s0] !== msk[s0]) return false;
            var st = actor._states, ms = m.states;
            if (st.length !== ms.length) return false;
            for (var i = 0; i < st.length; i++) if (st[i] !== ms[i]) return false;
            var eq = actor._equips, me = m.equips;
            if (eq.length !== me.length) return false;
            for (i = 0; i < eq.length; i++) {
                var it = eq[i], e = me[i];
                if (it !== e.item || it._dataClass !== e.cls || it._itemId !== e.id) return false;
            }
            var objs = m.objs, trs = m.traits, lens = m.lens;
            for (i = 0; i < objs.length; i++) {
                var tr = objs[i].traits;
                if (tr !== trs[i] || tr.length !== lens[i]) return false;
            }
            m.epoch = pureEpoch;
            return true;
        }
        function buildMemo(actor) {
            var states = actor._states, eq = actor._equips, sk = actor._skills;
            if (!Array.isArray(states) || !Array.isArray(eq) || !Array.isArray(sk)) return null;
            var objs = [], i;
            for (i = 0; i < states.length; i++) { if (!$dataStates[states[i]]) return null; objs.push($dataStates[states[i]]); }
            var a = $dataActors[actor._actorId], c = $dataClasses[actor._classId];
            if (!a || !c) return null;
            objs.push(a, c);
            var equips = [];
            for (i = 0; i < eq.length; i++) {
                var it = eq[i];
                if (!it) return null;
                equips.push({item: it, cls: it._dataClass, id: it._itemId});
                var obj = it.object();
                if (obj) objs.push(obj);
            }
            var set = new Set(), traits = [], lens = [];
            for (i = 0; i < sk.length; i++) {
                var lsk = $dataSkills[sk[i]];
                if (lsk) set.add(lsk);
            }
            for (i = 0; i < objs.length; i++) {
                var tr = objs[i].traits;
                if (!Array.isArray(tr)) return null;
                traits.push(tr); lens.push(tr.length);
                for (var k = 0; k < tr.length; k++) {
                    var t = tr[k];
                    if (!t) return null;
                    if (t.code === ADD) set.add($dataSkills[t.dataId]);
                }
            }
            return {tables: [$dataSkills, $dataStates, $dataActors, $dataClasses, $dataItems, $dataWeapons, $dataArmors],
                actorId: actor._actorId, classId: actor._classId, skills: sk.slice(), states: states.slice(), equips: equips,
                objs: objs, traits: traits, lens: lens, set: set, epoch: pureEpoch};
        }
        A.hasSkill = function(skillId) {
            var target = $dataSkills[skillId];
            if (!target) return stockHasSkill.call(this, skillId);
            if (memoOk && !FLs.noSkillMemo) {
                if (pureEpoch !== 0 && this === lastSkillActor && pureEpoch === lastSkillEpoch) {
                    memoHits++;
                    return lastSkillAllSet.size !== 0 && lastSkillAllSet.has(target);
                }
                var m = addMemo.get(this);
                if (m === undefined || !memoValid(this, m)) {
                    m = buildMemo(this);
                    if (m === null) return stockHasSkill.call(this, skillId);
                    addMemo.set(this, m);
                    memoBuilds++;
                } else memoHits++;
                if (pureEpoch !== 0) {
                    lastSkillActor = this;
                    lastSkillEpoch = pureEpoch;
                    lastSkillAllSet = m.set;
                }
                return m.set.size !== 0 && m.set.has(target);
            }
            var learned = this._skills;
            for (var i = 0; i < learned.length; i++) if ($dataSkills[learned[i]] === target) return true;
            if (walkStock) {
                // A missing state/actor/class makes stock throw; let it.
                var states = this._states, a = $dataActors[this._actorId], c = $dataClasses[this._classId];
                for (var s = 0; s < states.length; s++) if (!$dataStates[states[s]]) return stockHasSkill.call(this, skillId);
                if (!a || !c) return stockHasSkill.call(this, skillId);
                for (s = 0; s < states.length; s++) if (adds($dataStates[states[s]], target)) return true;
                if (adds(a, target) || adds(c, target)) return true;
                var equips = this._equips;
                for (var e = 0; e < equips.length; e++) {
                    var item = equips[e].object();
                    if (item && adds(item, target)) return true;
                }
                return false;
            }
            var objs = this.traitObjects();
            for (var j = 0; j < objs.length; j++) if (adds(objs[j], target)) return true;
            return false;
        };
    }

    // D. Olivia_MetaControls reads. Its switch/variable value() runs two name
    // regexes on every read; for ids that are not meta it then calls the value()
    // it replaced. Call that one directly for those ids.
    var stockSwValSrc = 'function(switchId){return!!this._data[switchId];}';
    var stockVarValSrc = 'function(variableId){returnthis._data[variableId]||0;}';
    var O = window.Olivia && Olivia.MetaControls;
    if (O && O.___Game_Switches_value___ && O.___Game_Variables_value___) {
        var swValue = Game_Switches.prototype.value, swInner = O.___Game_Switches_value___;
        var swInnerStock = srcLet(swInner) === stockSwValSrc;
        Game_Switches.prototype.value = function(id) {
            if (!metaSw) metaSw = metaIds($dataSystem.switches);
            if (id > 0 && id < metaSw.length && !metaSw[id]) return swInnerStock ? !!this._data[id] : swInner.call(this, id);
            return swValue.call(this, id);
        };
        var varValue = Game_Variables.prototype.value, varInner = O.___Game_Variables_value___;
        var varInnerStock = srcLet(varInner) === stockVarValSrc;
        Game_Variables.prototype.value = function(id) {
            if (!metaVar) metaVar = metaIds($dataSystem.variables);
            if (id > 0 && id < metaVar.length && !metaVar[id]) return varInnerStock ? (this._data[id] || 0) : varInner.call(this, id);
            return varValue.call(this, id);
        };
    }

    // E. Off-screen character sprites. Stock MV updates every event's sprite on
    // every tick, wherever it is (F&H dungeon maps have 300+). The update is
    // stateless: it copies the character's image, frame, position and opacity,
    // so a sprite left alone while far off screen is fully correct after its
    // first update back. Skip only when nothing is pending: no animation or
    // balloon requested or running, normal zoom, and the sprite is more than
    // its own frame size plus two tiles outside the screen.
    var SC = Sprite_Character.prototype;
    var stockScUpdate = 'function(){Sprite_Base.prototype.update.call(this);this.updateBitmap();this.updateFrame();this.updatePosition();this.updateAnimation();this.updateBalloon();this.updateOther();}';
    if (src(SC.update) === stockScUpdate && typeof Game_CharacterBase.prototype.screenX === 'function') {
        var scUpdate = SC.update;
        SC.update = function() {
            var ch = this._character;
            if (this.__hrpgSeen && ch && this._animationSprites.length === 0 && !this._balloonSprite &&
                ch._animationId === 0 && ch._balloonId === 0 && this.children.length === 0 &&
                $gameScreen.zoomScale() === 1) {
                var margin = $gameMap.tileWidth() * 2 + Math.max(this._frame.width, this._frame.height);
                var x = ch.screenX(), y = ch.screenY();
                if (x < -margin || y < -margin || x > Graphics.width + margin || y > Graphics.height + margin)
                    return;
            }
            this.__hrpgSeen = true;
            return scUpdate.call(this);
        };
    }

    // F. Event interpreter. Parallel common events run their whole command
    // list every tick (F&H: ~45 of them, some 2000 commands of nested
    // conditional branches). Three pieces of stock work repeat each time:
    //  - executeCommand builds the string 'command' + code for every command
    //    and looks the method up by that fresh string;
    //  - skipBranch steps over a false branch one command at a time;
    //  - command355 evals the script text again.
    // Same results: the method name comes from a table, a branch's end is
    // found once per list and reused (re-checked at its edge, rescanned if the
    // list changed), and a script is compiled once as a function run with the
    // interpreter as `this`, which is what eval inside command355 sees too.
    var GI = Game_Interpreter.prototype;
    var stockExec = 'function(){varcommand=this.currentCommand();if(command){this._params=command.parameters;this._indent=command.indent;varmethodName=\'command\'+command.code;if(typeofthis[methodName]===\'function\'){if(!this[methodName]()){returnfalse;}}this._index++;}else{this.terminate();}returntrue;}';
    var stockExecMZ = 'function(){varcommand=this.currentCommand();if(command){this._indent=command.indent;varmethodName="command"+command.code;if(typeofthis[methodName]==="function"){if(!this[methodName](command.parameters)){returnfalse;}}this._index++;}else{this.terminate();}returntrue;}';
    // Only when currentCommand is stock too: the hot path reads the list
    // directly, which is all stock currentCommand does.
    var execFast = false, mzExec = false;   // section F replaced executeCommand (section G builds on it)
    if ((srcLet(GI.executeCommand) === stockExec || (mzExec = (srcLet(GI.executeCommand) === stockExecMZ))) &&
        srcLet(GI.currentCommand) === 'function(){returnthis._list[this._index];}') {
        execFast = true;
        var names = [];
        GI.executeCommand = function() {
            var command = this._list[this._index];
            if (command) {
                if (!mzExec) this._params = command.parameters;
                this._indent = command.indent;
                var code = command.code;
                var methodName = names[code];
                if (methodName === undefined) {
                    methodName = Object.keys({['command' + code]: 0})[0];
                    names[code] = methodName;
                }
                if (typeof this[methodName] === 'function') {
                    if (!(mzExec ? this[methodName](command.parameters) : this[methodName]())) {
                        return false;
                    }
                }
                this._index++;
            } else {
                this.terminate();
            }
            return true;
        };
    }
    var stockSkip = 'function(){while(this._list[this._index+1].indent>this._indent){this._index++;}}';
    var skipStock = srcLet(GI.skipBranch) === stockSkip;   // section G relies on stock skip rules
    if (skipStock) {
        var skipTables = new WeakMap();
        GI.skipBranch = function() {
            var list = this._list, i = this._index, indent = this._indent;
            var table = skipTables.get(list);
            if (!table || table.length !== list.length) {
                table = new Int32Array(list.length).fill(-1);
                skipTables.set(list, table);
            }
            var end = table[i];
            if (end >= 0 && list[end + 1].indent <= indent && (end === i || list[end].indent > indent)) {
                this._index = end;
                return;
            }
            var j = i;
            while (list[j + 1].indent > indent) j++;
            if (list[i].indent === indent) table[i] = j;
            this._index = j;
        };
    }
    var startCleanMap = null, startCleanEvs = null, startCleanLen = -1;
    var stock355 = 'function(){varscript=this.currentCommand().parameters[0]+\'\\n\';while(this.nextEventCode()===655){this._index++;script+=this.currentCommand().parameters[0]+\'\\n\';}eval(script);returntrue;}';
    if (srcLet(GI.command355).replace(/"/g, "'") === stock355) {
        var scripts = new Map();
        GI.command355 = function() {
            startCleanMap = null;
            var script = this.currentCommand().parameters[0] + '\n';
            while (this.nextEventCode() === 655) {
                this._index++;
                script += this.currentCommand().parameters[0] + '\n';
            }
            var fn = scripts.get(script);
            if (fn === undefined) {
                try {
                    fn = new Function(script);
                } catch (e) {
                    fn = null;   // let eval report it exactly as stock does
                }
                if (scripts.size < 4096) scripts.set(script, fn);
            }
            if (fn) fn.call(this);
            else eval(script);
            return true;
        };
    }
    var reVisRangeCmd = /^\s*VISRANGE\s+(\S+)\s*$/i;
    function isVisRangeNoop(img) {
        if (typeof Galv === 'undefined' || !Galv || !Galv.VR) return false;
        if (typeof $gameSystem === 'undefined' || !$gameSystem || $gameSystem.galvVis !== img) return false;
        if (typeof SceneManager === 'undefined' || !SceneManager._scene) return false;
        var sp = SceneManager._scene._spriteset;
        return !!(sp && sp._galvVisRange);
    }
    if (typeof GI.command356 === 'function') {
        var orig356 = GI.command356;
        GI.command356 = function() {
            var p0 = this._params && this._params[0];
            if (typeof p0 === 'string') {
                var vm = reVisRangeCmd.exec(p0);
                if (vm && isVisRangeNoop(vm[1])) return true;
            }
            startCleanMap = null;
            return orig356.apply(this, arguments);
        };
    }
    // Game_Map.events() is called several times per tick and filters with a
    // closure; same new array from a plain loop.
    var stockEvents = 'function(){returnthis._events.filter(function(event){return!!event;});}';
    var stockEventsMZ = 'function(){returnthis._events.filter(event=>!!event);}';
    var eventsSrc = srcLet(Game_Map.prototype.events);
    var eventsIsStock = eventsSrc === stockEvents || eventsSrc === stockEventsMZ;
    var eventsIsSafeEventCheck = !eventsIsStock && (
        eventsSrc === 'function(){returnthis._events.filter((event)=>event&&event.event());}' ||
        eventsSrc === 'function(){returnthis._events.filter(event=>event&&event.event());}' ||
        eventsSrc === 'function(){returnthis._events.filter(function(event){returnevent&&event.event();});}'
    );
    // "Is any event starting?" is asked 10-15 times per tick (player movement,
    // event movement, the map interpreter, Yanfly isEventRunQuick). Track a
    // module-local clean flag invalidated by Game_Event.prototype.start (and
    // script/plugin commands) so repeated checks return false in O(1) without
    // adding any property to $gameMap or Game_Event.
    var isStartingStock = typeof Game_Event === 'function' &&
        srcLet(Game_Event.prototype.isStarting) === 'function(){returnthis._starting;}';
    var clearStartingStock = typeof Game_Event === 'function' &&
        srcLet(Game_Event.prototype.clearStartingFlag) === 'function(){this._starting=false;}';
    if (typeof Game_Event === 'function' && typeof Game_Event.prototype.start === 'function') {
        var origGeStart = Game_Event.prototype.start;
        Game_Event.prototype.start = function() {
            startCleanMap = null;
            return origGeStart.apply(this, arguments);
        };
    }
    var stockAnyStart = 'function(){returnthis.events().some(function(event){returnevent.isStarting();});}';
    var stockAnyStartMZ = 'function(){returnthis.events().some(event=>event.isStarting());}';
    if (eventsIsStock && (srcLet(Game_Map.prototype.isAnyEventStarting) === stockAnyStart ||
                          srcLet(Game_Map.prototype.isAnyEventStarting) === stockAnyStartMZ)) {
        var stockIsStartingFn = isStartingStock ? Game_Event.prototype.isStarting : null;
        Game_Map.prototype.isAnyEventStarting = function() {
            var all = this._events;
            if (startCleanMap === this && startCleanEvs === all && startCleanLen === all.length &&
                (!stockIsStartingFn || Game_Event.prototype.isStarting === stockIsStartingFn)) return false;
            var fastSt = stockIsStartingFn && Game_Event.prototype.isStarting === stockIsStartingFn;
            for (var i = 0; i < all.length; i++) {
                var event = all[i];
                if (event && (fastSt ? event._starting : event.isStarting())) return true;
            }
            startCleanMap = this; startCleanEvs = all; startCleanLen = all.length;
            return false;
        };
    }
    if (typeof Game_Map.prototype.isAnyEventStartingQuick === 'function' &&
        srcLet(Game_Map.prototype.isAnyEventStartingQuick) ===
        'function(){varmax=this._events.length;for(vari=0;i<max;++i){varev=this._events[i];if(ev&&ev.isStarting())returntrue;}returnfalse;}') {
        var stockIsStartingQuickFn = isStartingStock ? Game_Event.prototype.isStarting : null;
        Game_Map.prototype.isAnyEventStartingQuick = function() {
            var all = this._events;
            if (startCleanMap === this && startCleanEvs === all && startCleanLen === all.length &&
                (!stockIsStartingQuickFn || Game_Event.prototype.isStarting === stockIsStartingQuickFn)) return false;
            var fastSt = stockIsStartingQuickFn && Game_Event.prototype.isStarting === stockIsStartingQuickFn;
            for (var i = 0, max = all.length; i < max; ++i) {
                var ev = all[i];
                if (ev && (fastSt ? ev._starting : ev.isStarting())) return true;
            }
            startCleanMap = this; startCleanEvs = all; startCleanLen = all.length;
            return false;
        };
    }
    var stockSetupStartMap = 'function(){varevents=this.events();for(vari=0;i<events.length;i++){varevent=events[i];if(event.isStarting()){event.clearStartingFlag();this._interpreter.setup(event.list(),event.eventId());returntrue;}}returnfalse;}';
    var stockSetupStartMapMZ = 'function(){for(vareventofthis.events()){if(event.isStarting()){event.clearStartingFlag();this._interpreter.setup(event.list(),event.eventId());returntrue;}}returnfalse;}';
    if (eventsIsStock && (srcLet(Game_Map.prototype.setupStartingMapEvent) === stockSetupStartMap ||
                          srcLet(Game_Map.prototype.setupStartingMapEvent) === stockSetupStartMapMZ)) {
        var stockIsStartingSetupFn = isStartingStock ? Game_Event.prototype.isStarting : null;
        Game_Map.prototype.setupStartingMapEvent = function() {
            var all = this._events;
            if (startCleanMap === this && startCleanEvs === all && startCleanLen === all.length &&
                (!stockIsStartingSetupFn || Game_Event.prototype.isStarting === stockIsStartingSetupFn)) return false;
            var fastSt = stockIsStartingSetupFn && Game_Event.prototype.isStarting === stockIsStartingSetupFn;
            for (var i = 0; i < all.length; i++) {
                var event = all[i];
                if (event && (fastSt ? event._starting : event.isStarting())) {
                    startCleanMap = null;
                    event.clearStartingFlag();
                    this._interpreter.setup(event.list(), event.eventId());
                    return true;
                }
            }
            startCleanMap = this; startCleanEvs = all; startCleanLen = all.length;
            return false;
        };
    }
    if (eventsIsStock || eventsIsSafeEventCheck) {
        var evListByMap = typeof WeakMap === 'function' ? new WeakMap() : null;
        var evCheckData = eventsIsSafeEventCheck;
        Game_Map.prototype.events = function() {
            var raw = this._events;
            if (!raw) return [];
            var len = raw.length;
            if (evListByMap && !window.__hrpgNoEventsCache) {
                var last = len > 0 ? raw[len - 1] : null;
                var dm = evCheckData && typeof $dataMap !== 'undefined' ? $dataMap : null;
                var dml = (dm && dm.events) ? dm.events.length : 0;
                var c = evListByMap.get(this);
                if (c && c.src === raw && c.len === len && c.last === last &&
                    c.dm === dm && c.dml === dml && c.list.length === c.count) {
                    return c.list;
                }
                var out = [];
                for (var i = 0; i < len; i++) {
                    var ev = raw[i];
                    if (ev && (!evCheckData || ev.event())) out.push(ev);
                }
                evListByMap.set(this, { src: raw, len: len, last: last, dm: dm, dml: dml, count: out.length, list: out });
                return out;
            }
            var out2 = [];
            for (var j = 0; j < len; j++) {
                var ev2 = raw[j];
                if (ev2 && (!evCheckData || ev2.event())) out2.push(ev2);
            }
            return out2;
        };
        Game_Map.prototype.events.__hrpgEventsFast = true;
        if (evListByMap && !window.__hrpgNoEventsCache) {
            console.log('[logic-fast] zero-alloc Game_Map.events cache on' + (evCheckData ? ' (event-check)' : ''));
        }
    }

    // F2. Autorun common events index. Stock MV scans all $dataCommonEvents
    // every tick; stock MZ allocates a fresh filtered array every tick.
    // Keep a module-local list of trigger===1 entries keyed by $dataCommonEvents.
    var stockAutorunMV = 'function(){for(vari=0;i<$dataCommonEvents.length;i++){varevent=$dataCommonEvents[i];if(event&&event.trigger===1&&$gameSwitches.value(event.switchId)){this._interpreter.setup(event.list);returntrue;}}returnfalse;}';
    var stockAutorunMZ = 'function(){for(varcommonEventofthis.autorunCommonEvents()){if($gameSwitches.value(commonEvent.switchId)){this._interpreter.setup(commonEvent.list);returntrue;}}returnfalse;}';
    var stockAutorunListMZ = 'function(){return$dataCommonEvents.filter(commonEvent=>commonEvent&&commonEvent.trigger===1);}';
    var arSrc = srcLet(Game_Map.prototype.setupAutorunCommonEvent);
    if (arSrc === stockAutorunMV ||
        (arSrc === stockAutorunMZ && srcLet(Game_Map.prototype.autorunCommonEvents) === stockAutorunListMZ)) {
        var arData = null, arLen = -1, arList = null;
        Game_Map.prototype.setupAutorunCommonEvent = function() {
            var all = $dataCommonEvents;
            if (!all) return false;
            if (all !== arData || all.length !== arLen) {
                arData = all;
                arLen = all.length;
                arList = [];
                for (var k = 0; k < arLen; k++) {
                    var ce = all[k];
                    if (ce && ce.trigger === 1) arList.push(ce);
                }
            }
            for (var i = 0; i < arList.length; i++) {
                var event = arList[i];
                if (event && event.trigger === 1 && $gameSwitches.value(event.switchId)) {
                    this._interpreter.setup(event.list);
                    return true;
                }
            }
            return false;
        };
        console.log('[logic-fast] autorun common event index on');
    }

    // G. Compiled event lists. Each command list is turned once into tables:
    // an opcode per command and, for branches, the index its false case jumps
    // to. Half of the commands an MV game runs are block ends (codes 0 and
    // 412, which have no method); a third are conditional branches, many of
    // them actor checks that build fresh arrays (members(), equips()) per
    // test. The compiled run steps over block ends, jumps branches straight
    // to their precomputed end, and answers the common branch conditions with
    // direct, allocation-free versions of MV's own code.
    //
    // Same results: interpreter state (_index, _branch, _indent, _params) is
    // set exactly as stock leaves it after each command. Only these commands
    // run back to back without returning to Game_Interpreter.update: block
    // ends, and branches/else whose condition kind is answered here. They
    // cannot start a wait, a child interpreter or a scene change, so the
    // checks update() makes between commands would pass anyway. Every other
    // command runs through its own (possibly plugin-replaced) method, one per
    // executeCommand call, as stock. A branch condition is answered here only
    // while the methods it would call are still MV's own; otherwise the
    // command's own method runs.
    if (execFast) applyCompiledEvents(GI, skipStock, mzExec, function() { return ++pureEpoch; }, function() { pureEpoch = 0; }, sync);
    applyUniversalRuntimeFast(srcLet, sameFn, gameCharSprite);

    // H. Map visuals once per drawn frame (ux0:/data/runtime_visuals_every_tick.flag
    // turns it off). The one part of this file that is visual, not logic.
    if (!window.__hrpgVisualsEveryTick) applyVisualsOncePerFrame(src);

    // I. Tilemap repaint, one layer at a time. The canvas tilemap paints each
    // tile into the lower layer and then the upper layer, so a full repaint
    // (every map load, ~285 tiles) switched GPU render targets about a
    // thousand times; on the Vita each switch reloads and stores the whole
    // 912x720 layer (~15 ms). Here the upper layer's draw calls are recorded
    // during the loop and replayed in the same order afterwards: the same
    // calls on the same bitmaps, only no longer interleaved.
    var stockPaintAll = 'function(startX,startY){vartileCols=Math.ceil(this._width/this._tileWidth)+1;vartileRows=Math.ceil(this._height/this._tileHeight)+1;for(vary=0;y<tileRows;y++){for(varx=0;x<tileCols;x++){this._paintTiles(startX,startY,x,y);}}}';
    if (typeof Tilemap !== 'undefined' && src(Tilemap.prototype._paintAllTiles) === stockPaintAll) {
        var paintAll = Tilemap.prototype._paintAllTiles;
        var drawNames = ['clearRect', 'clear', 'bltImage', 'blt', 'fillRect', 'fillAll', 'gradientFillRect',
                         'drawCircle', 'drawText', 'strokeRect', 'adjustTone', 'rotateHue', 'blur'];
        Tilemap.prototype._paintAllTiles = function(startX, startY) {
            var real = this._upperBitmap;
            if (!real || this._lowerBitmap === real) return paintAll.call(this, startX, startY);
            var ops = [], rec = Object.create(real);
            drawNames.forEach(function(name) {
                if (typeof real[name] === 'function')
                    rec[name] = function() { ops.push(name, arguments); };
            });
            this._upperBitmap = rec;
            try { paintAll.call(this, startX, startY); }
            finally { this._upperBitmap = real; }
            for (var i = 0; i < ops.length; i += 2) real[ops[i]].apply(real, ops[i + 1]);
        };
        console.log('[logic-fast] tilemap repaint per layer on');
    }

    // I2. Stale tile layers. Setting tilemap.width or .height (camera/zoom
    // plugins do, e.g. SRD_CameraCore on every map start) runs the canvas
    // tilemap's _createLayers again, which adds a new lower and upper layer
    // but leaves the old ones in the tilemap. Nothing positions them any more,
    // so each of their 4 quarter sprites draws its whole full-screen bitmap
    // every frame, under the live layers (A&L: 16 extra full-screen draws, the
    // GPU was the bottleneck). The PC's WebGL ShaderTilemap builds its layers
    // once, so it shows no stale layers: remove the old ones first.
    function srcNoComments(f) {
        return f ? String(f).replace(/\/\*[\s\S]*?\*\//g, '').replace(/\/\/[^\n]*/g, '').replace(/\s+/g, '') : '';
    }
    var stockCreateLayers = 'function(){varwidth=this._width;varheight=this._height;varmargin=this._margin;vartileCols=Math.ceil(width/this._tileWidth)+1;vartileRows=Math.ceil(height/this._tileHeight)+1;varlayerWidth=tileCols*this._tileWidth;varlayerHeight=tileRows*this._tileHeight;this._lowerBitmap=newBitmap(layerWidth,layerHeight);this._upperBitmap=newBitmap(layerWidth,layerHeight);this._layerWidth=layerWidth;this._layerHeight=layerHeight;this._lowerLayer=newSprite();this._lowerLayer.move(-margin,-margin,width,height);this._lowerLayer.z=0;this._upperLayer=newSprite();this._upperLayer.move(-margin,-margin,width,height);this._upperLayer.z=4;for(vari=0;i<4;i++){this._lowerLayer.addChild(newSprite(this._lowerBitmap));this._upperLayer.addChild(newSprite(this._upperBitmap));}this.addChild(this._lowerLayer);this.addChild(this._upperLayer);}';
    if (typeof Tilemap !== 'undefined' && srcNoComments(Tilemap.prototype._createLayers) === stockCreateLayers) {
        var createLayers = Tilemap.prototype._createLayers;
        var staleRemoved = 0;
        Tilemap.prototype._createLayers = function() {
            var old = [this._lowerLayer, this._upperLayer];
            for (var i = 0; i < 2; i++) {
                if (old[i] && old[i].parent === this) {
                    this.removeChild(old[i]);
                    if (++staleRemoved <= 4) console.log('[logic-fast] stale tile layer removed (' + this._width + 'x' + this._height + ')');
                }
            }
            return createLayers.call(this);
        };
        console.log('[logic-fast] stale tile layer removal on');
    }

    // I3. Tile animation repaints that change nothing. Every 30 updates the
    // tilemap's animation frame ticks and the canvas tilemap runs _paintTiles
    // for every visible cell (~500 on a 1280x720 screen, a few ms on the
    // Vita, as a stutter about twice a second). With the same scroll position
    // and no repaint request, a cell is redrawn only when its map data
    // changed since the last paint or its bottom tile is an animated water
    // tile (A1). When the visible window's map data equals the snapshot of
    // the last paint and holds no A1 tile, stock draws nothing: skip it.
    var stockTm = {
        _paintTiles: "function(startX,startY,x,y){vartableEdgeVirtualId=10000;varmx=startX+x;varmy=startY+y;vardx=(mx*this._tileWidth).mod(this._layerWidth);vardy=(my*this._tileHeight).mod(this._layerHeight);varlx=dx/this._tileWidth;varly=dy/this._tileHeight;vartileId0=this._readMapData(mx,my,0);vartileId1=this._readMapData(mx,my,1);vartileId2=this._readMapData(mx,my,2);vartileId3=this._readMapData(mx,my,3);varshadowBits=this._readMapData(mx,my,4);varupperTileId1=this._readMapData(mx,my-1,1);varlowerTiles=[];varupperTiles=[];if(this._isHigherTile(tileId0)){upperTiles.push(tileId0);}else{lowerTiles.push(tileId0);}if(this._isHigherTile(tileId1)){upperTiles.push(tileId1);}else{lowerTiles.push(tileId1);}lowerTiles.push(-shadowBits);if(this._isTableTile(upperTileId1)&&!this._isTableTile(tileId1)){if(!Tilemap.isShadowingTile(tileId0)){lowerTiles.push(tableEdgeVirtualId+upperTileId1);}}if(this._isOverpassPosition(mx,my)){upperTiles.push(tileId2);upperTiles.push(tileId3);}else{if(this._isHigherTile(tileId2)){upperTiles.push(tileId2);}else{lowerTiles.push(tileId2);}if(this._isHigherTile(tileId3)){upperTiles.push(tileId3);}else{lowerTiles.push(tileId3);}}varlastLowerTiles=this._readLastTiles(0,lx,ly);if(!lowerTiles.equals(lastLowerTiles)||(Tilemap.isTileA1(tileId0)&&this._frameUpdated)){this._lowerBitmap.clearRect(dx,dy,this._tileWidth,this._tileHeight);for(vari=0;i<lowerTiles.length;i++){varlowerTileId=lowerTiles[i];if(lowerTileId<0){this._drawShadow(this._lowerBitmap,shadowBits,dx,dy);}elseif(lowerTileId>=tableEdgeVirtualId){this._drawTableEdge(this._lowerBitmap,upperTileId1,dx,dy);}else{this._drawTile(this._lowerBitmap,lowerTileId,dx,dy);}}this._writeLastTiles(0,lx,ly,lowerTiles);}varlastUpperTiles=this._readLastTiles(1,lx,ly);if(!upperTiles.equals(lastUpperTiles)){this._upperBitmap.clearRect(dx,dy,this._tileWidth,this._tileHeight);for(varj=0;j<upperTiles.length;j++){this._drawTile(this._upperBitmap,upperTiles[j],dx,dy);}this._writeLastTiles(1,lx,ly,upperTiles);}}",
        _readMapData: "function(x,y,z){if(this._mapData){varwidth=this._mapWidth;varheight=this._mapHeight;if(this.horizontalWrap){x=x.mod(width);}if(this.verticalWrap){y=y.mod(height);}if(x>=0&&x<width&&y>=0&&y<height){returnthis._mapData[(z*height+y)*width+x]||0;}else{return0;}}else{return0;}}",
        _isHigherTile: "function(tileId){returnthis.flags[tileId]&0x10;}",
        _isTableTile: "function(tileId){returnTilemap.isTileA2(tileId)&&(this.flags[tileId]&0x80);}",
        _isOverpassPosition: "function(mx,my){returnfalse;}"
    };
    var tmStock = typeof Tilemap !== 'undefined' && Tilemap.prototype._paintAllTiles !== undefined &&
        Object.keys(stockTm).every(function(k) { return srcNoComments(Tilemap.prototype[k]) === stockTm[k]; });
    if (tmStock && !window.__hrpgNoAnimSkip) {
        var paintAll2 = Tilemap.prototype._paintAllTiles;
        var tmFns = {};
        Object.keys(stockTm).forEach(function(k) { tmFns[k] = Tilemap.prototype[k]; });
        var snaps = new WeakMap(), animSkips = 0, animPaints = 0;
        var TA1 = Tilemap.TILE_ID_A1, TA2 = Tilemap.TILE_ID_A2;
        // The values _paintTiles reads for the window, in its read order.
        function readWindow(tm, startX, startY, out) {
            var cols = Math.ceil(tm._width / tm._tileWidth) + 1, rows = Math.ceil(tm._height / tm._tileHeight) + 1;
            var n = cols * rows * 6, a = out && out.length === n ? out : new Int32Array(n), k = 0, hasA1 = false;
            for (var y = 0; y < rows; y++) {
                for (var x = 0; x < cols; x++) {
                    var mx = startX + x, my = startY + y;
                    var t0 = tm._readMapData(mx, my, 0);
                    if (t0 >= TA1 && t0 < TA2) hasA1 = true;
                    a[k++] = t0;
                    a[k++] = tm._readMapData(mx, my, 1);
                    a[k++] = tm._readMapData(mx, my, 2);
                    a[k++] = tm._readMapData(mx, my, 3);
                    a[k++] = tm._readMapData(mx, my, 4);
                    a[k++] = tm._readMapData(mx, my - 1, 1);
                }
            }
            return {data: a, hasA1: hasA1};
        }
        // Everything else a paint depends on, compared by identity/value.
        function sameKey(s, tm, startX, startY) {
            return s.startX === startX && s.startY === startY && s.mapData === tm._mapData &&
                s.mapW === tm._mapWidth && s.mapH === tm._mapHeight && s.flags === tm.flags &&
                s.lastTiles === tm._lastTiles && s.w === tm._width && s.h === tm._height &&
                s.tw === tm._tileWidth && s.th === tm._tileHeight && s.lw === tm._layerWidth &&
                s.lh === tm._layerHeight && s.hw === tm.horizontalWrap && s.vw === tm.verticalWrap &&
                s.lower === tm._lowerBitmap && s.upper === tm._upperBitmap;
        }
        function stillStock(tm) {
            for (var k in tmFns) if (tm[k] !== tmFns[k]) return false;
            return Tilemap.TILE_ID_A1 === TA1 && Tilemap.TILE_ID_A2 === TA2;
        }
        Tilemap.prototype._paintAllTiles = function(startX, startY) {
            var s = snaps.get(this);
            if (s && !this._needsRepaint && this._frameUpdated && stillStock(this) && sameKey(s, this, startX, startY)) {
                var cur = readWindow(this, startX, startY, s.scratch);
                s.scratch = cur.data;
                var same = !cur.hasA1;
                if (same) {
                    var a = cur.data, b = s.data;
                    for (var i = 0; i < a.length; i++) if (a[i] !== b[i]) { same = false; break; }
                }
                if (same) { animSkips++; return; }
            }
            var r = paintAll2.call(this, startX, startY);
            animPaints++;
            if (stillStock(this)) {
                var w = readWindow(this, startX, startY, s && s.data);
                snaps.set(this, {startX: startX, startY: startY, mapData: this._mapData, mapW: this._mapWidth,
                    mapH: this._mapHeight, flags: this.flags, lastTiles: this._lastTiles, w: this._width,
                    h: this._height, tw: this._tileWidth, th: this._tileHeight, lw: this._layerWidth,
                    lh: this._layerHeight, hw: this.horizontalWrap, vw: this.verticalWrap,
                    lower: this._lowerBitmap, upper: this._upperBitmap, data: w.data,
                    scratch: s ? s.scratch : null});
            } else snaps.delete(this);
            return r;
        };
        window.__hrpgAnimSkipStats = function() { return {skips: animSkips, paints: animPaints}; };
        console.log('[logic-fast] tile animation repaint skip on');
    }

    // I2. MZ Tilemap animation repaint skip + zero-alloc CombinedLayer.addRect.
    // Stock rmmz_core.js rebuilds every tile quad in _addAllSpots whenever
    // animationFrame ticks (every 10-30 frames), even when the visible window
    // contains zero A1 animated tiles, and CombinedLayer.addRect allocates an
    // ArrayIterator via for..of on every tile.
    // Off switch: ux0:/data/runtime_no_mz_tile_skip.flag (__hrpgFlags.noMzTileSkip).
    if (typeof Tilemap === 'function' && Tilemap.prototype &&
        typeof Tilemap.prototype._addAllSpots === 'function' &&
        !(window.__hrpgFlags && window.__hrpgFlags.noMzTileSkip) &&
        !window.__hrpgNoMzTileSkip) {
        var mzTmProto = Tilemap.prototype;
        if (Tilemap.CombinedLayer && Tilemap.CombinedLayer.prototype &&
            srcLet(Tilemap.CombinedLayer.prototype.addRect) ===
            'function(setNumber,sx,sy,dx,dy,w,h){for(varchildofthis.children){if(child.size()<Tilemap.Layer.MAX_SIZE){child.addRect(setNumber,sx,sy,dx,dy,w,h);break;}}}') {
            Tilemap.CombinedLayer.prototype.addRect = function(setNumber, sx, sy, dx, dy, w, h) {
                var ch = this.children, max = Tilemap.Layer.MAX_SIZE;
                for (var i = 0, n = ch.length; i < n; i++) {
                    var child = ch[i];
                    if (child.size() < max) {
                        child.addRect(setNumber, sx, sy, dx, dy, w, h);
                        break;
                    }
                }
            };
        }
        if (Tilemap.Layer && Tilemap.Layer.prototype &&
            srcLet(Tilemap.Layer.prototype.addRect) ===
            'function(setNumber,sx,sy,dx,dy,w,h){this._elements.push([setNumber,sx,sy,dx,dy,w,h]);}') {
            Tilemap.Layer.prototype.addRect = function(setNumber, sx, sy, dx, dy, w, h) {
                var elems = this._elements, idx = elems.length;
                var pool = this._hrpgElemPool || (this._hrpgElemPool = []);
                var e = pool[idx];
                if (e) {
                    e[0] = setNumber; e[1] = sx; e[2] = sy; e[3] = dx; e[4] = dy; e[5] = w; e[6] = h;
                } else {
                    e = [setNumber, sx, sy, dx, dy, w, h];
                    pool[idx] = e;
                }
                elems[idx] = e;
            };
        }
        var mzUtStock = 'function(){varox=Math.ceil(this.origin.x);varoy=Math.ceil(this.origin.y);varstartX=Math.floor((ox-this._margin)/this.tileWidth);varstartY=Math.floor((oy-this._margin)/this.tileHeight);this._lowerLayer.x=startX*this.tileWidth-ox;this._lowerLayer.y=startY*this.tileHeight-oy;this._upperLayer.x=startX*this.tileWidth-ox;this._upperLayer.y=startY*this.tileHeight-oy;if(this._needsRepaint||this._lastAnimationFrame!==this.animationFrame||this._lastStartX!==startX||this._lastStartY!==startY){this._lastAnimationFrame=this.animationFrame;this._lastStartX=startX;this._lastStartY=startY;this._addAllSpots(startX,startY);this._needsRepaint=false;}this._sortChildren();PIXI.Container.prototype.updateTransform.call(this);}';
        var mzAddAllStock = 'function(startX,startY){this._lowerLayer.clear();this._upperLayer.clear();varwidthWithMatgin=this.width+this._margin*2;varheightWithMatgin=this.height+this._margin*2;vartileCols=Math.ceil(widthWithMatgin/this.tileWidth)+1;vartileRows=Math.ceil(heightWithMatgin/this.tileHeight)+1;for(vary=0;y<tileRows;y++){for(varx=0;x<tileCols;x++){this._addSpot(startX,startY,x,y);}}}';
        var mzAddSpotStock = 'function(startX,startY,x,y){varmx=startX+x;varmy=startY+y;vardx=x*this.tileWidth;vardy=y*this.tileHeight;vartileId0=this._readMapData(mx,my,0);vartileId1=this._readMapData(mx,my,1);vartileId2=this._readMapData(mx,my,2);vartileId3=this._readMapData(mx,my,3);varshadowBits=this._readMapData(mx,my,4);varupperTileId1=this._readMapData(mx,my-1,1);this._addSpotTile(tileId0,dx,dy);this._addSpotTile(tileId1,dx,dy);this._addShadow(this._lowerLayer,shadowBits,dx,dy);if(this._isTableTile(upperTileId1)&&!this._isTableTile(tileId1)){if(!Tilemap.isShadowingTile(tileId0)){this._addTableEdge(this._lowerLayer,upperTileId1,dx,dy);}}if(this._isOverpassPosition(mx,my)){this._addTile(this._upperLayer,tileId2,dx,dy);this._addTile(this._upperLayer,tileId3,dx,dy);}else{this._addSpotTile(tileId2,dx,dy);this._addSpotTile(tileId3,dx,dy);}}';
        var mzReadStock = 'function(x,y,z){if(this._mapData){varwidth=this._mapWidth;varheight=this._mapHeight;if(this.horizontalWrap){x=x.mod(width);}if(this.verticalWrap){y=y.mod(height);}if(x>=0&&x<width&&y>=0&&y<height){returnthis._mapData[(z*height+y)*width+x]||0;}else{return0;}}else{return0;}}';
        if (srcLet(mzTmProto.updateTransform) === mzUtStock &&
            srcLet(mzTmProto._addAllSpots) === mzAddAllStock &&
            srcLet(mzTmProto._addSpot) === mzAddSpotStock &&
            srcLet(mzTmProto._readMapData) === mzReadStock &&
            typeof WeakMap === 'function') {
            var mzSnaps = new WeakMap();
            var mzFns = {
                _addAllSpots: mzTmProto._addAllSpots,
                _addSpot: mzTmProto._addSpot,
                _addSpotTile: mzTmProto._addSpotTile,
                _addTile: mzTmProto._addTile,
                _addAutotile: mzTmProto._addAutotile,
                _addNormalTile: mzTmProto._addNormalTile,
                _addTableEdge: mzTmProto._addTableEdge,
                _addShadow: mzTmProto._addShadow,
                _readMapData: mzTmProto._readMapData
            };
            var mzTA1 = Tilemap.TILE_ID_A1, mzTA2 = Tilemap.TILE_ID_A2;
            var mzAnimSkips = 0, mzAnimPaints = 0;
            function mzStillStock(tm) {
                for (var k in mzFns) if (tm[k] !== mzFns[k]) return false;
                return Tilemap.TILE_ID_A1 === mzTA1 && Tilemap.TILE_ID_A2 === mzTA2;
            }
            function mzReadWin(tm, startX, startY, buf) {
                var cols = Math.ceil((tm.width + tm._margin * 2) / tm.tileWidth) + 1;
                var rows = Math.ceil((tm.height + tm._margin * 2) / tm.tileHeight) + 1;
                var need = cols * rows * 6;
                var a = buf && buf.length === need ? buf : new Int32Array(need);
                var data = tm._mapData, mw = tm._mapWidth, mh = tm._mapHeight;
                var hw = tm.horizontalWrap, vw = tm.verticalWrap;
                var hasA1 = false, k = 0;
                var stride = mw * mh;
                for (var y = 0; y < rows; y++) {
                    var my = startY + y;
                    var my1 = my - 1;
                    if (vw && mh > 0) {
                        my = ((my % mh) + mh) % mh;
                        my1 = ((my1 % mh) + mh) % mh;
                    }
                    var rowOk = data && my >= 0 && my < mh;
                    var row1Ok = data && my1 >= 0 && my1 < mh;
                    for (var x = 0; x < cols; x++) {
                        var mx = startX + x;
                        if (hw && mw > 0) mx = ((mx % mw) + mw) % mw;
                        if (rowOk && mx >= 0 && mx < mw) {
                            var base = my * mw + mx;
                            var t0 = data[base] || 0;
                            var t1 = data[base + stride] || 0;
                            var t2 = data[base + stride * 2] || 0;
                            var t3 = data[base + stride * 3] || 0;
                            var t4 = data[base + stride * 4] || 0;
                            if ((t0 >= mzTA1 && t0 < mzTA2) || (t1 >= mzTA1 && t1 < mzTA2) ||
                                (t2 >= mzTA1 && t2 < mzTA2) || (t3 >= mzTA1 && t3 < mzTA2)) hasA1 = true;
                            a[k++] = t0; a[k++] = t1; a[k++] = t2; a[k++] = t3; a[k++] = t4;
                        } else {
                            a[k++] = 0; a[k++] = 0; a[k++] = 0; a[k++] = 0; a[k++] = 0;
                        }
                        a[k++] = (row1Ok && mx >= 0 && mx < mw) ? (data[stride + my1 * mw + mx] || 0) : 0;
                    }
                }
                return { data: a, hasA1: hasA1 };
            }
            var origMzUt = mzTmProto.updateTransform;
            mzTmProto.updateTransform = function() {
                if ((window.__hrpgFlags && window.__hrpgFlags.noMzTileSkip) || window.__hrpgNoMzTileSkip) {
                    return origMzUt.call(this);
                }
                var ox = Math.ceil(this.origin.x);
                var oy = Math.ceil(this.origin.y);
                var startX = Math.floor((ox - this._margin) / this.tileWidth);
                var startY = Math.floor((oy - this._margin) / this.tileHeight);
                this._lowerLayer.x = startX * this.tileWidth - ox;
                this._lowerLayer.y = startY * this.tileHeight - oy;
                this._upperLayer.x = startX * this.tileWidth - ox;
                this._upperLayer.y = startY * this.tileHeight - oy;
                if (this._needsRepaint ||
                    this._lastAnimationFrame !== this.animationFrame ||
                    this._lastStartX !== startX ||
                    this._lastStartY !== startY) {
                    var onlyAnim = !this._needsRepaint && this._lastStartX === startX && this._lastStartY === startY;
                    var s = mzSnaps.get(this);
                    var skip = false;
                    if (onlyAnim && s && mzStillStock(this) &&
                        s.startX === startX && s.startY === startY && s.mapData === this._mapData &&
                        s.mw === this._mapWidth && s.mh === this._mapHeight && s.flags === this.flags &&
                        s.w === this.width && s.h === this.height && s.margin === this._margin &&
                        s.tw === this.tileWidth && s.th === this.tileHeight &&
                        s.hw === this.horizontalWrap && s.vw === this.verticalWrap &&
                        s.lower === this._lowerLayer && s.upper === this._upperLayer) {
                        var cur = mzReadWin(this, startX, startY, s.scratch);
                        s.scratch = cur.data;
                        if (!cur.hasA1) {
                            var a = cur.data, b = s.data, same = true;
                            for (var i = 0, n = a.length; i < n; i++) {
                                if (a[i] !== b[i]) { same = false; break; }
                            }
                            if (same) skip = true;
                        }
                    }
                    this._lastAnimationFrame = this.animationFrame;
                    this._lastStartX = startX;
                    this._lastStartY = startY;
                    if (skip) {
                        mzAnimSkips++;
                    } else {
                        this._addAllSpots(startX, startY);
                        mzAnimPaints++;
                        if (mzStillStock(this)) {
                            var w = mzReadWin(this, startX, startY, s && s.data);
                            mzSnaps.set(this, {
                                startX: startX, startY: startY, mapData: this._mapData,
                                mw: this._mapWidth, mh: this._mapHeight, flags: this.flags,
                                w: this.width, h: this.height, margin: this._margin,
                                tw: this.tileWidth, th: this.tileHeight,
                                hw: this.horizontalWrap, vw: this.verticalWrap,
                                lower: this._lowerLayer, upper: this._upperLayer,
                                data: w.data, scratch: s ? s.scratch : null
                            });
                        } else {
                            mzSnaps.delete(this);
                        }
                    }
                    this._needsRepaint = false;
                }
                this._sortChildren();
                PIXI.Container.prototype.updateTransform.call(this);
            };
            window.__hrpgMzAnimSkipStats = function() { return { skips: mzAnimSkips, paints: mzAnimPaints }; };
            console.log('[logic-fast] MZ tile animation repaint skip on');
        }
    }

    // P. Picture sprites with no picture. MV keeps a sprite for each of the
    // 100 picture ids and updates every one each update; with no picture set
    // and the sprite already blank, stock update changes nothing beyond
    // calling picture(). Then only picture() is called.
    var stockPic = {
        update: "function(){Sprite.prototype.update.call(this);this.updateBitmap();if(this.visible){this.updateOrigin();this.updatePosition();this.updateScale();this.updateTone();this.updateOther();}}",
        updateMZ: "function(){Sprite_Clickable.prototype.update.call(this);this.updateBitmap();if(this.visible){this.updateOrigin();this.updatePosition();this.updateScale();this.updateTone();this.updateOther();}}",
        updateBitmap: "function(){varpicture=this.picture();if(picture){varpictureName=picture.name();if(this._pictureName!==pictureName){this._pictureName=pictureName;this.loadBitmap();}this.visible=true;}else{this._pictureName='';this.bitmap=null;this.visible=false;}}"
    };
    var stockSpriteUpdate = "function(){this.children.forEach(function(child){if(child.update){child.update();}});}",
        stockSpriteUpdateMZ = "function(){for(varchildofthis.children){if(child.update){child.update();}}}";
    if (typeof Sprite !== 'undefined' &&
        (srcLet(Sprite.prototype.update) === stockSpriteUpdate || srcLet(Sprite.prototype.update) === stockSpriteUpdateMZ)) {
        Sprite.prototype.update = function() {
            var ch = this.children, n = ch.length;
            for (var i = 0; i < n; i++) {
                var child = ch[i];
                if (child && child.update) child.update();
            }
        };
    }
    if (typeof WindowLayer !== 'undefined' &&
        (srcLet(WindowLayer.prototype.update) === stockSpriteUpdate || srcLet(WindowLayer.prototype.update) === stockSpriteUpdateMZ)) {
        WindowLayer.prototype.update = function() {
            var ch = this.children, n = ch.length;
            for (var i = 0; i < n; i++) {
                var child = ch[i];
                if (child && child.update) child.update();
            }
        };
    }
    if (typeof Window !== 'undefined' && Window.prototype) {
        var stockWinUpd = 'function(){if(this.active){this._animationCount++;}this.children.forEach(function(child){if(child.update){child.update();}});}';
        var stockWinUpdMZ = 'function(){if(this.active){this._animationCount++;}for(varchildofthis.children){if(child.update){child.update();}}}';
        if (srcLet(Window.prototype.update) === stockWinUpd || srcLet(Window.prototype.update) === stockWinUpdMZ) {
            Window.prototype.update = function() {
                if (this.active) this._animationCount++;
                var ch = this.children, n = ch.length;
                var leafFn = window.__hrpgSpriteUpdateLeafNoop;
                for (var i = 0; i < n; i++) {
                    var child = ch[i];
                    if (!child || !child.update) continue;
                    if (leafFn && child.children && child.children.length === 0 && leafFn(child)) continue;
                    child.update();
                }
            };
        }
        var lazyWinSkin = false;
        var origWinRefreshBack = null, origWinRefreshFrame = null;
        if (typeof Window.prototype._refreshBack === 'function' &&
            typeof Window.prototype._refreshFrame === 'function' &&
            !window.__hrpgNoLazyWindowSkin) {
            var rbSrc = srcLet(Window.prototype._refreshBack);
            var rfSrc = srcLet(Window.prototype._refreshFrame);
            // The other kind (Karryn's Prison): back and frame are nine sprites cut
            // from the skin, all made again at every size, padding and skin change.
            var skinSprites = __hrpgFnv(rbSrc) === 681826229 && __hrpgFnv(rfSrc) === 1110230128;
            if (skinSprites || (rbSrc.indexOf('this._windowBackSprite.bitmap=') !== -1 &&
                rbSrc.indexOf('newBitmap(') !== -1 &&
                rfSrc.indexOf('this._windowFrameSprite.bitmap=') !== -1 &&
                rfSrc.indexOf('newBitmap(') !== -1)) {
                origWinRefreshBack = Window.prototype._refreshBack;
                origWinRefreshFrame = Window.prototype._refreshFrame;
                // GPU-scaled MV Window._refreshBack: cache one 96x96 toned gradient +
                // one 96x96 toned pattern per (windowskin, tone) instead of allocating a
                // full WxH mutable canvas for every window (~10-15 MB RAM saved in menus/battles).
                var stockRefreshBackMv = 'function(){varm=this._margin;varw=this._width-m*2;varh=this._height-m*2;varbitmap=newBitmap(w,h);this._windowBackSprite.bitmap=bitmap;this._windowBackSprite.setFrame(0,0,w,h);this._windowBackSprite.move(m,m);if(w>0&&h>0&&this._windowskin){varp=96;bitmap.blt(this._windowskin,0,0,p,p,0,0,w,h);for(vary=0;y<h;y+=p){for(varx=0;x<w;x+=p){bitmap.blt(this._windowskin,0,p,p,p,x,y,p,p);}}vartone=this._colorTone;bitmap.adjustTone(tone[0],tone[1],tone[2]);}}';
                var TilingCtor = (typeof PIXI !== 'undefined') && ((PIXI.extras && PIXI.extras.TilingSprite) || PIXI.TilingSprite);
                var gpuWinBack = (rbSrc === stockRefreshBackMv && typeof TilingCtor === 'function' &&
                                  typeof Bitmap === 'function' && !window.__hrpgNoGpuWinBack);
                if (gpuWinBack) {
                    var wbSkinCache = typeof WeakMap === 'function' ? new WeakMap() : null;
                    // These two tiles are the runtime's own, shared by every window. A
                    // game's bitmap collector (liply_GC, SAN_GC) does not see the
                    // pattern tile in the scene and freed it under open windows, which
                    // then lost their pattern. They are tiny: never let it free them.
                    var keepTile = function(bm) {
                        var nop = function() {};
                        bm.free = bm.destroy = nop;
                        if (bm._baseTexture) bm._baseTexture.destroy = nop;
                    };
                    var getGpuWinBackEntry = function(skin, r, g, b) {
                        if (!skin || !skin.isReady() || !wbSkinCache) return null;
                        var byTone = wbSkinCache.get(skin);
                        if (!byTone) { byTone = Object.create(null); wbSkinCache.set(skin, byTone); }
                        var key = (r | 0) + ',' + (g | 0) + ',' + (b | 0);
                        var ent = byTone[key];
                        // MV bitmap collectors can free either shared tile on
                        // scene changes while the windowskin remains loaded.
                        // Check on refresh only. A cache hit must have both
                        // base textures or the next window draws without a back.
                        if (ent && ent.bg._baseTexture && ent.pat._baseTexture &&
                            ent.bg._baseTexture.hasLoaded !== false &&
                            ent.pat._baseTexture.hasLoaded !== false) return ent;
                        if (ent) delete byTone[key];
                        var keys = Object.keys(byTone);
                        if (keys.length >= 16) delete byTone[keys[0]];
                        var p = 96;
                        var bg = new Bitmap(p, p);
                        bg.__hrpgShared = true;
                        if (bg._canvas) bg._canvas.__hrpgShared = true;
                        if (bg.__canvas) bg.__canvas.__hrpgShared = true;
                        bg.blt(skin, 0, 0, p, p, 0, 0, p, p);
                        if (r || g || b) bg.adjustTone(r, g, b);
                        var pat = new Bitmap(p, p);
                        pat.__hrpgShared = true;
                        if (pat._canvas) pat._canvas.__hrpgShared = true;
                        if (pat.__canvas) pat.__canvas.__hrpgShared = true;
                        pat.blt(skin, 0, p, p, p, 0, 0, p, p);
                        if (r || g || b) pat.adjustTone(r, g, b);
                        keepTile(bg);
                        keepTile(pat);
                        var patTex = new PIXI.Texture(pat._baseTexture, new PIXI.Rectangle(0, 0, p, p));
                        ent = { bg: bg, pat: pat, patTex: patTex };
                        byTone[key] = ent;
                        return ent;
                    };
                    var origBackRef = origWinRefreshBack;
                    origWinRefreshBack = function() {
                        var m = this._margin;
                        var w = this._width - m * 2;
                        var h = this._height - m * 2;
                        var spr = this._windowBackSprite;
                        if (!spr) return origBackRef.call(this);
                        if (w <= 0 || h <= 0 || !this._windowskin || !this._windowskin.isReady()) {
                            if (spr._hrpgBackPat) spr._hrpgBackPat.visible = false;
                            spr.scale.set(1, 1);
                            return origBackRef.call(this);
                        }
                        var tone = this._colorTone || [0, 0, 0];
                        var ent = getGpuWinBackEntry(this._windowskin, tone[0] || 0, tone[1] || 0, tone[2] || 0);
                        if (!ent) {
                            if (spr._hrpgBackPat) spr._hrpgBackPat.visible = false;
                            spr.scale.set(1, 1);
                            return origBackRef.call(this);
                        }
                        spr.bitmap = ent.bg;
                        spr.setFrame(0, 0, 96, 96);
                        spr.move(m, m);
                        spr.scale.set(w / 96, h / 96);
                        var patSpr = spr._hrpgBackPat;
                        if (!patSpr) {
                            patSpr = new TilingCtor(ent.patTex, w, h);
                            spr._hrpgBackPat = patSpr;
                            spr.addChild(patSpr);
                        } else {
                            if (patSpr.texture !== ent.patTex) patSpr.texture = ent.patTex;
                            patSpr.width = w;
                            patSpr.height = h;
                            patSpr.visible = true;
                        }
                        patSpr.scale.set(96 / w, 96 / h);
                    };
                }
                lazyWinSkin = true;
                Window.prototype._refreshBack = function() {
                    if (this._windowBackSprite && !this._hrpgFlushingWin) {
                        this._hrpgBackDirty = true;
                        return;
                    }
                    this._hrpgBackDirty = false;
                    return origWinRefreshBack.call(this);
                };
                Window.prototype._refreshFrame = function() {
                    if (this._windowFrameSprite && !this._hrpgFlushingWin) {
                        this._hrpgFrameDirty = true;
                        return;
                    }
                    this._hrpgFrameDirty = false;
                    return origWinRefreshFrame.call(this);
                };
                console.log('[logic-fast] lazy MV Window skin painting on' + (gpuWinBack ? ' (GPU back)' : ''));
            }
        }
        var stockWinUT = 'function(){this._updateCursor();this._updateArrows();this._updatePauseSign();this._updateContents();PIXI.Container.prototype.updateTransform.call(this);}';
        var isStockWinUT = srcLet(Window.prototype.updateTransform) === stockWinUT;
        if (isStockWinUT || lazyWinSkin) {
            var origWinUT = Window.prototype.updateTransform;
            Window.prototype.updateTransform = function() {
                if (lazyWinSkin && this._openness > 0 && this.visible &&
                    (this._hrpgBackDirty || this._hrpgFrameDirty)) {
                    // A window can lose its back and frame before it is first shown.
                    if (this._windowBackSprite && this._windowBackSprite._destroyed) this._hrpgBackDirty = false;
                    if (this._windowFrameSprite && this._windowFrameSprite._destroyed) this._hrpgFrameDirty = false;
                    this._hrpgFlushingWin = true;
                    window.__hrpgInWinSkin = (window.__hrpgInWinSkin || 0) + 1;
                    try {
                        if (this._hrpgBackDirty) {
                            this._hrpgBackDirty = false;
                            var prevBack = this._windowBackSprite && this._windowBackSprite.bitmap;
                            origWinRefreshBack.call(this);
                            var nextBack = this._windowBackSprite && this._windowBackSprite.bitmap;
                            if (nextBack && nextBack !== prevBack) {
                                if (!nextBack.__hrpgShared) nextBack.__hrpgWindowPart = this;
                                if (prevBack && !prevBack.__hrpgShared && prevBack.__hrpgWindowPart === this) {
                                    prevBack.__hrpgWindowPart = null;
                                    var prevBc = !prevBack._url && (prevBack.__canvas || prevBack._canvas);
                                    if (prevBc && !prevBc.__hrpgShared && typeof prevBc.__hrpgRelease === 'function') prevBc.__hrpgRelease();
                                }
                            }
                        }
                        if (this._hrpgFrameDirty) {
                            this._hrpgFrameDirty = false;
                            var prevFrame = this._windowFrameSprite && this._windowFrameSprite.bitmap;
                            origWinRefreshFrame.call(this);
                            var nextFrame = this._windowFrameSprite && this._windowFrameSprite.bitmap;
                            if (nextFrame && nextFrame !== prevFrame) {
                                nextFrame.__hrpgWindowPart = this;
                                if (prevFrame && prevFrame.__hrpgWindowPart === this) {
                                    prevFrame.__hrpgWindowPart = null;
                                    var prevFc = !prevFrame._url && (prevFrame.__canvas || prevFrame._canvas);
                                    if (prevFc && typeof prevFc.__hrpgRelease === 'function') prevFc.__hrpgRelease();
                                }
                            }
                        }
                    } finally {
                        window.__hrpgInWinSkin--;
                        this._hrpgFlushingWin = false;
                    }
                }
                if (isStockWinUT && this._openness <= 0 &&
                    this._windowSpriteContainer && this._windowSpriteContainer.scale.y === 0 &&
                    this._windowSpriteContainer.worldTransform &&
                    this._windowSpriteContainer.worldTransform.d === 0 &&
                    this._windowContentsSprite && !this._windowContentsSprite.visible &&
                    this._windowCursorSprite && !this._windowCursorSprite.visible &&
                    this._downArrowSprite && !this._downArrowSprite.visible &&
                    this._upArrowSprite && !this._upArrowSprite.visible &&
                    this._windowPauseSignSprite && !this._windowPauseSignSprite.visible &&
                    this.children.length === 6) {
                    this._boundsID++;
                    this.transform.updateTransform(this.parent.transform);
                    this.worldAlpha = this.alpha * this.parent.worldAlpha;
                    return;
                }
                return origWinUT.call(this);
            };
        }
    }
    // MV clears and paints the entire party status once for each battler
    // (enemies included) inside a single synchronous endTurn. Only the last
    // paint reaches the renderer. Keep YEP's outer turn handling and the
    // per-battler status and log effects. Leave custom refresh hooks alone.
    if (window.Yanfly && Yanfly.BEC && window.BattleManager && window.Window_BattleStatus &&
        __hrpgFnv(srcLet(Yanfly.BEC.BattleManager_endTurn)) === 881388613 &&
        srcLet(BattleManager.refreshStatus) === 'function(){this._statusWindow.refresh();}') {
        (function() {
            var proto = Window_BattleStatus.prototype;
            var paint = BattleManager.refreshStatus;
            var members = BattleManager.allBattleMembers;
            if (!window.Window_BattleLog ||
                srcLet(members) !== "function(){return$gameParty.members().concat($gameTroop.members());}") return;
            var affected = Window_BattleLog.prototype.displayAutoAffectedStatus;
            var regen = Window_BattleLog.prototype.displayRegeneration;
            if (srcLet(affected) !== "function(target){if(target.result().isStatusAffected()){this.displayAffectedStatus(target,null);this.push('clear');}}" ||
                srcLet(regen) !== "function(subject){this.push('popupDamage',subject);}") return;
            var original = Yanfly.BEC.BattleManager_endTurn;
            // Normalized MV methods shared by the stock HUD and the
            // OctoBattle / PrettySleekGauges layout.
            var expected = {
                refresh: 2408499148, drawAllItems: 2013803949, drawItem: 4147158392,
                drawGaugeArea: 3499960246, drawGaugeAreaWithTp: 2923421246,
                drawGaugeAreaWithoutTp: 485953160, drawActorIcons: 982068441,
                drawActorName: 4011525584, drawGauge: 1633846103, drawIcon: 1863845466,
                drawBasicArea: 3962025079, drawActorHp: 614840120,
                drawActorMp: 846796945, drawActorTp: 1702761060
            };
            if (__hrpgFnv(srcLet(proto.drawBasicArea)) === 4158236362) {
                expected.drawBasicArea = 4158236362;
                expected.drawBoostIcons = 659849314;
                expected.drawSmallBoostIcon = 1622661096;
                expected.drawActorHp = 1542877336;
                expected.drawActorMp = 3687314661;
                expected.drawActorTp = 569087358;
                expected.drawAnimatedGauge = 2598155776;
            }
            var keys = Object.keys(expected), refs = [];
            for (var i = 0; i < keys.length; ++i) {
                var fn = proto[keys[i]];
                if (__hrpgFnv(srcLet(fn)) !== expected[keys[i]]) return;
                refs.push(fn);
            }
            function canBatch(bm) {
                var w = bm._statusWindow;
                if (!w || w.constructor !== Window_BattleStatus || bm.refreshStatus !== paint ||
                    bm.allBattleMembers !== members || !bm._logWindow ||
                    bm._logWindow.displayAutoAffectedStatus !== affected ||
                    bm._logWindow.displayRegeneration !== regen) return false;
                for (var i = 0; i < keys.length; ++i)
                    if (w[keys[i]] !== refs[i]) return false;
                return true;
            }
            Yanfly.BEC.BattleManager_endTurn = function() {
                if (!canBatch(this)) return original.apply(this, arguments);
                this._phase = 'turnEnd';
                this._preemptive = false;
                this._surprise = false;
                this.allBattleMembers().forEach(function(battler, index, members) {
                    battler.onTurnEnd();
                    if (index === members.length - 1 || !canBatch(this)) this.refreshStatus();
                    this._logWindow.displayAutoAffectedStatus(battler);
                    this._logWindow.displayRegeneration(battler);
                }, this);
                if (this.isForcedTurn()) this._turnForced = false;
            };
            console.log('[logic-fast] batched MV turn-end status on');
        })();
    }
    // YEP attaches an always-open selection window per enemy directly to
    // Scene_Battle. A fully faded selector draws nothing, even though its
    // openness is 255. Only skip traversal for the stock six-part layout.
    // Resume layout on the first active tick, before any fade-in or drawing.
    if (typeof Window_EnemyVisualSelect === 'function' &&
        typeof Scene_Battle === 'function' && typeof Window === 'function' &&
        typeof PIXI !== 'undefined' && PIXI.Container && window.Yanfly && Yanfly.BEC) {
        var ep = Window_EnemyVisualSelect.prototype;
        var renderSelection = ep.renderCanvas, transformSelection = ep.updateTransform;
        if (typeof renderSelection === 'function' && renderSelection === PIXI.Container.prototype.renderCanvas &&
            transformSelection === Window.prototype.updateTransform && isStockWinUT &&
            srcLet(ep.update) === 'function(){Window_Base.prototype.update.call(this);if(!this._battler)return;this.updateWindowAspects();}') {
            function transparentSelector(w) {
                return w.parent instanceof Scene_Battle && !w._mask && w.children.length === 6 &&
                    w._windowSpriteContainer && w._windowSpriteContainer.alpha === 0 &&
                    w._windowContentsSprite && w._windowContentsSprite.alpha === 0 &&
                    w._cursorRect && !w._cursorRect.width && !w._cursorRect.height &&
                    !w.pause && !w.downArrowVisible && !w.upArrowVisible;
            }
            var aspects = ep.updateWindowAspects;
            if (srcLet(aspects) === 'function(){this.updateBattlerName();this.updateWindowSize();this.updateWindowPosition();this.updateOpacity();this.updateRefresh();this.updateCursor();}' &&
                srcLet(ep.isShowWindow) === 'function(){varscene=SceneManager._scene;if(!scene._enemyWindow)returnfalse;varenemyWindow=scene._enemyWindow;if(!enemyWindow.active)returnfalse;if(!this._battler.isAppeared())returnfalse;if(this._battler.isDead()){returnenemyWindow._selectDead;}returnenemyWindow._enemies.contains(this._battler);}' &&
                srcLet(ep.updateOpacity) === 'function(){if(this.isShowWindow()){this.contentsOpacity+=32;}else{this.contentsOpacity-=32;}}') {
                var showTarget = ep.isShowWindow, fadeTarget = ep.updateOpacity;
                ep.updateWindowAspects = function() {
                    var scene = SceneManager._scene;
                    if (scene && scene === this.parent && scene._enemyWindow && !scene._enemyWindow.active &&
                        this.isShowWindow === showTarget && this.updateOpacity === fadeTarget &&
                        transparentSelector(this)) return;
                    return aspects.call(this);
                };
                ep.updateWindowAspects.__hrpgDeferred = true;
                console.log('[logic-fast] deferred YEP target layout on');
            }
            ep.updateTransform = function() {
                if (!transparentSelector(this)) return transformSelection.call(this);
                this._boundsID++;
                this.transform.updateTransform(this.parent.transform);
                this.worldAlpha = this.alpha * this.parent.worldAlpha;
            };
            ep.renderCanvas = function(renderer) {
                if (!transparentSelector(this)) return renderSelection.call(this, renderer);
            };
            ep.renderCanvas.__hrpgBatchSafe = true;
            console.log('[logic-fast] transparent YEP target windows on');
        }
    }
    if (typeof Tilemap !== 'undefined') {
        var stockTmUpdate = "function(){this.animationCount++;this.animationFrame=Math.floor(this.animationCount/30);this.children.forEach(function(child){if(child.update){child.update();}});for(vari=0;i<this.bitmaps.length;i++){if(this.bitmaps[i]){this.bitmaps[i].touch();}}}";
        var stockTmUpdateMZ = "function(){this.animationCount++;this.animationFrame=Math.floor(this.animationCount/30);for(varchildofthis.children){if(child.update){child.update();}}}";
        var canParkEmpty = typeof Sprite_Character === 'function' && typeof WeakMap === 'function' &&
            !window.__hrpgNoParkEmptyChars && window.__hrpgWalkFast && window.__hrpgWalkFast.offscreen;
        var canParkOff = canParkEmpty && !window.__hrpgNoParkOffscreenChars &&
            typeof Game_Event === 'function' && typeof Game_CharacterBase === 'function' &&
            typeof Graphics !== 'undefined' &&
            (srcLet(Game_CharacterBase.prototype.screenX) === 'function(){vartw=$gameMap.tileWidth();returnMath.round(this.scrolledX()*tw+tw/2);}' ||
             srcLet(Game_CharacterBase.prototype.screenX) === 'function(){vartw=$gameMap.tileWidth();returnMath.floor(this.scrolledX()*tw+tw/2);}') &&
            (srcLet(Game_CharacterBase.prototype.screenY) === 'function(){varth=$gameMap.tileHeight();returnMath.round(this.scrolledY()*th+th-this.shiftY()-this.jumpHeight());}' ||
             srcLet(Game_CharacterBase.prototype.screenY) === 'function(){varth=$gameMap.tileHeight();returnMath.floor(this.scrolledY()*th+th-this.shiftY()-this.jumpHeight());}') &&
            srcLet(Game_CharacterBase.prototype.scrolledX) === 'function(){return$gameMap.adjustX(this._realX);}' &&
            srcLet(Game_CharacterBase.prototype.scrolledY) === 'function(){return$gameMap.adjustY(this._realY);}';
        var parkedMap = canParkEmpty ? new WeakMap() : null;
        var parkStats = { parked: 0, woke: 0, offParked: 0, offWoke: 0 };
        var scUpdRef = canParkEmpty ? Sprite_Character.prototype.update : null;
        var FLp = window.__hrpgFlags || (window.__hrpgFlags = {});
        window.__hrpgParkStats = function() { return parkStats; };
        // A hidden Sprite_Base with no children, no animations and no horror
        // filter does nothing in its update: Sprite.update loops over no
        // children, updateVisibility sets visible = !_hiding (already false),
        // updateAnimationSprites has nothing to run. Tiled maps keep a pool
        // of 256 hidden priority-tile sprites (YED_Tiled, OMORI).
        var SB = typeof Sprite_Base === 'function' ? Sprite_Base.prototype : null;
        var sbUpd = SB && srcLet(SB.update) === 'function(){Sprite.prototype.update.call(this);this.updateVisibility();this.updateAnimationSprites();}' ? SB.update : null;
        var sbVis = SB && srcLet(SB.updateVisibility) === 'function(){this.visible=!this._hiding;}' ? SB.updateVisibility : null;
        var sbAnim = SB && srcLet(SB.updateAnimationSprites).indexOf('function(){if(this._animationSprites.length>0){') === 0 ? SB.updateAnimationSprites : null;
        function idleBaseSprite(c) {
            if (!sbUpd || !sbVis || !sbAnim || c.update !== sbUpd || c.visible !== !c._hiding ||
                c.children.length !== 0 || !c._animationSprites || c._animationSprites.length !== 0 ||
                c.updateVisibility !== sbVis || c.updateAnimationSprites !== sbAnim ||
                FLp.noIdleSkip || !window.__hrpgSpriteUpdateLeafNoop) return false;
            return window.__hrpgSpriteUpdateLeafNoop(c);
        }
        // A character sprite that draws nothing (its character has no
        // graphic, or it is a hidden YED_Tiled reflection that stays hidden)
        // and has nothing in flight. Its full update would only rewrite its
        // own frame, position and opacity, which show nothing, and would end
        // character flags that are already off. Every method on that path is
        // checked at first use against the known sources (stock MV plus the
        // OMORI layers: Omori BASE, Liquid event icons, YEP mini labels with
        // GTP_OmoriFixes, YED_Tiled reflections); any other code turns it off.
        if (FLp.exposeChecks) { window.__hrpgIdleBase = idleBaseSprite; window.__hrpgQuietChar = function(c) { return quietCharSprite(c); }; }
        var quietState = null;   // null: not checked yet; false: off; object: on
        var quietProto = typeof WeakMap === 'function' ? new WeakMap() : null;
        function fnv(str) {
            var h = 0x811c9dc5;
            for (var i = 0; i < str.length; i++) { h ^= str.charCodeAt(i); h = Math.imul(h, 16777619) >>> 0; }
            return h.toString(16);
        }
        function hof(f) { return typeof f === 'function' ? fnv(srcLet(f)) : ''; }
        // Common plugins that wrap a character sprite's methods, by the hash
        // of the wrapper. What each one does for a sprite that draws nothing
        // is in layersQuiet. The wrapped function is hidden in the plugin's
        // closure: __hrpgLayers (rpg_update_helpers.js) has it.
        var LAYERS = {
            update: { '4f941c2f': 'light', 'bf2f3ce7': 'shadow', 'ac7bcd59': 'motion', 'd9f32cc0': 'extend' },
            updateBitmap: { '157d3a8': 'extend', '91ce270b': 'popup' },
            isImageChanged: { '3324ab97': 'extend' },
            updatePosition: { '897b03f': 'turn' },
            updateOther: { '858fa80e': 'dash', '6469f0b1': 'turn', '212142c5': 'charEx' },
            isAnimationPlaying: { '31d45898': 'xpAnim' }
        };
        // The function under a known wrapper, or null.
        function underLayer(k, f, st) {
            var name = LAYERS[k] && LAYERS[k][hof(f)], list = window.__hrpgLayers && __hrpgLayers['Sprite_Character.' + k];
            if (!name || !list || window.__hrpgNoQuietLayers) return null;
            for (var i = list.length - 1; i > 0; i--) if (list[i].f === f) {
                st.ext = st.ext || {};
                st.ext[name] = true;
                return list[i - 1].f;
            }
            return null;
        }
        // True when the plugin layers would change nothing on this sprite but
        // its position, which the caller then sets.
        function layersQuiet(s, c, e) {
            if (e.light && (c._requestAnimeLight || s._animeLight !== c._animeLight || c._animeLight)) return false;
            if (e.shadow && !c._shadow !== !s._shadowSprite) return false;
            if (e.popup && s._imageChange) return false;
            if (e.turn && (c._anchorCenter || s._originalAnchorY !== undefined)) return false;
            var moving = (e.dash || e.motion) && c.isMoving();
            if (e.dash && (moving || s.T_lastMoving) && (c._memberIndex ? $gamePlayer.isDashing() : c.isDashing())) return false;
            var sx = 1, sy = 1;
            if (e.charEx) { sx = c.screenScaleX(); sy = c.screenScaleY(); }
            if (e.extend) {
                if ($gameMap.useUltraMode7 || c._originX != null || c._originY != null) return false;
                sx = c._scaleX / 100; sy = c._scaleY / 100;
            }
            if (e.motion) {
                var z = c._zoomData, r = c._rotationData;
                if (c._collapseData[0] > 0 || c._swingData[0] > 0 || c._floatData[0] > 0 || c._breathData[0] > 0 ||
                    c._shakeData[0] > 0 || c._ghostData[0] > 0 || z[0] !== z[2] || z[1] !== z[3] || r[0] !== r[1] ||
                    c._shakeData[1] !== 0 || c._floatData[1] !== 0) return false;
                if (e.extend && (sx !== 1 || sy !== 1)) return false;
                sx = c.motionZX(); sy = c.motionZY();
            }
            if (s.scale.x !== sx || s.scale.y !== sy) return false;
            if (e.dash) s.T_lastMoving = moving;
            if (e.motion) s._isPrevMoving = moving;
            return true;
        }
        function quietSetup() {
            if (typeof Sprite_Character !== 'function' || typeof Game_CharacterBase !== 'function' || !SB ||
                !quietProto || !window.__hrpgSpriteUpdateLeafNoop) return false;
            var P = Sprite_Character.prototype, Q = Game_CharacterBase.prototype;
            var st = { omori: false, liquid: false, eml: false, gtp: false, fail: '' };
            function need(o, k, h) { if (!st.fail && hof(o[k]) !== h) st.fail = k + ' ' + hof(o[k]) + ' ' + srcLet(o[k]).slice(0, 120); }
            // The same for a method that known plugins may have wrapped.
            function needUnder(k, h, top) {
                var g = top || P[k];
                for (var n = 0; n < 6 && !st.fail && hof(g) !== h; n++) {
                    var u = underLayer(k, g, st);
                    if (u) g = u; else st.fail = k + ' ' + hof(g) + ' ' + srcLet(g).slice(0, 120);
                }
            }
            var f = P.update, below;
            for (var depth = 0; depth < 10 && !st.fail; depth++) {
                if (f && f.__hrpgInner) { f = f.__hrpgInner; continue; }   // our own last-pass gate
                var h = hof(f);
                if (h === 'ad92bdf4') break;   // stock MV
                if (h === 'ca958bc7' && !st.omori && typeof _TDS_ === 'object' && _TDS_.OmoriBASE) {
                    st.omori = true;
                    need(P, 'updateBobble', '32e7511e'); need(P, 'updateInputIcon', '865f2414'); need(P, 'updateShadow', '851abb6f');
                    f = _TDS_.OmoriBASE.Sprite_Character_update;
                } else if (h === '37d343a5' && !st.liquid && typeof Liquid === 'object' && Liquid.Eventcons) {
                    st.liquid = true;
                    need(P, 'updateEventcon', 'b4e8699c'); need(P, 'setupEventcon', 'c462ae5c'); need(P, 'isEventconPlaying', 'ca348849');
                    need(P, 'updateAnimation', '6150e4d5'); need(Liquid.Eventcons, 'Sprite_Character_updateAnimation', '531902b5');
                    need(Q, 'eventconId', 'b1d31f16'); need(Q, 'endEventcon', '436031b0');
                    f = Liquid.Eventcons.Sprite_Character_update;
                } else if (h === '757ae9b3' && !st.eml && typeof Yanfly === 'object' && Yanfly.EML) {
                    st.eml = true;
                    // Our lazy mini label (below) wraps the three; read through it.
                    var lz = P.setupMiniLabel && P.setupMiniLabel.__hrpgLazyOrig;
                    var LBL = lz ? { setupMiniLabel: lz, updateMiniLabel: P.updateMiniLabel.__hrpgLazyOrig,
                                     updateMiniLabelZoom: P.updateMiniLabelZoom.__hrpgLazyOrig } : P;
                    st.lazyLabel = !!lz;
                    if (lz && (!LBL.updateMiniLabel || !LBL.updateMiniLabelZoom)) st.fail = 'lazy mini label';
                    var sm = hof(LBL.setupMiniLabel);
                    if (sm === 'c2c98ffc') st.gtp = true; else if (sm !== 'c9b189f' && !st.fail) st.fail = 'setupMiniLabel ' + sm;
                    need(LBL, 'updateMiniLabel', '96c146a0'); need(P, 'positionMiniLabel', '73367081'); need(LBL, 'updateMiniLabelZoom', '3021666c');
                    f = Yanfly.EML.Sprite_Character_update;
                } else if ((below = underLayer('update', f, st))) {
                    f = below;
                } else st.fail = 'update layer ' + h + ' ' + srcLet(f).slice(0, 160);
            }
            if (!st.fail && hof(f) !== 'ad92bdf4') st.fail = 'update depth';
            if (!st.liquid) need(P, 'updateAnimation', '531902b5');
            // Our async bitmap swap (below) wraps updateBitmap; with no image
            // change and no held frame it only calls the original.
            var ubm = P.updateBitmap;
            if (ubm && ubm.__hrpgSwapHold && ubm.__hrpgOrig) { st.swapHold = true; ubm = ubm.__hrpgOrig; }
            needUnder('updateBitmap', '80ad6fc', ubm); needUnder('isImageChanged', '6d5d49ac'); need(P, 'updateFrame', '7b724bac');
            needUnder('updatePosition', '39870b79'); needUnder('updateOther', '4bd74ea0'); need(P, 'updateBalloon', '3c6bc0b2');
            need(P, 'setupBalloon', 'dcf7f2df'); need(P, 'setupAnimation', 'c9654321'); need(P, 'updateVisibility', '3d5c86f2');
            need(P, 'isBalloonPlaying', 'a6d99112'); needUnder('isAnimationPlaying', '49ea057e');
            need(SB, 'update', '674d65da'); need(SB, 'updateVisibility', '498e7a61'); need(SB, 'updateAnimationSprites', 'a1c95b7e');
            need(Q, 'animationId', '6453a3b9'); need(Q, 'balloonId', '7ab7cea8'); need(Q, 'bushDepth', '324931ed');
            need(Q, 'endAnimation', '209f53f2'); need(Q, 'endBalloon', '69cb332d');
            var e = st.ext;
            if (e) {
                if (e.light) { need(P, 'updateAnimeLight', '66221bcd'); need(Q, 'isAnimeLightRequested', '3e70ba0b'); }
                if (e.shadow) need(P, 'updateShadow', '8df584c1');
                if (e.dash) need(P, 'updateDashMotion', '5cace3e0');
                if (e.charEx) { need(Q, 'screenScaleX', 'c13c9596'); need(Q, 'screenScaleY', '2db14d29'); }
                if (e.extend) {
                    need(P, 'updateExtend', '24f8d2bd'); need(P, 'isCustomImageChanged', 'a29718ef');
                    need(Q, 'scaleX', '4bcdcce8'); need(Q, 'scaleY', 'b99340b3'); need(Q, 'originX', 'efaa9314'); need(Q, 'originY', '5c32d25f');
                    if (P.updateDashMotion && !e.dash && !st.fail) st.fail = 'dash motion';
                }
                if (e.motion) {
                    need(P, 'updateSprEffect', '8f43631b'); need(P, 'updateSprParameters', '2a495b9b'); need(Q, 'setNewParameters', '16bfed7c');
                    need(Q, 'motionX', '7f83fddb'); need(Q, 'motionY', '51919e8f'); need(Q, 'motionZX', '1163a2a2'); need(Q, 'motionZY', '4c71e4cf');
                    if (typeof Imported === 'object' && Imported.MOG_ChronoEngine && !st.fail) st.fail = 'Chrono Engine';
                }
            }
            console.log('[logic-fast] quiet character sprites ' + (st.fail ? 'off (' + st.fail + ')' :
                'on (omori=' + st.omori + ' liquid=' + st.liquid + ' eml=' + st.eml + ' gtp=' + st.gtp +
                (st.ext ? ' layers=' + Object.keys(st.ext).join() : '') + ')'));
            if (st.fail) return false;
            st.update = P.update;
            st.Q = Q;
            // Inline forms of isImageChanged (stock, with stock getters) and
            // of the leaf no-op check.
            st.iic = P.isImageChanged;
            st.tid = Q.tileId; st.cn = Q.characterName; st.ci = Q.characterIndex;
            st.gmTs = Game_Map.prototype.tilesetId;
            st.iicInline = !st.ext && hof(Q.tileId) === fnv('function(){returnthis._tileId;}') &&
                hof(Q.characterName) === fnv('function(){returnthis._characterName;}') &&
                hof(Q.characterIndex) === fnv('function(){returnthis._characterIndex;}') &&
                hof(st.gmTs) === fnv('function(){returnthis._tilesetId;}');
            st.li = window.__hrpgLeafNoopInfo || null;
            if (!st.ext) installQuietWakeHooks();   // sprites with plugin layers are skipped, never taken out
            return st;
        }
        var quietParkedMap = typeof WeakMap === 'function' ? new WeakMap() : null;
        var quietCharMap = typeof WeakMap === 'function' ? new WeakMap() : null;
        var quietWakeInstalled = false;
        function wakeQuietEntry(rec, which) {
            if (!rec) return;
            var tm = rec.tm, st = rec.st;
            if (which !== 'refl' && rec.sc) {
                var sp = rec.sc, arr = rec.scKind === 3 ? st.off : st.empty;
                rec.sc = null; rec.scKind = 0;
                var idx = arr.indexOf(sp);
                if (idx >= 0) {
                    arr[idx] = arr[arr.length - 1];
                    arr.pop();
                }
                if (sp.parent === null) tm.addChild(sp);
                parkStats.woke++;
            }
            if (which !== 'sc' && rec.refl) {
                var rf = rec.refl, rarr = st.refl;
                rec.refl = null;
                var ridx = rarr.indexOf(rf);
                if (ridx >= 0) {
                    rarr[ridx] = rarr[rarr.length - 1];
                    rarr.pop();
                }
                if (rf.parent === null) tm.addChild(rf);
                parkStats.woke++;
            }
        }
        function wakeAllQuiet(tm, st) {
            if (!st) return;
            var i, sp, rec;
            for (i = st.empty.length - 1; i >= 0; i--) {
                sp = st.empty[i];
                rec = sp._character ? quietCharMap.get(sp._character) : null;
                if (rec && rec.sc === sp) { rec.sc = null; rec.scKind = 0; }
                if (sp.parent === null) tm.addChild(sp);
                parkStats.woke++;
            }
            st.empty.length = 0;
            for (i = st.refl.length - 1; i >= 0; i--) {
                sp = st.refl[i];
                rec = sp._character ? quietCharMap.get(sp._character) : null;
                if (rec && rec.refl === sp) rec.refl = null;
                if (sp.parent === null) tm.addChild(sp);
                parkStats.woke++;
            }
            st.refl.length = 0;
            for (i = st.off.length - 1; i >= 0; i--) {
                sp = st.off[i];
                rec = sp._character ? quietCharMap.get(sp._character) : null;
                if (rec && rec.sc === sp) { rec.sc = null; rec.scKind = 0; }
                if (sp.parent === null) tm.addChild(sp);
                parkStats.offWoke++;
            }
            st.off.length = 0;
        }
        function installQuietWakeHooks() {
            if (quietWakeInstalled || !quietCharMap) return;
            quietWakeInstalled = true;
            var wrapList = function(proto, names, onlyOff) {
                if (!proto) return;
                for (var wi = 0; wi < names.length; wi++) {
                    var k = names[wi], orig = proto[k];
                    if (typeof orig !== 'function') continue;
                    (function(fn, key, offOnly) {
                        proto[key] = function() {
                            var r = fn.apply(this, arguments);
                            var rec = quietCharMap.get(this);
                            if (rec && rec.sc && (!offOnly || rec.scKind === 3)) wakeQuietEntry(rec, 'sc');
                            return r;
                        };
                    })(orig, k, onlyOff);
                }
            };
            // Value setters called redundantly every frame (e.g. Game_Follower
            // copying $gamePlayer's transparent/opacity/blendMode every tick)
            // only wake a parked sprite when the underlying value changed.
            var wrapIfChanged = function(proto, key, prop1, prop2, onlyOff) {
                if (!proto || typeof proto[key] !== 'function') return;
                var orig = proto[key];
                proto[key] = function() {
                    var rec = quietCharMap.get(this);
                    if (!rec || !rec.sc || (onlyOff && rec.scKind !== 3)) return orig.apply(this, arguments);
                    var v1 = this[prop1], v2 = prop2 ? this[prop2] : 0;
                    var r = orig.apply(this, arguments);
                    if (this[prop1] !== v1 || (prop2 && this[prop2] !== v2)) wakeQuietEntry(rec, 'sc');
                    return r;
                };
            };
            var CBq = typeof Game_CharacterBase === 'function' ? Game_CharacterBase.prototype : null;
            var GEq = typeof Game_Event === 'function' ? Game_Event.prototype : null;
            wrapIfChanged(CBq, 'setImage', '_characterName', '_characterIndex', false);
            wrapIfChanged(CBq, 'setTileImage', '_tileId', null, false);
            wrapIfChanged(CBq, 'setTransparent', '_transparent', null, false);
            wrapIfChanged(CBq, 'setOpacity', '_opacity', null, false);
            wrapIfChanged(CBq, 'setBlendMode', '_blendMode', null, false);
            wrapIfChanged(CBq, 'setPriorityType', '_priorityType', null, false);
            wrapIfChanged(CBq, 'setPosition', '_x', '_y', true);
            wrapIfChanged(CBq, 'locate', '_x', '_y', true);
            if (GEq && GEq.locate && CBq && GEq.locate !== CBq.locate) {
                wrapIfChanged(GEq, 'locate', '_x', '_y', true);
            }
            wrapList(CBq, ['requestAnimation', 'requestBalloon',
                'setBobble', 'setupInputIcon', 'setupShadow', 'setupEventcon', 'startEventcon',
                'createHorrorEffect', 'setHorrorEffectToValue'], false);
            wrapList(CBq, ['moveStraight', 'moveDiagonally', 'jump', 'copyPosition'], true);
            wrapList(GEq, ['setupPage', 'erase', 'start'], false);
        }
        // 1: Sprite_Character itself, 2: a YED_Tiled reflection, 0: other.
        var qkP1 = null, qkK1 = 0, qkP2 = null, qkK2 = 0;   // two-entry cache before the WeakMap
        function quietKind(proto) {
            if (proto === qkP1) return qkK1;
            if (proto === qkP2) return qkK2;
            var k = quietProto.get(proto);
            if (k !== undefined) { qkP2 = qkP1; qkK2 = qkK1; qkP1 = proto; qkK1 = k; return k; }
            k = 0;
            if (proto === Sprite_Character.prototype) k = 1;
            else if (Object.getPrototypeOf(proto) === Sprite_Character.prototype &&
                     proto.constructor && proto.constructor.name === 'Sprite_CharacterReflect' &&
                     hof(proto.update) === '2c1b7d39' && hof(proto.updateReflect) === 'f0caa5b3' &&
                     Object.keys(proto).every(function (m) { return m === 'constructor' || m === 'update' || m === 'updateReflect' || m === 'updatePosition' || m === 'initMembers'; })) k = 2;
            quietProto.set(proto, k);
            return k;
        }
        // Returns 0 = active, 1 = quiet empty/transparent SC, 2 = quiet hidden reflect, 3 = quiet far-offscreen SC.
        function quietCharKind(s) {
            if (quietState === null) quietState = quietSetup();
            if (!quietState || FLp.noQuietSkip) return 0;
            var q = quietState, c = s._character, Q = q.Q;
            // In the middle of the screen a moment ago: needs its update.
            if (q.ext && s.visible && (c._characterName !== '' || c._tileId !== 0) &&
                s.x > 0 && s.y > 0 && s.x < Graphics.width && s.y < Graphics.height) return 0;
            var kind = quietKind(Object.getPrototypeOf(s));
            if (kind === 0) return 0;
            if (kind === 1 ? s.update !== q.update : s.update !== Object.getPrototypeOf(s).update) return 0;
            if (c.animationId !== Q.animationId || c.balloonId !== Q.balloonId || c.bushDepth !== Q.bushDepth ||
                c.endAnimation !== Q.endAnimation || c.endBalloon !== Q.endBalloon) return 0;
            if (c._animationId > 0 || c._animationPlaying || c._balloonId > 0 || c._balloonPlaying ||
                c._bushDepth !== 0 || s._bushDepth !== 0 || s._upperBody || s._balloonSprite ||
                s.children.length !== 0 || !s._animationSprites || s._animationSprites.length !== 0) return 0;
            var offCand = false;
            if (kind === 1) {
                if ((c._characterName !== '' || c._tileId !== 0) && (s.visible || !c.isTransparent())) {
                    if (FLp.noOffQuiet) return 0;
                    offCand = true;
                }
            } else {
                if (s.visible || !c.reflections || c.reflections.length !== 0) return 0;
            }
            if (q.iicInline && s.isImageChanged === q.iic && c.tileId === q.tid && c.characterName === q.cn &&
                c.characterIndex === q.ci && $gameMap.tilesetId === q.gmTs) {
                if (s._tilesetId !== $gameMap._tilesetId || s._tileId !== c._tileId ||
                    s._characterName !== c._characterName || s._characterIndex !== c._characterIndex) return 0;
            } else if (s.isImageChanged()) return 0;
            if (s.updateFrame !== Sprite_Character.prototype.updateFrame) return 0;
            if (q.omori && (c._bobble || s.anchor.y !== 1 || c._inputIcon || s._inputIconSprite || c._shadow || s._shadowSprite)) return 0;
            if (q.liquid && (s._eventconSprite || c._eventIndex > 0 || c._eventconPlaying ||
                c.eventconId !== Q.eventconId || c.endEventcon !== Q.endEventcon)) return 0;
            if (q.eml && !(q.lazyLabel && s._hrpgNoMiniLabel)) {
                var lb = s._miniLabel;
                if (!lb || lb._text !== '' || lb.parent) return 0;
                if (q.gtp && (s._labelDelay === undefined || s._labelDelay > 0)) return 0;
            }
            var li = q.li;
            if (li !== null) {
                if (Sprite.prototype.update !== li.upd) return 0;
                if (li.ol) {
                    var hf = s._horrorFilters;
                    if (hf && (hf.noiseFilter || hf.glitchFilter || hf.tvFilter)) return 0;
                    if (s.synchronizeHorrorFiltersWithSource !== li.sync || s.updateHorrorEffects !== li.fx) return 0;
                    var hs = s._horrorFiltersSource;
                    if (hs) {
                        if (!li.syncKnown || hs !== c) return 0;
                        var hsf = hs._horrorFilters;
                        if (hsf && (hsf.noiseFilter || hsf.glitchFilter || hsf.tvFilter)) return 0;
                    }
                }
            } else if (!window.__hrpgSpriteUpdateLeafNoop(s)) return 0;
            if (q.ext && !layersQuiet(s, c, q.ext)) return 0;
            if (offCand) {
                if (offFrame !== Graphics.frameCount) offPrepare();
                if (!offOk || s.updatePosition !== offUpdPos) return 0;
                s.updatePosition();
                var fr = s._frame, fw = fr ? fr.width : 0, fh = fr ? fr.height : 0;
                var sx = s.x, sy = s.y;
                if (q.ext) fw = fh = (fw + fh) * Math.max(1, Math.abs(s.scale.x), Math.abs(s.scale.y));
                if (sx + fw > offMinX && sx - fw < offMaxX && sy + fh > offMinY && sy - fh < offMaxY) return 0;
                parkStats.offQuiet = (parkStats.offQuiet | 0) + 1;
                return 3;
            }
            if (q.ext) s.updatePosition();   // pop-ups and indicators of an event without a picture follow it
            return kind;
        }
        function quietCharSprite(s) { return quietCharKind(s) !== 0; }
        // Screen box for far-off-screen character sprites, once a frame: only
        // at zoom 1 with the stock sprite position and a stock tilemap
        // placement (the tilemap at 0,0 in a base sprite moved by shake).
        var offFrame = -1, offOk = false, offMinX = 0, offMaxX = 0, offMinY = 0, offMaxY = 0;
        var offUpdPos = typeof Sprite_Character === 'function' ? Sprite_Character.prototype.updatePosition : null;
        function offPrepare() {
            offFrame = Graphics.frameCount;
            offOk = false;
            if (typeof $gameScreen === 'undefined' || !$gameScreen || $gameScreen.zoomScale() !== 1) return;
            if (Sprite_Character.prototype.updatePosition !== offUpdPos) return;
            var sc = SceneManager._scene, ss = sc && sc._spriteset, tm = ss && ss._tilemap;
            if (!tm || tm.x !== 0 || tm.y !== 0 || tm.scale.x !== 1 || tm.scale.y !== 1 || tm.rotation !== 0) return;
            var bs = tm.parent;
            if (!bs || bs.scale.x !== 1 || bs.scale.y !== 1 || bs.rotation !== 0) return;
            var M = 160, ox = bs.x + (ss.x | 0), oy = bs.y + (ss.y | 0);
            if (ss.scale.x !== 1 || ss.scale.y !== 1 || ss.rotation !== 0) return;
            offMinX = -M - ox; offMaxX = Graphics.width + M - ox;
            offMinY = -M - oy; offMaxY = Graphics.height + M - oy;
            offOk = true;
        }
        // YED_Tiled (OMORI and other Tiled maps). The same work as the plugin,
        // with values that cannot change during one call worked out once:
        // which tileset a tile id is in, and each layer's priority and z
        // (the plugin parses them with parseInt for every tile). Loops use
        // indexes instead of the iterator protocol. All plugin methods on
        // the path are checked against their known sources first.
        var tiledProtos = typeof WeakSet === 'function' ? new WeakSet() : null;
        var tiledStats = { repaints: 0, on: false };
        window.__hrpgTiledStats = function() { return tiledStats; };
        function tiledPatch(tm) {
            tm.__hrpgTiledSeen = true;
            var P = Object.getPrototypeOf(tm);
            if (!tiledProtos || tiledProtos.has(P)) return;
            tiledProtos.add(P);
            if (!tm.constructor || tm.constructor.name !== 'TiledTilemap' || FLp.noTiledFast) return;
            var want = { _paintAllTiles: '26b0d996', _paintTiles: '4731138d', _paintTilesLayer: 'c4219709', _paintTile: '73d46653',
                _paintPriorityTile: '4c95fb9a', _paintObjectLayers: 'bcf081d6', _getTextureId: '63652b14', _getAnimTileId: '63822636',
                _getPriority: '8fbee29', _isPriorityTile: 'c301e288', _getZIndex: '97ebb719', _updateLayerPositions: 'e7a44b65' };
            for (var k in want) {
                if (hof(P[k]) !== want[k]) { console.log('[logic-fast] Tiled fast paint off (' + k + ' ' + hof(P[k]) + ' ' + srcLet(P[k]).slice(0, 120) + ')'); return; }
            }
            if (!SB || hof(SB.show) !== fnv('function(){this._hiding=false;this.updateVisibility();}') ||
                hof(SB.hide) !== fnv('function(){this._hiding=true;this.updateVisibility();}')) {
                console.log('[logic-fast] Tiled fast paint off (show/hide)');
                return;
            }
            var M = {};
            for (var k2 in want) M[k2] = P[k2];
            function stockPath(t) {
                for (var k3 in M) if (t[k3] !== M[k3]) return true;
                return false;
            }
            var tiledPlans = new WeakMap();
            var priActiveMap = new WeakMap();
            function compactDetached(tm) {
                var ch = tm.children, w = 0, n = ch.length;
                for (var i = 0; i < n; i++) {
                    var c = ch[i];
                    if (c && c.parent === tm) ch[w++] = c;
                }
                if (w !== n) {
                    ch.length = w;
                    tm._boundsID++;
                }
            }
            function reattachPriority(tm) {
                var pts = tm._priorityTiles;
                if (!pts) return;
                for (var i = 0; i < pts.length; i++) {
                    var sp = pts[i];
                    if (sp && sp.parent === null) tm.addChild(sp);
                }
            }
            function parkUnusedPriority(tm, activeCount) {
                var pts = tm._priorityTiles;
                if (!pts) return;
                var detached = false;
                var canPark = !FLp.noTiledPriPark;
                for (var k = activeCount; k < pts.length; k++) {
                    var psp = pts[k];
                    psp.hide();
                    psp.layerId = -1;
                    if (canPark && psp.parent === tm && (!psp._events || !psp._events.removed)) {
                        psp.parent = null;
                        if (psp.transform) psp.transform._parentID = -1;
                        detached = true;
                    }
                }
                tm._priorityTilesCount = pts.length;
                priActiveMap.set(tm, activeCount);
                if (detached) compactDetached(tm);
            }
            // What decides which cells a repaint draws: screen position and
            // size, wrap, the map, layer list, each layer's visibility and
            // data, and each object layer's objects.
            function planKey(t, sx, sy, cols, rows, td, Ld, Ts, layers) {
                var k = sx + ',' + sy + ',' + cols + ',' + rows + ',' + (t.horizontalWrap ? 1 : 0) + (t.verticalWrap ? 1 : 0) + ',' +
                    t._mapWidth + ',' + t._mapHeight + ',' + t._tileWidth + ',' + t._tileHeight + ',' + layers.length + ',' + Ld.length + ',' + Ts.length;
                var ids = planIds.get(t);
                if (!ids || ids.td !== td || ids.Ld !== Ld || ids.Ts !== Ts || ids.layers !== layers) {
                    ids = { td: td, Ld: Ld, Ts: Ts, layers: layers, n: ++planSeq };
                    planIds.set(t, ids);
                }
                k += '#' + ids.n;
                for (var i = 0; i < layers.length; i++) k += '|' + layers[i].layerId;
                for (var j = 0; j < Ld.length; j++) {
                    var l = Ld[j];
                    k += l.visible ? 'v' : 'h';
                    k += l.type === 'tilelayer' ? 't' : (l.type === 'objectgroup' ? 'o' : 'x');
                    var d = l.type === 'tilelayer' ? l.data : l.objects;
                    var dn = d ? (planIds.get(d) || 0) : -1;
                    if (d && !dn) { dn = ++planSeq; planIds.set(d, dn); }
                    k += dn;
                    if (l.type === 'objectgroup' && d) {
                        for (var o = 0; o < d.length; o++) k += (d[o].visible ? '1' : '0') + (d[o].gid ? '' : 'g');
                        k += d.length;
                    }
                }
                return k;
            }
            var planIds = new WeakMap(), planSeq = 0;
            function buildPlan(self, startX, startY, tileCols, tileRows, td, Ld, Ts, layers, texId, isPri) {
                var rec = [], objs = [], mapW = self._mapWidth, mapH = self._mapHeight, tw = self._tileWidth, th = self._tileHeight;
                for (var li = 0; li < layers.length; li++) {
                    var lid = layers[li].layerId, layerData = Ld[lid];
                    if (!layerData.visible) continue;
                    if (layerData.type != "tilelayer") continue;
                    var data = layerData.data, pri = isPri(lid);
                    for (var y = 0; y < tileRows; y++) {
                        for (var x = 0; x < tileCols; x++) {
                            var mx = x + startX, my = y + startY;
                            if (self.horizontalWrap) mx = mx.mod(mapW);
                            if (self.verticalWrap) my = my.mod(mapH);
                            var tileId = data[mx + my * mapW];
                            if (!tileId) continue;
                            if (mx < 0 || mx >= mapW || my < 0 || my >= mapH) continue;
                            var textureId = texId(tileId);
                            rec.push(li, textureId, tileId - Ts[textureId].firstgid, x * tw, y * th, lid, pri ? 1 : 0, tileId);
                        }
                    }
                }
                for (var id = 0; id < Ld.length; id++) {
                    var od = Ld[id];
                    if (od.type != "objectgroup") continue;
                    var objects = od.objects || [];
                    for (var oi = 0; oi < objects.length; oi++) {
                        var obj = objects[oi];
                        if (!obj.gid) continue;
                        if (!obj.visible) continue;
                        objs.push(id, obj);
                    }
                }
                return { rec: rec, n: rec.length, objs: objs };
            }
            function samePlan(a, b) {
                if (a.n !== b.n || a.objs.length !== b.objs.length) return false;
                for (var i = 0; i < a.n; i++) if (a.rec[i] !== b.rec[i]) return false;
                for (var j = 0; j < a.objs.length; j++) if (a.objs[j] !== b.objs[j]) return false;
                return true;
            }
            P._paintAllTiles = function(startX, startY) {
                if (FLp.noTiledFast || stockPath(this)) {
                    reattachPriority(this);
                    return M._paintAllTiles.call(this, startX, startY);
                }
                tiledStats.repaints++;
                var self = this, td = self.tiledData, Ld = td.layers, Ts = td.tilesets;
                var tw = self._tileWidth, th = self._tileHeight;
                var texOf = Object.create(null), priOf = [], zOf = [], isPriOf = [];
                function texId(tileId) {
                    var v = texOf[tileId];
                    if (v === undefined) v = texOf[tileId] = self._getTextureId(tileId);
                    return v;
                }
                function pri(layerId) {
                    var v = priOf[layerId];
                    if (v === undefined) v = priOf[layerId] = self._getPriority(layerId);
                    return v;
                }
                function zi(layerId) {
                    var v = zOf[layerId];
                    if (v === undefined) v = zOf[layerId] = self._getZIndex(layerId);
                    return v;
                }
                function isPri(layerId) {
                    var v = isPriOf[layerId];
                    if (v === undefined) v = isPriOf[layerId] = self._isPriorityTile(layerId);
                    return v;
                }
                var ox, oy;
                if (self.roundPixels) { ox = Math.floor(self.origin.x); oy = Math.floor(self.origin.y); }
                else { ox = self.origin.x; oy = self.origin.y; }
                function paintPriority(layerId, textureId, tileId, dx, dy) {
                    var tileset = Ts[textureId];
                    var w = tileset.tilewidth, h = tileset.tileheight, tileCols = tileset.columns;
                    var rId = self._getAnimTileId(textureId, tileId - tileset.firstgid);
                    var ux = rId % tileCols * w, uy = Math.floor(rId / tileCols) * h;
                    var sprite = self._priorityTiles[self._priorityTilesCount];
                    var layerData = Ld[layerId];
                    var offsetX = layerData ? layerData.offsetx || 0 : 0;
                    var offsetY = layerData ? layerData.offsety || 0 : 0;
                    if (self._priorityTilesCount >= self._priorityTiles.length) return;
                    sprite.layerId = layerId;
                    sprite.anchor.x = 0.5;
                    sprite.anchor.y = 1.0;
                    sprite.origX = dx;
                    sprite.origY = dy;
                    sprite.x = sprite.origX + startX * tw - ox + offsetX + w / 2;
                    sprite.y = sprite.origY + startY * th - oy + offsetY + h;
                    sprite.bitmap = self.bitmaps[textureId];
                    sprite.setFrame(ux, uy, w, h);
                    sprite.priority = pri(layerId);
                    sprite.z = sprite.zIndex = zi(layerId);
                    sprite.show();
                    if (sprite.parent !== self) self.addChild(sprite);
                    self._priorityTilesCount += 1;
                }
                self._priorityTilesCount = 0;
                var layers = self._layers;
                var mapW = self._mapWidth, mapH = self._mapHeight;
                var tileCols = Math.ceil(self._width / tw) + 1;
                var tileRows = Math.ceil(self._height / th) + 1;
                // Plan: the non-empty cells of this screen, in paint order. A
                // repaint for the same screen (animated tiles) replays it
                // instead of scanning every cell of every layer. Every 8th
                // replay builds the plan again and compares.
                if (!FLp.noTiledPlan) {
                    var key = planKey(self, startX, startY, tileCols, tileRows, td, Ld, Ts, layers);
                    var plan = tiledPlans.get(self);
                    var fresh = !plan || plan.key !== key;
                    if (!fresh && (++plan.uses & 63) === 0) {
                        var check = buildPlan(self, startX, startY, tileCols, tileRows, td, Ld, Ts, layers, texId, isPri);
                        if (!samePlan(check, plan)) {
                            FLp.noTiledPlan = true;
                            console.log('[logic-fast] Tiled paint plan off: screen changed without a key change');
                        }
                    }
                    if (!FLp.noTiledPlan) {
                        var rec, n, cl, ri, pid;
                        if (fresh) {
                            plan = buildPlan(self, startX, startY, tileCols, tileRows, td, Ld, Ts, layers, texId, isPri);
                            plan.key = key; plan.uses = 0; plan.painted = false;
                            tiledPlans.set(self, plan);
                            tiledStats.planBuilds = (tiledStats.planBuilds | 0) + 1;
                        } else {
                            tiledStats.planReplays = (tiledStats.planReplays | 0) + 1;
                            // Incremental animation-only update: when the same
                            // screen repaints because an animation frame ticked,
                            // static tile layers are unchanged. Only patch the
                            // few animated tiles in place and skip rebuilding
                            // unchanged static layers.
                            if (plan.painted && !FLp.noTiledAnimInc && plan.layerGens && plan.layerGens.length === layers.length) {
                                var incOk = true;
                                for (cl = 0; cl < layers.length; cl++) {
                                    var rlChk = layers[cl].children[0];
                                    if (!rlChk || (rlChk.__hrpgTileGen | 0) !== plan.layerGens[cl] ||
                                        rlChk.pointsBuf.length !== plan.layerLens[cl]) {
                                        incOk = false;
                                        break;
                                    }
                                }
                                if (incOk && self._priorityTiles.length >= plan.priCount) {
                                    var ae = plan.animRects;
                                    for (var ai = 0; ai < ae.length; ai += 7) {
                                        var aLi = ae[ai], aOff = ae[ai + 1], aTex = ae[ai + 2], aLoc = ae[ai + 3];
                                        var aW = ae[ai + 4], aH = ae[ai + 5], aCols = ae[ai + 6];
                                        var aRid = self._getAnimTileId(aTex, aLoc);
                                        var aUx = (aRid % aCols) * aW, aUy = Math.floor(aRid / aCols) * aH;
                                        var aRl = layers[aLi].children[0], aPb = aRl.pointsBuf;
                                        if (aPb[aOff] !== aUx || aPb[aOff + 1] !== aUy) {
                                            aPb[aOff] = aUx;
                                            aPb[aOff + 1] = aUy;
                                            var aC = aRl.__hrpgTileCache;
                                            if (aC && aC.pb === aPb && aC.quads && aOff + 1 < aC.quads.length) {
                                                aC.quads[aOff] = aUx;
                                                aC.quads[aOff + 1] = aUy;
                                            } else {
                                                aRl.__hrpgTileGen = ((aRl.__hrpgTileGen | 0) + 1) | 0;
                                                plan.layerGens[aLi] = aRl.__hrpgTileGen | 0;
                                            }
                                        }
                                    }
                                    var ap = plan.animPri;
                                    for (var pi2 = 0; pi2 < ap.length; pi2 += 6) {
                                        var pSp = self._priorityTiles[ap[pi2]];
                                        var pTex2 = ap[pi2 + 1], pLoc2 = ap[pi2 + 2];
                                        var pW2 = ap[pi2 + 3], pH2 = ap[pi2 + 4], pCols2 = ap[pi2 + 5];
                                        var pRid2 = self._getAnimTileId(pTex2, pLoc2);
                                        pSp.setFrame((pRid2 % pCols2) * pW2, Math.floor(pRid2 / pCols2) * pH2, pW2, pH2);
                                    }
                                    self._priorityTilesCount = plan.priCount;
                                    tiledStats.animInc = (tiledStats.animInc | 0) + 1;
                                    return;
                                }
                            }
                        }
                        rec = plan.rec; n = plan.n;
                        var animRects = [], animPri = [];
                        for (cl = 0; cl < layers.length; cl++) layers[cl].clear();
                        for (ri = 0; ri < n; ri += 8) {
                            var pTex = rec[ri + 1], pLocal = rec[ri + 2], pDx = rec[ri + 3], pDy = rec[ri + 4];
                            var pSet = Ts[pTex], pw = pSet.tilewidth, ph = pSet.tileheight, ptc = pSet.columns;
                            var pTiles = pSet.tiles;
                            var isAnim = !!(pTiles && pTiles[pLocal] && pTiles[pLocal].animation);
                            if (rec[ri + 6]) {
                                var pIdx = self._priorityTilesCount;
                                paintPriority(rec[ri + 5], pTex, rec[ri + 7], pDx, pDy);
                                if (isAnim && pIdx < self._priorityTilesCount) {
                                    animPri.push(pIdx, pTex, pLocal, pw, ph, ptc);
                                }
                                continue;
                            }
                            var rl = layers[rec[ri]].children[0];
                            var offBefore = rl.pointsBuf.length;
                            var pRid = self._getAnimTileId(pTex, pLocal);
                            rl.addRect(pTex, pRid % ptc * pw, Math.floor(pRid / ptc) * ph, pDx, pDy, pw, ph);
                            if (isAnim && rl.pointsBuf.length === offBefore + 9) {
                                animRects.push(rec[ri], offBefore, pTex, pLocal, pw, ph, ptc);
                            }
                        }
                        for (pid = 0; pid < plan.objs.length; pid += 2) {
                            var pob = plan.objs[pid + 1], pgid = pob.gid;
                            var oTex = texId(pgid), oSet = Ts[oTex], oLoc = pgid - oSet.firstgid;
                            var oTiles = oSet.tiles, oAnim = !!(oTiles && oTiles[oLoc] && oTiles[oLoc].animation);
                            var oIdx = self._priorityTilesCount;
                            paintPriority(plan.objs[pid], oTex, pgid, pob.x - startX * tw, pob.y - startY * th - pob.height);
                            if (oAnim && oIdx < self._priorityTilesCount) {
                                animPri.push(oIdx, oTex, oLoc, oSet.tilewidth, oSet.tileheight, oSet.columns);
                            }
                        }
                        var activePriCount = self._priorityTilesCount;
                        parkUnusedPriority(self, activePriCount);
                        plan.animRects = animRects;
                        plan.animPri = animPri;
                        plan.priCount = activePriCount;
                        var lGens = new Array(layers.length), lLens = new Array(layers.length);
                        for (cl = 0; cl < layers.length; cl++) {
                            var rlEnd = layers[cl].children[0];
                            lGens[cl] = rlEnd ? (rlEnd.__hrpgTileGen | 0) : 0;
                            lLens[cl] = rlEnd ? rlEnd.pointsBuf.length : 0;
                        }
                        plan.layerGens = lGens;
                        plan.layerLens = lLens;
                        plan.painted = true;
                        return;
                    }
                }
                for (var li = 0; li < layers.length; li++) {
                    var layer = layers[li];
                    layer.clear();
                    var lid = layer.layerId, layerData = Ld[lid];
                    if (!layerData.visible) continue;
                    if (layerData.type != "tilelayer") continue;
                    for (var y = 0; y < tileRows; y++) {
                        for (var x = 0; x < tileCols; x++) {
                            var mx = x + startX, my = y + startY;
                            if (self.horizontalWrap) mx = mx.mod(mapW);
                            if (self.verticalWrap) my = my.mod(mapH);
                            var tileId = Ld[lid].data[mx + my * mapW];
                            var rectLayer = layer.children[0];
                            if (!tileId) continue;
                            if (mx < 0 || mx >= mapW || my < 0 || my >= mapH) continue;
                            var textureId = texId(tileId);
                            var tileset = Ts[textureId];
                            var dx = x * tw, dy = y * th;
                            var w = tileset.tilewidth, h = tileset.tileheight, tc = tileset.columns;
                            var rId = self._getAnimTileId(textureId, tileId - tileset.firstgid);
                            var ux = rId % tc * w, uy = Math.floor(rId / tc) * h;
                            if (isPri(lid)) { paintPriority(lid, textureId, tileId, dx, dy); continue; }
                            rectLayer.addRect(textureId, ux, uy, dx, dy, w, h);
                        }
                    }
                }
                for (var id = 0; id < Ld.length; id++) {
                    var od = Ld[id];
                    if (od.type != "objectgroup") continue;
                    var objects = od.objects || [];
                    for (var oi = 0; oi < objects.length; oi++) {
                        var obj = objects[oi];
                        if (!obj.gid) continue;
                        if (!obj.visible) continue;
                        var otid = obj.gid;
                        paintPriority(id, texId(otid), otid, obj.x - startX * tw, obj.y - startY * th - obj.height);
                    }
                }
                parkUnusedPriority(self, self._priorityTilesCount);
            };
            // Positions only change what is drawn for sprites that are shown;
            // a pool sprite hidden with hide() is shown again only by a
            // repaint, which sets its position itself.
            P._updateLayerPositions = function(startX, startY) {
                if (FLp.noTiledFast || stockPath(this)) {
                    reattachPriority(this);
                    return M._updateLayerPositions.call(this, startX, startY);
                }
                var ox, oy;
                if (this.roundPixels) { ox = Math.floor(this.origin.x); oy = Math.floor(this.origin.y); }
                else { ox = this.origin.x; oy = this.origin.y; }
                var Ld = this.tiledData.layers, tw = this._tileWidth, th = this._tileHeight;
                var layers = this._layers;
                for (var i = 0; i < layers.length; i++) {
                    var layer = layers[i], layerData = Ld[layer.layerId];
                    var offsetX = layerData.offsetx || 0, offsetY = layerData.offsety || 0;
                    layer.position.x = startX * tw - ox + offsetX;
                    layer.position.y = startY * th - oy + offsetY;
                }
                var pts = this._priorityTiles;
                var act = priActiveMap.get(this);
                var jEnd = (act !== undefined && act <= pts.length &&
                    (act === pts.length || (pts[act]._hiding === true && pts[act].visible === false && pts[act].layerId === -1)))
                    ? act : pts.length;
                for (var j = 0; j < jEnd; j++) {
                    var sprite = pts[j];
                    if (sprite._hiding === true && sprite.visible === false && sprite.layerId === -1) continue;
                    var ld = Ld[sprite.layerId];
                    var ox2 = ld ? ld.offsetx || 0 : 0, oy2 = ld ? ld.offsety || 0 : 0;
                    sprite.x = sprite.origX + startX * tw - ox + ox2 + sprite.width / 2;
                    sprite.y = sprite.origY + startY * th - oy + oy2 + sprite.height;
                }
            };
            M._paintAllTilesFast = P._paintAllTiles;
            M._updateLayerPositionsFast = P._updateLayerPositions;
            // stockPath compares the instance's methods with the originals;
            // the two replaced ones are compared with their fast versions.
            M._paintAllTiles0 = M._paintAllTiles; M._updateLayerPositions0 = M._updateLayerPositions;
            // The fast versions do the work of these methods inline, so an
            // instance that replaces one of them keeps the plugin's code.
            stockPath = function(t) {
                for (var k5 in want) {
                    if (k5 === '_paintAllTiles' || k5 === '_updateLayerPositions') continue;
                    if (t[k5] !== M[k5]) return true;
                }
                return false;
            };
            tiledStats.on = true;
            console.log('[logic-fast] Tiled fast paint on');
        }
        function updateTilemapChildren(tm) {
            if (tm.__hrpgTiledSeen !== true) tiledPatch(tm);
            var ch = tm.children, n = ch.length;
            if (!canParkEmpty || FLp.skipScUpdate || FLp.noPark || Sprite_Character.prototype.update !== scUpdRef) {
                var st0 = parkedMap ? parkedMap.get(tm) : null;
                if (st0) {
                    while (st0.empty.length) tm.addChild(st0.empty.pop());
                    while (st0.off.length) tm.addChild(st0.off.pop());
                    ch = tm.children; n = ch.length;
                }
                var prof = FLp.tmProfile ? (window.__hrpgTmProfile || (window.__hrpgTmProfile = {})) : null;
                if (prof) {
                    // Profiling only: time the skip checks and updates per class.
                    var pl0 = performance.now();
                    for (var ip = 0; ip < n; ip++) {
                        var cp = ch[ip];
                        if (!cp || !cp.update) continue;
                        var kp = (cp.constructor && cp.constructor.name) + (cp.visible ? '' : '(hidden)');
                        var pa0 = performance.now();
                        var idleP = idleBaseSprite(cp);
                        var pa1 = performance.now();
                        var e1 = prof['idlecheck ' + kp] || (prof['idlecheck ' + kp] = [0, 0]); e1[0] += pa1 - pa0; e1[1]++;
                        if (idleP) { parkStats.idleSkip = (parkStats.idleSkip | 0) + 1; continue; }
                        var quietP = !!(cp._character && quietCharSprite(cp));
                        var pa2 = performance.now();
                        var e2 = prof['quietcheck ' + kp] || (prof['quietcheck ' + kp] = [0, 0]); e2[0] += pa2 - pa1; e2[1]++;
                        if (quietP) { parkStats.quietSkip = (parkStats.quietSkip | 0) + 1; continue; }
                        cp.update();
                        var e3 = prof['update ' + kp] || (prof['update ' + kp] = [0, 0]); e3[0] += performance.now() - pa2; e3[1]++;
                    }
                    var e4 = prof['loop total'] || (prof['loop total'] = [0, 0]); e4[0] += performance.now() - pl0; e4[1]++;
                    return;
                }
                var qst = quietParkedMap ? quietParkedMap.get(tm) : null;
                var gmQ = typeof $gameMap !== 'undefined' ? $gameMap : null;
                var dmQ = typeof $dataMap !== 'undefined' ? $dataMap : null;
                var gtQ = typeof $gameTemp !== 'undefined' ? $gameTemp : null;
                var canQuietPark = quietParkedMap && !FLp.noQuietPark && !FLp.noQuietSkip && !FLp.skipScUpdate && !prof;
                if (canQuietPark && quietState === null) quietState = quietSetup();
                var qOk = canQuietPark && !!quietState && !quietState.ext &&
                    Sprite_Character.prototype.update === quietState.update &&
                    (!quietState.li || Sprite.prototype.update === quietState.li.upd);
                if (qst) {
                    var hasAnimQ0 = gtQ && gtQ._animationQueue && gtQ._animationQueue.length > 0;
                    if (!qOk || !gmQ || gmQ._tilesetId !== qst.lastTs || hasAnimQ0) {
                        wakeAllQuiet(tm, qst);
                        if (gmQ) qst.lastTs = gmQ._tilesetId;
                    } else {
                        if (qst.refl.length > 0 && gmQ._reflection && gmQ._reflection.length > 0) {
                            for (var qri = qst.refl.length - 1; qri >= 0; qri--) {
                                var qrf = qst.refl[qri], qrch = qrf._character;
                                if (!qrch || (qrch.reflections && qrch.reflections.length > 0) || qrf.visible) {
                                    var qrec = qrch ? quietCharMap.get(qrch) : null;
                                    if (qrec && qrec.refl === qrf) qrec.refl = null;
                                    qst.refl[qri] = qst.refl[qst.refl.length - 1];
                                    qst.refl.pop();
                                    if (qrf.parent === null) tm.addChild(qrf);
                                    parkStats.woke++;
                                }
                            }
                        }
                        if (qst.off.length > 0) {
                            if (offFrame !== Graphics.frameCount) offPrepare();
                            if (!offOk) {
                                for (var qoi0 = qst.off.length - 1; qoi0 >= 0; qoi0--) {
                                    var qsp0 = qst.off[qoi0], qch0 = qsp0._character;
                                    var qrec0 = qch0 ? quietCharMap.get(qch0) : null;
                                    if (qrec0 && qrec0.sc === qsp0) { qrec0.sc = null; qrec0.scKind = 0; }
                                    if (qsp0.parent === null) tm.addChild(qsp0);
                                    parkStats.offWoke++;
                                }
                                qst.off.length = 0;
                            } else if (gmQ._displayX !== qst.lastDx || gmQ._displayY !== qst.lastDy ||
                                       offMinX !== qst.lastMinX || offMinY !== qst.lastMinY) {
                                qst.lastDx = gmQ._displayX; qst.lastDy = gmQ._displayY;
                                qst.lastMinX = offMinX; qst.lastMinY = offMinY;
                                var twQ = gmQ.tileWidth(), thQ = gmQ.tileHeight();
                                var dxQ = gmQ._displayX, dyQ = gmQ._displayY;
                                var loopHQ = gmQ.isLoopHorizontal(), loopVQ = gmQ.isLoopVertical();
                                for (var qoi = qst.off.length - 1; qoi >= 0; qoi--) {
                                    var qsp = qst.off[qoi], qch = qsp._character;
                                    if (!qch) {
                                        qst.off[qoi] = qst.off[qst.off.length - 1];
                                        qst.off.pop();
                                        if (qsp.parent === null) tm.addChild(qsp);
                                        parkStats.offWoke++;
                                        continue;
                                    }
                                    var axQ = loopHQ ? gmQ.adjustX(qch._realX) : (qch._realX - dxQ);
                                    var ayQ = loopVQ ? gmQ.adjustY(qch._realY) : (qch._realY - dyQ);
                                    var pxQ = axQ * twQ + twQ * 0.5 + (qch._spriteOffsetX || 0);
                                    var pyQ = ayQ * thQ + thQ + (qch._spriteOffsetY || 0);
                                    var padXQ = qsp._hrpgParkPadX || 160;
                                    var padYQ = qsp._hrpgParkPadY || 160;
                                    if (pxQ + padXQ > offMinX && pxQ - padXQ < offMaxX &&
                                        pyQ + padYQ > offMinY && pyQ - padYQ < offMaxY) {
                                        var qrec1 = quietCharMap.get(qch);
                                        if (qrec1 && qrec1.sc === qsp) { qrec1.sc = null; qrec1.scKind = 0; }
                                        qst.off[qoi] = qst.off[qst.off.length - 1];
                                        qst.off.pop();
                                        if (qsp.parent === null) tm.addChild(qsp);
                                        parkStats.offWoke++;
                                    }
                                }
                            }
                        }
                    }
                    ch = tm.children; n = ch.length;
                }
                var detachedQ = false;
                for (var i0 = 0; i0 < n; i0++) {
                    var c0 = ch[i0];
                    if (c0 && c0.update) {
                        if (idleBaseSprite(c0)) { parkStats.idleSkip = (parkStats.idleSkip | 0) + 1; continue; }
                        if (c0._character) {
                            var qk = quietCharKind(c0);
                            if (qk !== 0) {
                                parkStats.quietSkip = (parkStats.quietSkip | 0) + 1;
                                if (qOk && gmQ && (!c0._events || !c0._events.removed)) {
                                    var qchP = c0._character;
                                    var parkOk = qk !== 3 || (offOk && qchP.constructor === Game_Event && !(qchP._jumpCount > 0));
                                    if (parkOk) {
                                        if (!qst) {
                                            qst = { empty: [], refl: [], off: [], lastTs: gmQ._tilesetId,
                                                    lastDx: gmQ._displayX, lastDy: gmQ._displayY, lastMinX: offMinX, lastMinY: offMinY };
                                            quietParkedMap.set(tm, qst);
                                        }
                                        var recP = quietCharMap.get(qchP);
                                        if (!recP || recP.tm !== tm) {
                                            recP = { tm: tm, st: qst, sc: null, scKind: 0, refl: null };
                                            quietCharMap.set(qchP, recP);
                                        }
                                        if (qk === 2 && !recP.refl) {
                                            recP.refl = c0;
                                            qst.refl.push(c0);
                                            c0.parent = null;
                                            if (c0.transform) c0.transform._parentID = -1;
                                            detachedQ = true;
                                            parkStats.parked++;
                                        } else if (qk !== 2 && !recP.sc) {
                                            recP.sc = c0;
                                            recP.scKind = qk;
                                            if (qk === 3) {
                                                var frP = c0._frame;
                                                var fwP = frP ? Math.min(frP.width || 0, 2048) : 0;
                                                var fhP = frP ? Math.min(frP.height || 0, 2048) : 0;
                                                c0._hrpgParkPadX = Math.max(160, fwP + 64);
                                                c0._hrpgParkPadY = Math.max(160, fhP + 64);
                                                if (qst.off.length === 0) {
                                                    qst.lastDx = gmQ._displayX; qst.lastDy = gmQ._displayY;
                                                    qst.lastMinX = offMinX; qst.lastMinY = offMinY;
                                                }
                                                qst.off.push(c0);
                                                parkStats.offParked++;
                                            } else {
                                                qst.empty.push(c0);
                                                parkStats.parked++;
                                            }
                                            c0.parent = null;
                                            if (c0.transform) c0.transform._parentID = -1;
                                            detachedQ = true;
                                        }
                                    }
                                }
                                continue;
                            }
                        }
                        if (prof) {
                            var pt = performance.now();
                            c0.update();
                            var pk = (c0.constructor && c0.constructor.name) + (c0.visible ? '' : '(hidden)');
                            var pa = prof[pk] || (prof[pk] = [0, 0]);
                            pa[0] += performance.now() - pt; pa[1]++;
                            continue;
                        }
                        c0.update();
                    }
                }
                if (detachedQ) {
                    var wq = 0, nq = ch.length;
                    for (var iq = 0; iq < nq; iq++) {
                        var cq = ch[iq];
                        if (cq && cq.parent === tm) ch[wq++] = cq;
                    }
                    if (wq !== nq) {
                        ch.length = wq;
                        tm._boundsID++;
                    }
                }
                return;
            }
            var st = parkedMap.get(tm);
            if (!st) { st = { empty: [], off: [] }; parkedMap.set(tm, st); }
            var parked = st.empty, off = st.off;
            var gm = typeof $gameMap !== 'undefined' ? $gameMap : null;
            var gs = typeof $gameScreen !== 'undefined' ? $gameScreen : null;
            var dm = typeof $dataMap !== 'undefined' ? $dataMap : null;
            var gt = typeof $gameTemp !== 'undefined' ? $gameTemp : null;
            var hasAnimQ = gt && gt._animationQueue && gt._animationQueue.length > 0;
            var offOk = canParkOff && gm && dm && (dm.scrollType | 0) === 0 &&
                (!gs || gs._zoomScale >= 1);
            var minTx = 0, maxTx = 0, minTy = 0, maxTy = 0;
            if (offOk) {
                var tw = gm.tileWidth(), th = gm.tileHeight();
                var dx = gm._displayX, dy = gm._displayY;
                var mTx = 320 / tw, mTy = 320 / th;
                minTx = dx - mTx;
                maxTx = dx + (Graphics.width + 320) / tw;
                minTy = dy - mTy;
                maxTy = dy + (Graphics.height + 320) / th;
            }
            for (var p = parked.length - 1; p >= 0; p--) {
                var sp = parked[p], chr = sp._character;
                if (!chr || chr._characterName || chr._tileId || chr._animationId > 0 || chr._balloonId > 0 ||
                    chr._animationPlaying || chr._balloonPlaying || sp.children.length !== 0 || sp._mask || hasAnimQ) {
                    parked[p] = parked[parked.length - 1];
                    parked.pop();
                    tm.addChild(sp);
                    parkStats.woke++;
                }
            }
            if (off.length) {
                if (!offOk || hasAnimQ) {
                    for (var q0 = off.length - 1; q0 >= 0; q0--) {
                        tm.addChild(off[q0]);
                        parkStats.offWoke++;
                    }
                    off.length = 0;
                } else {
                    for (var q = off.length - 1; q >= 0; q--) {
                        var osp = off[q], ochr = osp._character;
                        if (!ochr ||
                            (ochr._realX >= minTx && ochr._realX <= maxTx && ochr._realY >= minTy && ochr._realY <= maxTy) ||
                            ochr._animationId > 0 || ochr._balloonId > 0 ||
                            ochr._animationPlaying || ochr._balloonPlaying ||
                            ochr._jumpCount > 0 || osp.children.length !== 0 || osp._mask) {
                            off[q] = off[off.length - 1];
                            off.pop();
                            tm.addChild(osp);
                            parkStats.offWoke++;
                        }
                    }
                }
            }
            ch = tm.children; n = ch.length;
            var toParkEmpty = null, toParkOff = null;
            for (var i = 0; i < n; i++) {
                var child = ch[i];
                if (!child) continue;
                if (child.update) child.update();
                if (child.constructor === Sprite_Character && child.update === scUpdRef &&
                    child.children.length === 0 && !child._mask && !child._upperBody && !child._balloonSprite &&
                    (!child._animationSprites || child._animationSprites.length === 0)) {
                    var cch = child._character;
                    if (!cch || cch._animationId > 0 || cch._balloonId > 0 ||
                        cch._animationPlaying || cch._balloonPlaying || hasAnimQ) continue;
                    var cbm = child._bitmap;
                    if (!child._tileId && !child._characterName && !cch._tileId && !cch._characterName &&
                        (!cbm || (cbm.width <= 1 && cbm.height <= 1 && cbm._url === ''))) {
                        if (!toParkEmpty) toParkEmpty = [];
                        toParkEmpty.push(child);
                    } else if (offOk && cch.constructor === Game_Event && !(cch._jumpCount > 0) &&
                        cbm !== null && child._characterName === cch._characterName && child._tileId === cch._tileId &&
                        (!child._frame || (child._frame.width <= 224 && child._frame.height <= 224)) &&
                        (cch._realX < minTx || cch._realX > maxTx || cch._realY < minTy || cch._realY > maxTy)) {
                        if (!toParkOff) toParkOff = [];
                        toParkOff.push(child);
                    }
                }
            }
            if (toParkEmpty) {
                for (var k = 0; k < toParkEmpty.length; k++) {
                    var pk = toParkEmpty[k];
                    tm.removeChild(pk);
                    parked.push(pk);
                    parkStats.parked++;
                }
            }
            if (toParkOff) {
                for (var k2 = 0; k2 < toParkOff.length; k2++) {
                    var pk2 = toParkOff[k2];
                    tm.removeChild(pk2);
                    off.push(pk2);
                    parkStats.offParked++;
                }
            }
        }
        // GTP_CoreUpdates (OMORI) replaces the forEach with an index loop over
        // the same children and bitmaps: the same work.
        var gtpTmUpdate = "function(){this.animationCount++;this.animationFrame=Math.floor(this.animationCount/30);varlength=this.children.length;for(vari=0;i<length;++i){varchild=this.children[i];if(!child){continue;}if(child&&child.update)child.update();}varlength=this.bitmaps.length;for(vari=0;i<length;++i){if(this.bitmaps[i])this.bitmaps[i].touch();}}";
        if (srcLet(Tilemap.prototype.update) === stockTmUpdate || srcLet(Tilemap.prototype.update) === gtpTmUpdate) {
            Tilemap.prototype.update = function() {
                this.animationCount++;
                this.animationFrame = Math.floor(this.animationCount / 30);
                updateTilemapChildren(this);
                var bms = this.bitmaps;
                for (var j = 0; j < bms.length; j++) {
                    if (bms[j]) bms[j].touch();
                }
            };
            if (canParkEmpty) console.log('[logic-fast] Sprite_Character parking on (offscreen=' + canParkOff + ')');
        } else if (srcLet(Tilemap.prototype.update) === stockTmUpdateMZ) {
            Tilemap.prototype.update = function() {
                this.animationCount++;
                this.animationFrame = Math.floor(this.animationCount / 30);
                updateTilemapChildren(this);
            };
            if (canParkEmpty) console.log('[logic-fast] Sprite_Character parking on (offscreen=' + canParkOff + ')');
        }
        var stockSort = "function(){this.children.sort(this._compareChildOrder.bind(this));}";
        var stockCmp = "function(a,b){if(a.z!==b.z){returna.z-b.z;}elseif(a.y!==b.y){returna.y-b.y;}else{returna.spriteId-b.spriteId;}}";
        var veFogCmp = "function(a,b){if((a.z||0)!==(b.z||0)){return(a.z||0)-(b.z||0);}elseif((a.y||0)!==(b.y||0)){return(a.y||0)-(b.y||0);}else{returna.spriteId-b.spriteId;}}";
        var yepGfdCmp = "function(a,b){if(a.z!==b.z){returna.z-b.z;}elseif(a.y!==b.y){returna.y-b.y;}elseif(a.x!==b.x){returna.x-b.x;}else{returna.spriteId-b.spriteId;}}";
        var cmpSrc = srcLet(Tilemap.prototype._compareChildOrder);
        if ((Tilemap.prototype._sortChildren.__hrpgSortHelper ||
             srcLet(Tilemap.prototype._sortChildren) === stockSort) &&
            (cmpSrc === stockCmp || cmpSrc === veFogCmp || cmpSrc === yepGfdCmp)) {
            var stockCmpFn = Tilemap.prototype._compareChildOrder;
            var cmpZeroDefault = (cmpSrc === veFogCmp);
            var cmpWithX = (cmpSrc === yepGfdCmp);
            // YED_Tiled's comparator adds a priority key and defaults missing
            // keys to 0. Same order as the stable sort: an element moves left
            // only when it compares strictly less.
            var yedCmpSrc = 'function_compareChildOrder(a,b){if((a.z||0)!==(b.z||0)){return(a.z||0)-(b.z||0);}elseif((a.y||0)!==(b.y||0)){return(a.y||0)-(b.y||0);}elseif((a.priority||0)!==(b.priority||0)){return(a.priority||0)-(b.priority||0);}else{returna.spriteId-b.spriteId;}}';
            var yedCmpFn = null, notYedCmp = null;
            var yedSortStats = window.__hrpgYedSort = { matched: false, fast: 0, fallback: 0, other: 0 };
            var yDesc = typeof PIXI !== 'undefined' && PIXI.DisplayObject &&
                Object.getOwnPropertyDescriptor(PIXI.DisplayObject.prototype, 'y');
            var pyDesc = typeof PIXI !== 'undefined' && PIXI.ObservablePoint &&
                Object.getOwnPropertyDescriptor(PIXI.ObservablePoint.prototype, 'y');
            var fastY = !!(yDesc && typeof yDesc.get === 'function' &&
                srcLet(yDesc.get).indexOf('returnthis.position.y;') !== -1 &&
                pyDesc && typeof pyDesc.get === 'function' &&
                srcLet(pyDesc.get).indexOf('returnthis._y;') !== -1);
            function yedLess(a, b) {
                var az = a.z || 0, bz = b.z || 0;
                if (az !== bz) return az - bz < 0;
                var ay = (fastY && a.transform ? a.transform.position._y : a.y) || 0;
                var by = (fastY && b.transform ? b.transform.position._y : b.y) || 0;
                if (ay !== by) return ay - by < 0;
                var ap = a.priority || 0, bp = b.priority || 0;
                if (ap !== bp) return ap - bp < 0;
                return a.spriteId - b.spriteId < 0;
            }
            Tilemap.prototype._sortChildren = function() {
                if (this._compareChildOrder !== stockCmpFn) {
                    var cf = this._compareChildOrder;
                    if (yedCmpFn === null && cf !== notYedCmp) {
                        if (srcLet(cf) === yedCmpSrc) { yedCmpFn = cf; yedSortStats.matched = true; }
                        else { notYedCmp = cf; yedSortStats.src = srcLet(cf).slice(0, 160); }
                    }
                    if (cf === yedCmpFn && !FLp.noYedSort) {
                        var yc = this.children, yn = yc.length, yshifts = 0;
                        for (var yi = 1; yi < yn; yi++) {
                            var ycur = yc[yi];
                            if (!yedLess(ycur, yc[yi - 1])) continue;
                            var yj = yi - 1;
                            while (yj >= 0 && yedLess(ycur, yc[yj])) {
                                yc[yj + 1] = yc[yj];
                                yj--;
                                if (++yshifts > 256) {
                                    yedSortStats.fallback++;
                                    yc[yj + 1] = ycur;
                                    yc.sort(cf.bind(this));
                                    return;
                                }
                            }
                            yc[yj + 1] = ycur;
                        }
                        yedSortStats.fast++;
                        return;
                    }
                    yedSortStats.other++;
                    this.children.sort(cf.bind(this));
                    return;
                }
                var ch = this.children, n = ch.length;
                if (n <= 1) return;
                // Inlined insertion sort: O(N) with zero comparator calls when
                // 0-few sprites moved; falls back to Array.sort if >64 shifts.
                // The tests ask what the comparator asks, "does it belong after": a
                // particle container without a spriteId ties with its neighbour, and
                // ties stay. Asked the other way round they changed places each time.
                var shifts = 0;
                if (cmpZeroDefault) {
                    for (var i = 1; i < n; i++) {
                        var cur = ch[i], cz = cur.z || 0, cy = cur.y || 0, cs = cur.spriteId;
                        var prev = ch[i - 1], pz = prev.z || 0, py = prev.y || 0;
                        if (!(pz > cz || (pz === cz && (py > cy || (py === cy && prev.spriteId > cs))))) continue;
                        var j = i - 1;
                        while (j >= 0) {
                            var p = ch[j], jz = p.z || 0, jy = p.y || 0;
                            if (!(jz > cz || (jz === cz && (jy > cy || (jy === cy && p.spriteId > cs))))) break;
                            ch[j + 1] = p;
                            j--;
                            if (++shifts > 64) {
                                ch[j + 1] = cur;
                                ch.sort(stockCmpFn);
                                return;
                            }
                        }
                        ch[j + 1] = cur;
                    }
                } else if (cmpWithX) {
                    for (var i3 = 1; i3 < n; i3++) {
                        var cur3 = ch[i3], cz3 = cur3.z, cy3 = cur3.y, cx3 = cur3.x, cs3 = cur3.spriteId;
                        var prev3 = ch[i3 - 1];
                        if (!(prev3.z > cz3 || (prev3.z === cz3 && (prev3.y > cy3 || (prev3.y === cy3 && (prev3.x > cx3 || (prev3.x === cx3 && prev3.spriteId > cs3))))))) continue;
                        var j3 = i3 - 1;
                        while (j3 >= 0) {
                            var p3 = ch[j3];
                            if (!(p3.z > cz3 || (p3.z === cz3 && (p3.y > cy3 || (p3.y === cy3 && (p3.x > cx3 || (p3.x === cx3 && p3.spriteId > cs3))))))) break;
                            ch[j3 + 1] = p3;
                            j3--;
                            if (++shifts > 64) {
                                ch[j3 + 1] = cur3;
                                ch.sort(stockCmpFn);
                                return;
                            }
                        }
                        ch[j3 + 1] = cur3;
                    }
                } else {
                    for (var i2 = 1; i2 < n; i2++) {
                        var cur2 = ch[i2], cz2 = cur2.z, cy2 = cur2.y, cs2 = cur2.spriteId;
                        var prev2 = ch[i2 - 1];
                        if (!(prev2.z > cz2 || (prev2.z === cz2 && (prev2.y > cy2 || (prev2.y === cy2 && prev2.spriteId > cs2))))) continue;
                        var j2 = i2 - 1;
                        while (j2 >= 0) {
                            var p2 = ch[j2];
                            if (!(p2.z > cz2 || (p2.z === cz2 && (p2.y > cy2 || (p2.y === cy2 && p2.spriteId > cs2))))) break;
                            ch[j2 + 1] = p2;
                            j2--;
                            if (++shifts > 64) {
                                ch[j2 + 1] = cur2;
                                ch.sort(stockCmpFn);
                                return;
                            }
                        }
                        ch[j2 + 1] = cur2;
                    }
                }
            };
            console.log('[logic-fast] Tilemap._sortChildren insertion sort on' + (cmpZeroDefault ? ' (VE_Fog)' : (cmpWithX ? ' (YEP_GFD)' : '')));
        }
        var stockUpdLayerPos = "function(startX,startY){varm=this._margin;varox=Math.floor(this.origin.x);varoy=Math.floor(this.origin.y);varx2=(ox-m).mod(this._layerWidth);vary2=(oy-m).mod(this._layerHeight);varw1=this._layerWidth-x2;varh1=this._layerHeight-y2;varw2=this._width-w1;varh2=this._height-h1;for(vari=0;i<2;i++){varchildren;if(i===0){children=this._lowerLayer.children;}else{children=this._upperLayer.children;}children[0].move(0,0,w1,h1);children[0].setFrame(x2,y2,w1,h1);children[1].move(w1,0,w2,h1);children[1].setFrame(0,y2,w2,h1);children[2].move(0,h1,w1,h2);children[2].setFrame(x2,0,w1,h2);children[3].move(w1,h1,w2,h2);children[3].setFrame(0,0,w2,h2);}}";
        if (typeof WeakMap === 'function' && srcLet(Tilemap.prototype._updateLayerPositions) === stockUpdLayerPos) {
            var origUpdLayerPos = Tilemap.prototype._updateLayerPositions;
            var lpMemo = new WeakMap();
            Tilemap.prototype._updateLayerPositions = function(startX, startY) {
                var ox = Math.floor(this.origin.x), oy = Math.floor(this.origin.y);
                var s = lpMemo.get(this);
                if (s && s.ox === ox && s.oy === oy && s.m === this._margin &&
                    s.lw === this._layerWidth && s.lh === this._layerHeight &&
                    s.w === this._width && s.h === this._height &&
                    s.lo === this._lowerLayer && s.up === this._upperLayer) {
                    return;
                }
                origUpdLayerPos.call(this, startX, startY);
                lpMemo.set(this, {
                    ox: ox, oy: oy, m: this._margin, lw: this._layerWidth, lh: this._layerHeight,
                    w: this._width, h: this._height, lo: this._lowerLayer, up: this._upperLayer
                });
            };
        }
    }
    var picUpdNorm = typeof Sprite_Picture !== 'undefined' ? srcLet(Sprite_Picture.prototype.update).replace(/"/g, "'") : '';
    var picUpdPcc = picUpdNorm === "function(){_Sprite_update.apply(this,arguments);if(this.picture()&&this._touch&&!$gameSwitches.value(param.InvalidSwitchId)){this._touch.update();}}";
    var picUpdPcb = picUpdNorm === "function(){_Sprite_Picture_update.call(this);if(this.visible){varnewZ=this.picture().z;if(newZ!=this.z){this.z=newZ;$gameScreen.needsSortPictures=true;}this.updateFrame();}}";
    var picUbNorm = typeof Sprite_Picture !== 'undefined' ? srcLet(Sprite_Picture.prototype.updateBitmap).replace(/"/g, "'") : '';
    var picUbOliviaSrc = 'function(){Olivia.HorrorEffects.___Sprite_Picture_updateBitmap___.call(this);if(this.visible&&!this._horrorFiltersSource){this._horrorFiltersSource=this.picture();}else{this._horrorFiltersSource=undefined;}}';
    var picUbOliviaBase = (typeof Olivia === 'object' && Olivia && Olivia.HorrorEffects &&
        typeof Olivia.HorrorEffects.___Sprite_Picture_updateBitmap___ === 'function' &&
        srcLet(Olivia.HorrorEffects.___Sprite_Picture_updateBitmap___).replace(/"/g, "'") === stockPic.updateBitmap);
    var picUbOlivia = picUbOliviaBase && picUbNorm === picUbOliviaSrc;
    var picUbCpcSrc = 'function(){_TDS_.CustomPictureControls.Sprite_Picture_updateBitmap.call(this);varpicture=this.picture();if(picture){if(picture._frameData){this.updateCustomFrame();}else{this.resetFrame()};};}';
    var picUbCpc = typeof _TDS_ === 'object' && _TDS_ && _TDS_.CustomPictureControls &&
        typeof _TDS_.CustomPictureControls.Sprite_Picture_updateBitmap === 'function' &&
        picUbNorm === picUbCpcSrc &&
        (srcLet(_TDS_.CustomPictureControls.Sprite_Picture_updateBitmap).replace(/"/g, "'") === stockPic.updateBitmap ||
         (picUbOliviaBase && srcLet(_TDS_.CustomPictureControls.Sprite_Picture_updateBitmap).replace(/"/g, "'") === picUbOliviaSrc));
    var picHasOlivia = picUbOlivia || (picUbCpc && picUbOliviaBase);
    var picUbText = picUbNorm === "function(){_Sprite_Picture_updateBitmap.apply(this,arguments);if(this.visible&&this._pictureName===''){varpicture=this.picture();vartext=picture?picture.mzkp_text||'':'';vartextChanged=picture&&picture.mzkp_textChanged;if(this.mzkp_text!==text||textChanged){this.mzkp_text=text;destroyTextPictureBitmap(this.bitmap);this.bitmap=createTextPictureBitmap(text);picture.mzkp_textChanged=false;}}else{this.mzkp_text='';}}";
    var picUbApng = picUbNorm === "function(){_Sprite_Picture_updateBitmap.apply(this,arguments);varpicture=this.picture();if(!picture&&this._apngSprite){this.destroyApngIfNeed();}}";
    // Every plugin around the picture sprites is a known one: what each of them
    // needs to have nothing to do on an empty picture (picBare).
    // Off: window.__hrpgNoPicLayers (before the first scene).
    var picLay = typeof Sprite_Picture !== 'undefined' && !window.__hrpgNoPicSkip && !window.__hrpgNoPicLayers ?
        __hrpgPictureLayers(srcLet, stockPic) : null;
    if (picLay && picLay.olivia) picHasOlivia = true;
    var picKnown = (picUpdNorm === stockPic.update || picUpdNorm === stockPic.updateMZ || picUpdPcc || picUpdPcb) &&
        (picUbNorm === stockPic.updateBitmap || picUbOlivia || picUbCpc || picUbText || picUbApng);
    if (typeof Sprite_Picture !== 'undefined' && !window.__hrpgNoPicSkip && (picKnown || picLay)) {
        var origPicUpdateBitmap = Sprite_Picture.prototype.updateBitmap;
        var canHoldPicSwap = picKnown && !window.__hrpgNoAsyncSwapHold &&
            !picUbText && !picUbApng &&
            typeof ImageManager !== 'undefined' && typeof ImageManager.loadPicture === 'function' &&
            typeof Sprite_Picture.prototype.loadBitmap === 'function' &&
            srcLet(Sprite_Picture.prototype.loadBitmap).indexOf('ImageManager.loadPicture(') !== -1;
        if (canHoldPicSwap) {
            Sprite_Picture.prototype.updateBitmap = function() {
                var picture = this.picture();
                if (picture) {
                    var pictureName = picture.name();
                    if (pictureName && this._pictureName && this._pictureName !== pictureName &&
                        this._bitmap && typeof this._bitmap.isReady === 'function' && this._bitmap.isReady()) {
                        var pending = ImageManager.loadPicture(pictureName);
                        if (pending && !pending.isReady() &&
                            !(typeof pending.isError === 'function' && pending.isError())) {
                            this._hrpgPendingPicBmp = pending;
                            this.visible = true;
                            return;
                        }
                        this._hrpgPendingPicBmp = null;
                    }
                } else {
                    this._hrpgPendingPicBmp = null;
                }
                return origPicUpdateBitmap.call(this);
            };
        }
        var picUpdate = Sprite_Picture.prototype.update, picUpdateBitmap = Sprite_Picture.prototype.updateBitmap;
        var spriteUpdate = Sprite.prototype.update;
        var picDirect = typeof Game_Screen === 'function' && typeof Game_Party === 'function' &&
            srcLet(Sprite_Picture.prototype.picture) === 'function(){return$gameScreen.picture(this._pictureId);}' &&
            srcLet(Game_Screen.prototype.picture) === 'function(pictureId){varrealPictureId=this.realPictureId(pictureId);returnthis._pictures[realPictureId];}' &&
            srcLet(Game_Screen.prototype.realPictureId) === 'function(pictureId){if($gameParty.inBattle()){returnpictureId+this.maxPictures();}else{returnpictureId;}}' &&
            srcLet(Game_Screen.prototype.maxPictures) === 'function(){return100;}' &&
            srcLet(Game_Party.prototype.inBattle) === 'function(){returnthis._inBattle;}';
        var f_spPic = picDirect ? Sprite_Picture.prototype.picture : null,
            f_gsPic = picDirect ? Game_Screen.prototype.picture : null,
            f_gsReal = picDirect ? Game_Screen.prototype.realPictureId : null,
            f_gsMax = picDirect ? Game_Screen.prototype.maxPictures : null,
            f_gpBat = picDirect ? Game_Party.prototype.inBattle : null;
        // The touch plugin's lists are read directly, by the real picture number.
        if (picLay && picLay.touch && !picDirect) picLay = null;
        if (picKnown || picLay) {
        var picBare = function(sp) {
            var L = picLay;
            if (L.frame && sp._frameWindow || L.anim && (sp._bitmaps || sp._prevSprite && sp._prevSprite.bitmap) || L.drag && sp._isDragging ||
                L.face && (sp._face === true || sp._balloon === true || sp._state === true)) return false;
            if (L.touch) {
                var gs = $gameScreen, pid = gs._picturePidArray, sid = gs._pictureSidArray, id = $gameParty._inBattle ? sp._pictureId + 100 : sp._pictureId;
                if (sp._wasOnMouse || sp._hoverMouse || !pid || !sid || pid[id] > 0 || sid[id] > 0) return false;
            }
            return true;
        };
        var picFastUpdate = function() {
            if (this._pictureName === '' && this._bitmap === null && this.visible === false &&
                this.children.length === 0 && !this._apngSprite && !this.mzkp_text &&
                !this._pressed && !this._hovered &&
                this.updateBitmap === picUpdateBitmap &&
                Sprite.prototype.update === spriteUpdate &&
                (!picHasOlivia || (!this._horrorFiltersSource && (!this._horrorFilters ||
                 (!this._horrorFilters.noiseFilter && !this._horrorFilters.glitchFilter && !this._horrorFilters.tvFilter)))) &&
                (picLay === null || picBare(this))) {
                if (picDirect && this.picture === f_spPic && $gameScreen.picture === f_gsPic &&
                    $gameScreen.realPictureId === f_gsReal && $gameScreen.maxPictures === f_gsMax &&
                    $gameParty.inBattle === f_gpBat) {
                    if (!$gameScreen._pictures[$gameParty._inBattle ? this._pictureId + 100 : this._pictureId]) return;
                } else if (!this.picture()) {
                    return;
                }
            }
            return picUpdate.call(this);
        };
        Sprite_Picture.prototype.update = picFastUpdate;
        if (picDirect && typeof Spriteset_Base === 'function' &&
            typeof Spriteset_Base.prototype.createPictures === 'function') {
            var origCreatePictures = Spriteset_Base.prototype.createPictures;
            Spriteset_Base.prototype.createPictures = function() {
                origCreatePictures.apply(this, arguments);
                var pc = this._pictureContainer;
                if (!pc || pc.constructor !== Sprite || Object.prototype.hasOwnProperty.call(pc, 'update')) return;
                var selfHidden = false;
                pc.update = function() {
                    if (Sprite.prototype.update !== spriteUpdate ||
                        Sprite_Picture.prototype.update !== picFastUpdate ||
                        $gameScreen.picture !== f_gsPic || $gameScreen.realPictureId !== f_gsReal ||
                        $gameScreen.maxPictures !== f_gsMax || $gameParty.inBattle !== f_gpBat) {
                        if (selfHidden) { this.visible = true; selfHidden = false; }
                        return Sprite.prototype.update.call(this);
                    }
                    var ch = this.children, n = ch.length;
                    var pics = $gameScreen._pictures;
                    var off = $gameParty._inBattle ? 100 : 0;
                    var active = 0;
                    for (var i = 0; i < n; i++) {
                        var sp = ch[i];
                        if (!sp) continue;
                        if (!pics[off + sp._pictureId] &&
                            sp.constructor === Sprite_Picture && sp.update === picFastUpdate &&
                            sp.updateBitmap === picUpdateBitmap && sp.picture === f_spPic &&
                            sp._pictureName === '' && sp._bitmap === null && sp.visible === false &&
                            sp.children.length === 0 && !sp._apngSprite && !sp.mzkp_text &&
                            !sp._pressed && !sp._hovered &&
                            (!picHasOlivia || (!sp._horrorFiltersSource && (!sp._horrorFilters ||
                             (!sp._horrorFilters.noiseFilter && !sp._horrorFilters.glitchFilter && !sp._horrorFilters.tvFilter)))) &&
                            (picLay === null || picBare(sp))) {
                            continue;
                        }
                        if (sp.update) sp.update();
                        if (sp.visible || sp._pictureName !== '' || sp._bitmap !== null || sp.children.length !== 0 || sp._apngSprite) active++;
                    }
                    if (active === 0 && !this._mask && (!this.filters || this.filters.length === 0)) {
                        if (this.visible) { this.visible = false; selfHidden = true; }
                    } else if (selfHidden) {
                        this.visible = true; selfHidden = false;
                    }
                };
            };
        }
        console.log('[logic-fast] empty picture skip on' + (picLay && picLay.names ? ' under ' + picLay.names : ''));
        }
    } else if (!__hrpgVisuMzEmptyPictureSkip(srcLet, stockPic)) {
        if (typeof __hrpgGeneralEmptyPictureSkip === 'function') __hrpgGeneralEmptyPictureSkip(srcLet, stockPic);
    }

    // P1b. MPP_MapLight dirty-state skip & O(n) sort (Saihate Station & MZ/MV maps with MPP_MapLight).
    // Stock _paintDarknessLayer redraws _darknessLayer (and _additiveLayer) with
    // createRadialGradient + drawCircle every frame even when neither the camera
    // nor any light moved/flickered, and sorts via O(n^2 log n) indexOf().
    if (typeof Tilemap === 'function' && typeof Game_MapLight === 'function' &&
        typeof Tilemap.prototype._paintDarknessLayer === 'function' &&
        typeof Tilemap.prototype._paintDarknessAllLight === 'function' &&
        !window.__hrpgNoMppLightSkip) {
        var origMppPaintLayer = Tilemap.prototype._paintDarknessLayer;
        var origMppPaintAll = Tilemap.prototype._paintDarknessAllLight;
        var mppLightBuf = new Float32Array(64 * 12);
        var mppRgbCache = Object.create(null);
        function parseMppRgb(s) {
            var c = mppRgbCache[s];
            if (c) return c;
            var p = String(s).split(',');
            c = [(+p[0] || 0) / 255, (+p[1] || 0) / 255, (+p[2] || 0) / 255];
            mppRgbCache[s] = c;
            return c;
        }
        function paintMppLayerFast(layer, all, sx, sy, size) {
            var bmp = layer && layer.bitmap;
            var ctx = bmp && bmp._context;
            if (!ctx || typeof ctx.__hrpgDrawRadialLights !== 'function') return false;
            var n = all.length, cnt = 0, fronts = null;
            for (var i = 0; i < n; i++) {
                var l = all[i];
                if (!l || !l.isValid()) continue;
                if (l.isFront()) {
                    if (!fronts) fronts = [];
                    fronts.push(l);
                    continue;
                }
                var dr = l.radius * size;
                if (!(dr > 0)) continue;
                var alpha = l.opacity / 255;
                if (!(alpha > 0)) continue;
                var dx = (l.scrolledX() - sx + 0.5) * size;
                var dy = (l.scrolledY() - sy + 0.4) * size;
                var rgb = parseMppRgb(l.rgb());
                if ((cnt + 1) * 12 > mppLightBuf.length) {
                    var nb = new Float32Array(mppLightBuf.length * 2);
                    nb.set(mppLightBuf);
                    mppLightBuf = nb;
                }
                var o = cnt * 12;
                mppLightBuf[o] = dx; mppLightBuf[o + 1] = dy;
                mppLightBuf[o + 2] = 0; mppLightBuf[o + 3] = dr;
                mppLightBuf[o + 4] = rgb[0]; mppLightBuf[o + 5] = rgb[1]; mppLightBuf[o + 6] = rgb[2];
                mppLightBuf[o + 7] = alpha;
                mppLightBuf[o + 8] = dx - dr; mppLightBuf[o + 9] = dy - dr;
                mppLightBuf[o + 10] = dx + dr; mppLightBuf[o + 11] = dy + dr;
                cnt++;
            }
            if (!ctx.__hrpgDrawRadialLights(0, 0, 0, mppLightBuf, cnt)) return false;
            if (fronts) {
                for (var fi = 0; fi < fronts.length; fi++) {
                    var fl = fronts[fi];
                    layer._paintFrontLight(fl.scrolledX() - sx + 0.5, fl.scrolledY() - sy + 0.4, fl.rgb(), fl.angle, fl.opacity / 255);
                }
            }
            if (bmp._setDirty) bmp._setDirty();
            else if (bmp._baseTexture && typeof bmp._baseTexture.update === 'function') bmp._baseTexture.update();
            return true;
        }
        Tilemap.prototype._paintDarknessAllLight = function(layer, sx, sy) {
            var all = $gameMap.allMapLights();
            var n = all.length;
            if (n > 1) {
                var p0 = all[0].priority();
                var needSort = false;
                for (var i = 1; i < n; i++) {
                    if (all[i].priority() !== p0) { needSort = true; break; }
                }
                if (needSort) {
                    for (var j = 0; j < n; j++) all[j]._hrpgMppIdx = j;
                    all.sort(function(a, b) {
                        return (a.priority() - b.priority()) || (a._hrpgMppIdx - b._hrpgMppIdx);
                    });
                }
            }
            for (var k = 0; k < n; k++) {
                layer.paintMapLight(all[k], sx, sy);
            }
        };
        Tilemap.prototype._paintDarknessLayer = function(startX, startY) {
            var dl = this._darknessLayer;
            var al = this._additiveLayer;
            if (!dl || !dl.bitmap || typeof $gameMap === 'undefined' || !$gameMap ||
                typeof $gameMap.allMapLights !== 'function') {
                return origMppPaintLayer.call(this, startX, startY);
            }
            var sx = startX - this.origin.x / this.tileWidth;
            var sy = startY - this.origin.y / this.tileHeight;
            var all = $gameMap.allMapLights();
            var n = all.length;
            var st = this._hrpgMppState;
            var same = !!st && st.dlBmp === dl.bitmap && st.alBmp === (al ? al.bitmap : null) &&
                st.sx === sx && st.sy === sy && st.n === n;
            var cur = same ? st.vals : (st ? st.vals : []);
            var idx = 0;
            for (var i = 0; i < n; i++) {
                var l = all[i];
                var v = l && l.isValid() ? 1 : 0;
                if (same && cur[idx] !== v) same = false;
                cur[idx++] = v;
                if (!v) continue;
                var lx = l.scrolledX(), ly = l.scrolledY(), lr = l.radius,
                    lo = l.opacity, lc = l.colorIndex, lf = l.isFront() ? 1 : 0,
                    la = lf ? l.angle : 0, lp = l.priority();
                if (same && (cur[idx] !== lx || cur[idx + 1] !== ly || cur[idx + 2] !== lr ||
                    cur[idx + 3] !== lo || cur[idx + 4] !== lc || cur[idx + 5] !== lf ||
                    cur[idx + 6] !== la || cur[idx + 7] !== lp)) {
                    same = false;
                }
                cur[idx] = lx; cur[idx + 1] = ly; cur[idx + 2] = lr;
                cur[idx + 3] = lo; cur[idx + 4] = lc; cur[idx + 5] = lf;
                cur[idx + 6] = la; cur[idx + 7] = lp;
                idx += 8;
            }
            if (same && st.len === idx) return;
            if (!st) st = this._hrpgMppState = { vals: cur };
            st.dlBmp = dl.bitmap;
            st.alBmp = al ? al.bitmap : null;
            st.sx = sx;
            st.sy = sy;
            st.n = n;
            st.len = idx;
            var size = (dl.scale && dl.scale.x > 0) ? (this.tileWidth / dl.scale.x) : 0;
            if (size > 0 && paintMppLayerFast(dl, all, sx, sy, size)) {
                if (al && al.bitmap && !paintMppLayerFast(al, all, sx, sy, size)) {
                    al.clear();
                    this._paintDarknessAllLight(al, sx, sy);
                }
                return;
            }
            origMppPaintLayer.call(this, startX, startY);
        };
        console.log('[logic-fast] MPP_MapLight dirty-skip & native radial batch on');
    }

    // P2. WindowLayer.renderCanvas & ToneSprite._renderCanvas.
    // Stock WindowLayer.renderCanvas resizes and clears _tempCanvas 3 times
    // every frame even when 0 windows are open (causing 100% of per-frame GPU
    // clearRects and forcing a second GXM render target scene). Skip _tempCanvas
    // when 0 windows are open, draw directly when open windows do not overlap,
    // and only resize _tempCanvas when Graphics.width/height changes.
    var stockWlRender = "function(renderer){if(!this.visible||!this.renderable){return;}if(!this._tempCanvas){this._tempCanvas=document.createElement('canvas');}this._tempCanvas.width=Graphics.width;this._tempCanvas.height=Graphics.height;varrealCanvasContext=renderer.context;varcontext=this._tempCanvas.getContext('2d');context.save();context.clearRect(0,0,Graphics.width,Graphics.height);context.beginPath();context.rect(this.x,this.y,this.width,this.height);context.closePath();context.clip();renderer.context=context;for(vari=0;i<this.children.length;i++){varchild=this.children[i];if(child._isWindow&&child.visible&&child.openness>0){this._canvasClearWindowRect(renderer,child);context.save();child.renderCanvas(renderer);context.restore();}}context.restore();renderer.context=realCanvasContext;renderer.context.setTransform(1,0,0,1,0,0);renderer.context.globalCompositeOperation='source-over';renderer.context.globalAlpha=1;renderer.context.drawImage(this._tempCanvas,0,0);for(varj=0;j<this.children.length;j++){if(!this.children[j]._isWindow){this.children[j].renderCanvas(renderer);}}}";
    var stockWlClear = "function(renderSession,window){varrx=this.x+window.x;varry=this.y+window.y+window.height/2*(1-window._openness/255);varrw=window.width;varrh=window.height*window._openness/255;renderSession.context.clearRect(rx,ry,rw,rh);}";
    if (typeof WindowLayer !== 'undefined' && !window.__hrpgNoFastWindowLayer &&
        srcLet(WindowLayer.prototype.renderCanvas) === stockWlRender) {
        var wlClearSrc = srcLet(WindowLayer.prototype._canvasClearWindowRect);
        var stockClearFn = (wlClearSrc === stockWlClear) ? WindowLayer.prototype._canvasClearWindowRect : null;
        var mppClearFn = (!stockClearFn && wlClearSrc.indexOf('isClearWindowRect') !== -1) ? WindowLayer.prototype._canvasClearWindowRect : null;
        var mvWlWins = [], mvWlRects = [], mvStripsA = [], mvStripsB = [];
        function mvWlVisibleStrips(idx, count, rects, maxStrips) {
            var cur = mvStripsA, nxt = mvStripsB;
            cur.length = 0;
            var bx0 = rects[idx * 4], by0 = rects[idx * 4 + 1];
            var bx1 = rects[idx * 4 + 2], by1 = rects[idx * 4 + 3];
            cur.push(bx0, by0, bx1, by1);
            for (var j = idx + 1; j < count; j++) {
                var ox0 = rects[j * 4], oy0 = rects[j * 4 + 1];
                var ox1 = rects[j * 4 + 2], oy1 = rects[j * 4 + 3];
                if (ox0 >= bx1 || ox1 <= bx0 || oy0 >= by1 || oy1 <= by0) continue;
                nxt.length = 0;
                for (var k = 0; k < cur.length; k += 4) {
                    var x0 = cur[k], y0 = cur[k + 1], x1 = cur[k + 2], y1 = cur[k + 3];
                    if (ox0 >= x1 || ox1 <= x0 || oy0 >= y1 || oy1 <= y0) {
                        nxt.push(x0, y0, x1, y1);
                        continue;
                    }
                    var cx0 = ox0 > x0 ? ox0 : x0, cx1 = ox1 < x1 ? ox1 : x1;
                    var cy0 = oy0 > y0 ? oy0 : y0, cy1 = oy1 < y1 ? oy1 : y1;
                    if (cy0 > y0) nxt.push(x0, y0, x1, cy0);
                    if (cy1 < y1) nxt.push(x0, cy1, x1, y1);
                    if (cx0 > x0) nxt.push(x0, cy0, cx0, cy1);
                    if (cx1 < x1) nxt.push(cx1, cy0, x1, cy1);
                    if (nxt.length > maxStrips * 4) return null;
                }
                var tmp = cur; cur = nxt; nxt = tmp;
                if (cur.length === 0) break;
            }
            return cur;
        }
        // Games that delete WindowLayer.prototype._canvasClearWindowRect
        // (HIME_HMSChoiceDisplayMode's IAVRA workaround, In Stars and Time #75)
        // only ever ran the WebGL path on PC: there each window clears the
        // rect that _maskWindow leaves in _windowRect. HIME's _maskWindow
        // returns early for the message and choice windows, so those keep the
        // previous rect and never cut a hole in what is under them. Clear what
        // WebGL would clear; without _maskWindow use the stock canvas rect.
        var wlZeroShift = { x: 0, y: 0 };
        var wlClearLikeWebGL = function(layer, context, child) {
            var r = layer._windowRect;
            if (typeof layer._maskWindow === 'function' && r) {
                layer._maskWindow(child, wlZeroShift);
                if (r.width > 0 && r.height > 0) context.clearRect(r.x, r.y, r.width, r.height);
                return;
            }
            context.clearRect(layer.x + child.x,
                layer.y + child.y + child.height / 2 * (1 - child._openness / 255),
                child.width, child.height * child._openness / 255);
        };
        var fastWlRender = function(renderer) {
            if (!this.visible || !this.renderable) return;
            var children = this.children, len = children.length;
            var openCount = 0;
            for (var i = 0; i < len; i++) {
                var ch = children[i];
                if (ch._isWindow && ch.visible && ch.openness > 0) openCount++;
            }
            if (window.__hrpgDrawFlush) window.__hrpgDrawFlush();
            var realCanvasContext = renderer.context;
            if (openCount === 0) {
                realCanvasContext.setTransform(1, 0, 0, 1, 0, 0);
                realCanvasContext.globalCompositeOperation = 'source-over';
                realCanvasContext.globalAlpha = 1;
                for (var j = 0; j < len; j++) {
                    if (!children[j]._isWindow) children[j].renderCanvas(renderer);
                }
                return;
            }
            var stockClear = stockClearFn !== null && this._canvasClearWindowRect === stockClearFn;
            var safeClear = stockClear || (mppClearFn !== null && this._canvasClearWindowRect === mppClearFn);
            var canDirect = safeClear;
            var canDirectOverlap = false;
            mvWlWins.length = 0;
            mvWlRects.length = 0;
            if (safeClear && openCount > 1) {
                var lx0 = this.x, ly0 = this.y, lx1 = this.x + this.width, ly1 = this.y + this.height;
                for (var a = 0; a < len; a++) {
                    var wa = children[a];
                    if (!(wa._isWindow && wa.visible && wa.openness > 0)) continue;
                    var ax0 = this.x + wa.x, aw = wa.width;
                    var ay0 = this.y + wa.y + wa.height / 2 * (1 - wa._openness / 255), ah = wa.height * wa._openness / 255;
                    mvWlWins.push(wa);
                    mvWlRects.push(ax0, ay0, ax0 + aw, ay0 + ah);
                }
                for (var a2 = 0; a2 < mvWlWins.length && canDirect; a2++) {
                    var r0x0 = mvWlRects[a2 * 4], r0y0 = mvWlRects[a2 * 4 + 1], r0x1 = mvWlRects[a2 * 4 + 2], r0y1 = mvWlRects[a2 * 4 + 3];
                    if (r0x1 <= r0x0 || r0y1 <= r0y0) continue;
                    for (var b2 = a2 + 1; b2 < mvWlWins.length; b2++) {
                        var r1x0 = mvWlRects[b2 * 4], r1y0 = mvWlRects[b2 * 4 + 1], r1x1 = mvWlRects[b2 * 4 + 2], r1y1 = mvWlRects[b2 * 4 + 3];
                        if (r1x1 <= r1x0 || r1y1 <= r1y0) continue;
                        if (r0x0 < r1x1 && r0x1 > r1x0 && r0y0 < r1y1 && r0y1 > r1y0) {
                            canDirect = false;
                            break;
                        }
                    }
                }
                if (!canDirect && stockClear && !window.__hrpgForceWlTempCanvas && this.worldAlpha >= 0.999) {
                    canDirectOverlap = true;
                    for (var oi = 0; oi < mvWlWins.length; oi++) {
                        if (mvWlVisibleStrips(oi, mvWlWins.length, mvWlRects, 8) === null) {
                            canDirectOverlap = false;
                            break;
                        }
                    }
                }
            }
            if (canDirect) {
                var needClip = this.x !== 0 || this.y !== 0 || this.width !== Graphics.width || this.height !== Graphics.height;
                if (needClip) {
                    realCanvasContext.save();
                    realCanvasContext.setTransform(1, 0, 0, 1, 0, 0);
                    realCanvasContext.beginPath();
                    realCanvasContext.rect(this.x, this.y, this.width, this.height);
                    realCanvasContext.closePath();
                    realCanvasContext.clip();
                }
                realCanvasContext.setTransform(1, 0, 0, 1, 0, 0);
                realCanvasContext.globalCompositeOperation = 'source-over';
                realCanvasContext.globalAlpha = 1;
                renderer.blendMode = 0;
                for (var k = 0; k < len; k++) {
                    var wk = children[k];
                    if (wk._isWindow && wk.visible && wk.openness > 0) {
                        wk.renderCanvas(renderer);
                    }
                }
                if (window.__hrpgDrawFlush) window.__hrpgDrawFlush();
                if (needClip) realCanvasContext.restore();
                realCanvasContext.setTransform(1, 0, 0, 1, 0, 0);
                realCanvasContext.globalCompositeOperation = 'source-over';
                realCanvasContext.globalAlpha = 1;
                renderer.blendMode = 0;
                for (var m = 0; m < len; m++) {
                    if (!children[m]._isWindow) children[m].renderCanvas(renderer);
                }
                if (window.__hrpgDrawFlush) window.__hrpgDrawFlush();
                return;
            }
            if (canDirectOverlap) {
                var lx0o = this.x, ly0o = this.y, lx1o = this.x + this.width, ly1o = this.y + this.height;
                var needLayerClip = lx0o !== 0 || ly0o !== 0 || this.width !== Graphics.width || this.height !== Graphics.height;
                for (var wi = 0; wi < mvWlWins.length; wi++) {
                    var wv = mvWlWins[wi];
                    var strips = mvWlVisibleStrips(wi, mvWlWins.length, mvWlRects, 8);
                    if (!strips || strips.length === 0) continue;
                    var wx0 = mvWlRects[wi * 4], wy0 = mvWlRects[wi * 4 + 1], wx1 = mvWlRects[wi * 4 + 2], wy1 = mvWlRects[wi * 4 + 3];
                    var fullVis = !needLayerClip && strips.length === 4 &&
                        strips[0] === wx0 && strips[1] === wy0 && strips[2] === wx1 && strips[3] === wy1;
                    if (fullVis) {
                        realCanvasContext.setTransform(1, 0, 0, 1, 0, 0);
                        realCanvasContext.globalCompositeOperation = 'source-over';
                        realCanvasContext.globalAlpha = 1;
                        renderer.blendMode = 0;
                        wv.renderCanvas(renderer);
                    } else {
                        for (var sk = 0; sk < strips.length; sk += 4) {
                            var sx0 = strips[sk] > lx0o ? strips[sk] : lx0o;
                            var sy0 = strips[sk + 1] > ly0o ? strips[sk + 1] : ly0o;
                            var sx1 = strips[sk + 2] < lx1o ? strips[sk + 2] : lx1o;
                            var sy1 = strips[sk + 3] < ly1o ? strips[sk + 3] : ly1o;
                            if (sx1 <= sx0 || sy1 <= sy0) continue;
                            if (window.__hrpgDrawFlush) window.__hrpgDrawFlush();
                            realCanvasContext.save();
                            realCanvasContext.setTransform(1, 0, 0, 1, 0, 0);
                            realCanvasContext.beginPath();
                            realCanvasContext.rect(sx0, sy0, sx1 - sx0, sy1 - sy0);
                            realCanvasContext.closePath();
                            realCanvasContext.clip();
                            realCanvasContext.globalCompositeOperation = 'source-over';
                            realCanvasContext.globalAlpha = 1;
                            renderer.blendMode = 0;
                            wv.renderCanvas(renderer);
                            if (window.__hrpgDrawFlush) window.__hrpgDrawFlush();
                            realCanvasContext.restore();
                        }
                    }
                }
                if (window.__hrpgDrawFlush) window.__hrpgDrawFlush();
                realCanvasContext.setTransform(1, 0, 0, 1, 0, 0);
                realCanvasContext.globalCompositeOperation = 'source-over';
                realCanvasContext.globalAlpha = 1;
                renderer.blendMode = 0;
                for (var mo = 0; mo < len; mo++) {
                    if (!children[mo]._isWindow) children[mo].renderCanvas(renderer);
                }
                if (window.__hrpgDrawFlush) window.__hrpgDrawFlush();
                return;
            }
            if (!this._tempCanvas) this._tempCanvas = document.createElement('canvas');
            if (this._tempCanvas.width !== Graphics.width) this._tempCanvas.width = Graphics.width;
            if (this._tempCanvas.height !== Graphics.height) this._tempCanvas.height = Graphics.height;
            // Compute tight union bounding box of visible windows so we only
            // clear and blit the covered strip (e.g. Coffin textbox+namebox)
            // instead of the full 1280x720 framebuffer on every frame.
            var bx0 = Graphics.width, by0 = Graphics.height, bx1 = 0, by1 = 0;
            for (var q = 0; q < len; q++) {
                var wq = children[q];
                if (wq._isWindow && wq.visible && wq.openness > 0) {
                    var wx0 = Math.floor(this.x + wq.x) - 4;
                    var wy0 = Math.floor(this.y + wq.y) - 4;
                    var wx1 = Math.ceil(this.x + wq.x + wq.width) + 4;
                    var wy1 = Math.ceil(this.y + wq.y + wq.height) + 4;
                    if (wx0 < bx0) bx0 = wx0;
                    if (wy0 < by0) by0 = wy0;
                    if (wx1 > bx1) bx1 = wx1;
                    if (wy1 > by1) by1 = wy1;
                }
            }
            if (bx0 < 0) bx0 = 0;
            if (by0 < 0) by0 = 0;
            if (bx1 > Graphics.width) bx1 = Graphics.width;
            if (by1 > Graphics.height) by1 = Graphics.height;
            var bw = bx1 - bx0, bh = by1 - by0;
            if (bw <= 0 || bh <= 0) {
                bx0 = 0; by0 = 0; bw = Graphics.width; bh = Graphics.height;
            }
            var context = this._tempCanvas.getContext('2d');
            context.save();
            context.setTransform(1, 0, 0, 1, 0, 0);
            context.globalCompositeOperation = 'source-over';
            context.globalAlpha = 1;
            renderer.blendMode = 0;
            context.clearRect(bx0, by0, bw, bh);
            context.beginPath();
            context.rect(this.x, this.y, this.width, this.height);
            context.closePath();
            context.clip();
            renderer.context = context;
            for (var n = 0; n < len; n++) {
                var child = children[n];
                if (child._isWindow && child.visible && child.openness > 0) {
                    if (typeof this._canvasClearWindowRect === 'function') {
                        this._canvasClearWindowRect(renderer, child);
                    } else {
                        wlClearLikeWebGL(this, context, child);
                    }
                    context.save();
                    context.setTransform(1, 0, 0, 1, 0, 0);
                    context.globalCompositeOperation = 'source-over';
                    context.globalAlpha = 1;
                    renderer.blendMode = 0;
                    child.renderCanvas(renderer);
                    if (window.__hrpgDrawFlush) window.__hrpgDrawFlush();
                    context.restore();
                }
            }
            context.restore();
            renderer.context = realCanvasContext;
            realCanvasContext.setTransform(1, 0, 0, 1, 0, 0);
            realCanvasContext.globalCompositeOperation = 'source-over';
            realCanvasContext.globalAlpha = 1;
            renderer.blendMode = 0;
            realCanvasContext.drawImage(this._tempCanvas, bx0, by0, bw, bh, bx0, by0, bw, bh);
            for (var p = 0; p < len; p++) {
                if (!children[p]._isWindow) children[p].renderCanvas(renderer);
            }
            if (window.__hrpgDrawFlush) window.__hrpgDrawFlush();
        };
        WindowLayer.prototype.renderCanvas.__hrpgBatchSafe = true;
        fastWlRender.__hrpgBatchSafe = true;
        WindowLayer.prototype.renderCanvas = fastWlRender;
        console.log('[logic-fast] WindowLayer tempCanvas skip on');
    }

    var stockToneSprite = "function(renderer){if(this.visible){varcontext=renderer.context;vart=this.worldTransform;varr=renderer.resolution;varwidth=Graphics.width;varheight=Graphics.height;context.save();context.setTransform(t.a,t.b,t.c,t.d,t.tx*r,t.ty*r);if(Graphics.canUseSaturationBlend()&&this._gray>0){context.globalCompositeOperation='saturation';context.globalAlpha=this._gray/255;context.fillStyle='#ffffff';context.fillRect(0,0,width,height);}context.globalAlpha=1;varr1=Math.max(0,this._red);varg1=Math.max(0,this._green);varb1=Math.max(0,this._blue);if(r1||g1||b1){context.globalCompositeOperation='lighter';context.fillStyle=Utils.rgbToCssColor(r1,g1,b1);context.fillRect(0,0,width,height);}if(Graphics.canUseDifferenceBlend()){varr2=Math.max(0,-this._red);varg2=Math.max(0,-this._green);varb2=Math.max(0,-this._blue);if(r2||g2||b2){context.globalCompositeOperation='difference';context.fillStyle='#ffffff';context.fillRect(0,0,width,height);context.globalCompositeOperation='lighter';context.fillStyle=Utils.rgbToCssColor(r2,g2,b2);context.fillRect(0,0,width,height);context.globalCompositeOperation='difference';context.fillStyle='#ffffff';context.fillRect(0,0,width,height);}}context.restore();}}";
    if (typeof ToneSprite !== 'undefined' && !window.__hrpgNoFastToneSprite &&
        srcLet(ToneSprite.prototype._renderCanvas) === stockToneSprite) {
        var origToneRC = ToneSprite.prototype._renderCanvas;
        var fastToneRC = function(renderer) {
            if (!this.visible) return;
            if (!(this._gray > 0) && !this._red && !this._green && !this._blue) return;
            if (window.__hrpgDrawFlush) window.__hrpgDrawFlush();
            var context = renderer.context;
            var t = this.worldTransform;
            var r = renderer.resolution;
            var width = Graphics.width;
            var height = Graphics.height;
            if (Graphics.canUseSaturationBlend() && this._gray > 0 &&
                typeof context.__hrpgTintBlit === 'function' && context.canvas &&
                t.a >= 1 && t.b === 0 && t.c === 0 && t.d >= 1 && r === 1) {
                // The whole screen, also while it shakes or zooms: PCs tint with
                // a filter over the full screen. A shifted fill would leave a
                // strip out and has no GPU path (about 1 s a frame on the CPU:
                // Karryn's Prison greys the screen while it shakes).
                context.__hrpgTintBlit(
                    context.canvas, 0, 0, width | 0, height | 0,
                    0, 0, 0, 0,
                    this._red | 0, this._green | 0, this._blue | 0, this._gray | 0
                );
                return;
            }
            context.save();
            context.setTransform(t.a, t.b, t.c, t.d, t.tx * r, t.ty * r);
            if (Graphics.canUseSaturationBlend() && this._gray > 0) {
                context.globalCompositeOperation = 'saturation';
                context.globalAlpha = this._gray / 255;
                context.fillStyle = '#ffffff';
                context.fillRect(0, 0, width, height);
            }
            context.globalAlpha = 1;
            var r1 = Math.max(0, this._red);
            var g1 = Math.max(0, this._green);
            var b1 = Math.max(0, this._blue);
            if (r1 || g1 || b1) {
                context.globalCompositeOperation = 'lighter';
                context.fillStyle = Utils.rgbToCssColor(r1, g1, b1);
                context.fillRect(0, 0, width, height);
            }
            if (Graphics.canUseDifferenceBlend()) {
                var r2 = Math.max(0, -this._red);
                var g2 = Math.max(0, -this._green);
                var b2 = Math.max(0, -this._blue);
                if (r2 || g2 || b2) {
                    context.globalCompositeOperation = '__hrpg-subtract';
                    context.fillStyle = Utils.rgbToCssColor(r2, g2, b2);
                    context.fillRect(0, 0, width, height);
                }
            }
            context.restore();
        };
        // A game may tint its own way by rewriting ToneFilter.adjustTone (the
        // RM2k-like "multiply instead of subtract", issue 103). PCs draw with
        // WebGL and so with that filter, while the canvas code above always
        // adds and subtracts. Ask the game's filter for its matrix, and when it
        // is a plain scale and offset per channel, draw that.
        var toneKey = null, toneLook = null;
        var gameTone = function(r, g, b) {
            var key = r + ',' + g + ',' + b;
            if (key === toneKey) return toneLook;
            toneKey = key;
            toneLook = null;
            if (typeof ToneFilter === 'undefined') return null;
            var m = null, calls = 0;
            try {
                var probe = Object.create(ToneFilter.prototype);
                probe._loadMatrix = function(matrix) { m = matrix; calls++; };
                probe.adjustTone(r, g, b);
            } catch (e) { return null; }
            if (calls !== 1 || !m || m.length !== 20) return null;
            var tone = [r, g, b], scale = [], add = [], stock = true;
            for (var i = 0; i < 4; i++) {
                for (var j = 0; j < 4; j++) {
                    if (i !== j && j < 3 && m[i * 5 + j] !== 0) return null;
                }
                // The filter takes the last column in 0-255.
                var s = m[i * 6], o = (i < 3 ? m[i * 5 + 3] : 0) + m[i * 5 + 4] / 255;
                if (i === 3) { if (s !== 1 || o !== 0) return null; break; }
                if (!(s >= 0 && s <= 1 && o >= -1 && o <= 1)) return null;
                if (s !== 1 || Math.abs(o * 255 - tone[i]) > 0.5) stock = false;
                scale.push(s);
                add.push(Math.round(o * 255));
            }
            if (!stock) toneLook = { scale: scale, add: add, pattern: null };
            return toneLook;
        };
        var plainToneRC = fastToneRC;
        fastToneRC = function(renderer) {
            var red = this._red, green = this._green, blue = this._blue;
            var look = this.visible && (red || green || blue) ? gameTone(red, green, blue) : null;
            if (!look) return plainToneRC.call(this, renderer);
            // The grey part is the same in both.
            this._red = this._green = this._blue = 0;
            try { plainToneRC.call(this, renderer); }
            finally { this._red = red; this._green = green; this._blue = blue; }
            if (window.__hrpgDrawFlush) window.__hrpgDrawFlush();
            var context = renderer.context, t = this.worldTransform, r = renderer.resolution;
            var width = Graphics.width, height = Graphics.height, s = look.scale, a = look.add;
            context.save();
            context.setTransform(t.a, t.b, t.c, t.d, t.tx * r, t.ty * r);
            if (s[0] === s[1] && s[0] === s[2]) {
                // Black at 1 - s over the picture is the picture times s.
                context.globalCompositeOperation = 'source-over';
                context.globalAlpha = 1 - s[0];
                context.fillStyle = '#000000';
                if (s[0] !== 1) context.fillRect(0, 0, width, height);
            } else {
                // A one-colour pattern: multiply has a GPU path for pictures only.
                if (!look.pattern) {
                    var tile = document.createElement('canvas');
                    tile.width = tile.height = 16;
                    var tc = tile.getContext('2d');
                    tc.fillStyle = Utils.rgbToCssColor(Math.round(s[0] * 255), Math.round(s[1] * 255), Math.round(s[2] * 255));
                    tc.fillRect(0, 0, 16, 16);
                    look.pattern = context.createPattern(tile, 'repeat');
                }
                context.globalCompositeOperation = 'multiply';
                context.globalAlpha = 1;
                context.fillStyle = look.pattern;
                context.fillRect(0, 0, width, height);
            }
            context.globalAlpha = 1;
            if (a[0] > 0 || a[1] > 0 || a[2] > 0) {
                context.globalCompositeOperation = 'lighter';
                context.fillStyle = Utils.rgbToCssColor(Math.max(0, a[0]), Math.max(0, a[1]), Math.max(0, a[2]));
                context.fillRect(0, 0, width, height);
            }
            if (a[0] < 0 || a[1] < 0 || a[2] < 0) {
                context.globalCompositeOperation = '__hrpg-subtract';
                context.fillStyle = Utils.rgbToCssColor(Math.max(0, -a[0]), Math.max(0, -a[1]), Math.max(0, -a[2]));
                context.fillRect(0, 0, width, height);
            }
            context.restore();
        };
        fastToneRC.__hrpgBatchSafe = true;
        ToneSprite.prototype._renderCanvas = fastToneRC;
        if (ToneSprite.prototype.renderCanvas === origToneRC) {
            ToneSprite.prototype.renderCanvas = fastToneRC;
        }
        console.log('[logic-fast] ToneSprite single-pass subtract & zero-skip on');
    }

    // Fast GPU-friendly Bitmap.prototype.blur(): stock MV allocates two
    // (w+2)x(h+2) canvases and runs 28 full-screen passes on every pause menu
    // open. Reuse one GPU scratch canvas and run a 2-pass 5-tap separable box
    // blur using running-average source-over (10 GPU draws, zero ghosting,
    // zero dark edges, 0 new FBO allocations after first use).
    if (typeof Bitmap !== 'undefined' && typeof Bitmap.prototype.blur === 'function' &&
        !window.__hrpgNoFastBlur) {
        var origBlur = Bitmap.prototype.blur;
        if (srcLet(origBlur).indexOf("globalCompositeOperation='lighter'") >= 0) {
            var blurScratch = null;
            var sizeScratch = function(w, h) {
                if (!blurScratch) blurScratch = document.createElement('canvas');
                if (blurScratch.width !== w) blurScratch.width = w;
                if (blurScratch.height !== h) blurScratch.height = h;
            };
            // Called while a game starts (mv_window_release.js).
            window.__hrpgMakeBlurCanvas = function(w, h) {
                if (!(w * h >= 262144)) return;
                sizeScratch(w, h);
                var c = blurScratch.getContext('2d');
                c.fillRect(0, 0, 1, 1);
                c.clearRect(0, 0, w, h);
            };
            Bitmap.prototype.blur = function() {
                var w = this.width, h = this.height;
                if (w <= 0 || h <= 0) return;
                if (w * h < 262144) return origBlur.call(this);
                sizeScratch(w, h);
                // Exact separable 2-pass 3x3 tent kernel [1, 2, 3, 2, 1] / 9,
                // matching stock MV's two 3x3 box-blur passes in 10 GPU draws.
                // Drawing offset 0 first keeps border pixels opaque with zero dark edge.
                var sctx = blurScratch.getContext('2d');
                sctx.save();
                sctx.setTransform(1, 0, 0, 1, 0, 0);
                sctx.globalCompositeOperation = 'copy';
                sctx.globalAlpha = 1;
                sctx.drawImage(this._canvas, 0, 0, w, h, 0, 0, w, h);
                sctx.globalCompositeOperation = 'source-over';
                sctx.globalAlpha = 2 / 5;
                sctx.drawImage(this._canvas, 0, 0, w, h, -1, 0, w, h);
                sctx.globalAlpha = 2 / 7;
                sctx.drawImage(this._canvas, 0, 0, w, h,  1, 0, w, h);
                sctx.globalAlpha = 1 / 8;
                sctx.drawImage(this._canvas, 0, 0, w, h, -2, 0, w, h);
                sctx.globalAlpha = 1 / 9;
                sctx.drawImage(this._canvas, 0, 0, w, h,  2, 0, w, h);
                sctx.restore();
                var ctx = this._context;
                ctx.save();
                ctx.setTransform(1, 0, 0, 1, 0, 0);
                ctx.globalCompositeOperation = 'copy';
                ctx.globalAlpha = 1;
                ctx.drawImage(blurScratch, 0, 0, w, h, 0, 0, w, h);
                ctx.globalCompositeOperation = 'source-over';
                ctx.globalAlpha = 2 / 5;
                ctx.drawImage(blurScratch, 0, 0, w, h, 0, -1, w, h);
                ctx.globalAlpha = 2 / 7;
                ctx.drawImage(blurScratch, 0, 0, w, h, 0,  1, w, h);
                ctx.globalAlpha = 1 / 8;
                ctx.drawImage(blurScratch, 0, 0, w, h, 0, -2, w, h);
                ctx.globalAlpha = 1 / 9;
                ctx.drawImage(blurScratch, 0, 0, w, h, 0,  2, w, h);
                ctx.restore();
                this._setDirty();
            };
            console.log('[logic-fast] fast separable 5x5 Bitmap.blur on');
        }
    }

    // Q. Events standing still. Each update every map event runs the stock
    // character update: about 15 small calls (stop counter, self movement,
    // screen-distance check, animation counter). For an event that is not
    // moving, jumping, locked or on a forced route, has the fixed move type,
    // no step animation and its page's standing pattern, all of that only adds 1 to
    // its stop counter. Installed as Game_Character.prototype.update (stock
    // MV has none there; Game_Event.update calls it), so plugins that wrap
    // Game_Event.update keep working. Every function involved must be MV's
    // own (source at install, identity per call); otherwise stock runs.
    var stockEv = {
        "Game_CharacterBase.prototype.update": "function(){if(this.isStopping()){this.updateStop();}if(this.isJumping()){this.updateJump();}elseif(this.isMoving()){this.updateMove();}this.updateAnimation();}",
        "Game_Event.prototype.updateStop": "function(){if(this._locked){this.resetStopCount();}Game_Character.prototype.updateStop.call(this);if(!this.isMoveRouteForcing()){this.updateSelfMovement();}}",
        "Game_Character.prototype.updateStop": "function(){Game_CharacterBase.prototype.updateStop.call(this);if(this._moveRouteForcing){this.updateRoutineMove();}}",
        "Game_CharacterBase.prototype.updateStop": "function(){this._stopCount++;}",
        "Game_Event.prototype.updateSelfMovement": "function(){if(!this._locked&&this.isNearTheScreen()&&this.checkStop(this.stopCountThreshold())){switch(this._moveType){case1:this.moveTypeRandom();break;case2:this.moveTypeTowardPlayer();break;case3:this.moveTypeCustom();break;}}}",
        "Game_CharacterBase.prototype.updateAnimation": "function(){this.updateAnimationCount();if(this._animationCount>=this.animationWait()){this.updatePattern();this._animationCount=0;}}",
        "Game_CharacterBase.prototype.updateAnimationCount": "function(){if(this.isMoving()&&this.hasWalkAnime()){this._animationCount+=1.5;}elseif(this.hasStepAnime()||!this.isOriginalPattern()){this._animationCount++;}}",
        "Game_CharacterBase.prototype.isStopping": "function(){return!this.isMoving()&&!this.isJumping();}",
        "Game_CharacterBase.prototype.isMoving": "function(){returnthis._realX!==this._x||this._realY!==this._y;}",
        "Game_CharacterBase.prototype.isJumping": "function(){returnthis._jumpCount>0;}",
        "Game_Character.prototype.isMoveRouteForcing": "function(){returnthis._moveRouteForcing;}",
        "Game_CharacterBase.prototype.hasStepAnime": "function(){returnthis._stepAnime;}",
        "Game_Event.prototype.isOriginalPattern": "function(){returnthis.pattern()===this._originalPattern;}",
        "Game_CharacterBase.prototype.pattern": "function(){returnthis._pattern<3?this._pattern:1;}",
        "Game_CharacterBase.prototype.isNearTheScreen": "function(){vargw=Graphics.width;vargh=Graphics.height;vartw=$gameMap.tileWidth();varth=$gameMap.tileHeight();varpx=this.scrolledX()*tw+tw/2-gw/2;varpy=this.scrolledY()*th+th/2-gh/2;returnpx>=-gw&&px<=gw&&py>=-gh&&py<=gh;}",
        "Game_CharacterBase.prototype.checkStop": "function(threshold){returnthis._stopCount>threshold;}",
        "Game_Event.prototype.stopCountThreshold": "function(){return30*(5-this.moveFrequency());}"
    };
    var evOk = typeof Game_Character !== 'undefined' && typeof Game_Event !== 'undefined' &&
        !Object.prototype.hasOwnProperty.call(Game_Character.prototype, 'update') && !window.__hrpgNoIdleEvents;
    var evFns = {};
    var evClasses = evOk ? {Game_CharacterBase: Game_CharacterBase, Game_Character: Game_Character, Game_Event: Game_Event} : {};
    // YEP_StopMapMovement wraps updateSelfMovement; its preventSelfMovement
    // returns true at once for the fixed move type, so for these events the
    // wrapped call does nothing either.
    var yepUsm = 'function(){if(this.preventSelfMovement())return;Yanfly.Stop.Game_Event_updateSelfMovement.call(this);}';
    var yepPrevent = 'function(){if(this._moveType===0)returntrue;if($gameTemp.isStopMapEventMovement())returntrue;if(Yanfly.Param.StopMsg&&$gameMessage.isBusy())returntrue;if(Yanfly.Param.StopEvent&&$gameMap.isEventRunQuick())returntrue;returnfalse;}';
    var loUsm = 'function(){if(!this._locked&&this.isNearTheScreen()&&!gSw(300)&&this.checkStop(this.stopCountThreshold())){switch(this._moveType){case1:this.moveTypeRandom();break;case2:this.moveTypeTowardPlayer();break;case3:this.moveTypeCustom();break;}}}';
    var f_prevent = null;
    if (evOk) Object.keys(stockEv).forEach(function(spec) {
        var parts = spec.split('.'), f = evClasses[parts[0]] && evClasses[parts[0]].prototype[parts[2]];
        var ok = srcLet(f) === stockEv[spec];
        if (!ok && spec === 'Game_Event.prototype.updateSelfMovement') {
            if (srcLet(f) === yepUsm && srcLet(Game_Event.prototype.preventSelfMovement) === yepPrevent) {
                ok = true; f_prevent = Game_Event.prototype.preventSelfMovement;
            } else if (srcLet(f) === loUsm) {
                ok = true;
            }
        }
        if (!ok) evOk = false;
        evFns[parts[0] + '.' + parts[2]] = f;
    });
    if (evOk) {
        var CB = Game_CharacterBase.prototype, GC = Game_Character.prototype, GE = Game_Event.prototype;
        var cbUpdate = CB.update;
        var f_updateStop = GE.updateStop, f_gcUpdateStop = GC.updateStop, f_cbUpdateStop = CB.updateStop,
            f_usm = GE.updateSelfMovement, f_anim = CB.updateAnimation, f_animCount = CB.updateAnimationCount,
            f_isStopping = CB.isStopping, f_isMoving = CB.isMoving, f_isJumping = CB.isJumping,
            f_forcing = GC.isMoveRouteForcing, f_step = CB.hasStepAnime, f_orig = GE.isOriginalPattern,
            f_pattern = CB.pattern, f_near = CB.isNearTheScreen, f_checkStop = CB.checkStop,
            f_threshold = GE.stopCountThreshold;
        var idleHits = 0, idleMiss = 0;
        var FLi = window.__hrpgFlags || (window.__hrpgFlags = {});
        function protoIdleValid() {
            return sameFn(CB.update, cbUpdate) && !FLi.noIdle &&
                sameFn(GE.updateSelfMovement, f_usm) && sameFn(GE.updateStop, f_updateStop) &&
                sameFn(CB.isStopping, f_isStopping) && sameFn(CB.isMoving, f_isMoving) &&
                sameFn(CB.isJumping, f_isJumping) && sameFn(CB.updateAnimation, f_anim) &&
                sameFn(CB.updateAnimationCount, f_animCount) && sameFn(GC.isMoveRouteForcing, f_forcing) &&
                sameFn(CB.hasStepAnime, f_step) && sameFn(GE.isOriginalPattern, f_orig) &&
                sameFn(CB.pattern, f_pattern) && sameFn(CB.isNearTheScreen, f_near) &&
                sameFn(CB.checkStop, f_checkStop) && sameFn(GE.stopCountThreshold, f_threshold) &&
                sameFn(GC.updateStop, f_gcUpdateStop) && sameFn(CB.updateStop, f_cbUpdateStop) &&
                (f_prevent === null || sameFn(GE.preventSelfMovement, f_prevent));
        }
        GC.update = function() {
            var base = Game_CharacterBase.prototype.update;
            if (base === cbUpdate && !FLi.noIdle && this.updateSelfMovement === f_usm && this.updateStop === f_updateStop &&
                    this._realX === this._x && this._realY === this._y && !(this._jumpCount > 0) &&
                    !this._locked && !this._moveRouteForcing && this._moveType === 0 && !this._stepAnime &&
                    this._pattern < 3 && this._pattern === this._originalPattern && this.isStopping === f_isStopping && this.isMoving === f_isMoving &&
                    this.isJumping === f_isJumping && this.updateAnimation === f_anim &&
                    this.updateAnimationCount === f_animCount && this.isMoveRouteForcing === f_forcing &&
                    this.hasStepAnime === f_step && this.isOriginalPattern === f_orig && this.pattern === f_pattern &&
                    this.isNearTheScreen === f_near && this.checkStop === f_checkStop &&
                    this.stopCountThreshold === f_threshold && GC.updateStop === f_gcUpdateStop &&
                    (f_prevent === null || this.preventSelfMovement === f_prevent) &&
                    CB.updateStop === f_cbUpdateStop &&
                    this._animationCount < this.animationWait()) {
                this._stopCount++;
                idleHits++;
                return;
            }
            idleMiss++;
            return base.call(this);
        };
        var gcUpdate = GC.update;
        // Also inline idle event checks directly into Game_Map.prototype.updateEvents
        // when updateEvents and Game_Event.prototype.update are stock (or Yanfly Core/ECP, SRD_CameraCore, MZ PluginCommonBase).
        var gmUpdSrc = srcLet(Game_Map.prototype.updateEvents);
        var gmUpdStock = gmUpdSrc === 'function(){this.events().forEach(function(event){event.update();});this._commonEvents.forEach(function(event){event.update();});}' ||
                         gmUpdSrc === 'function(){for(vareventofthis.events()){event.update();}for(varcommonEventofthis._commonEvents){commonEvent.update();}}' ||
                         gmUpdSrc === 'function(){vargroup=this.events();varlength=group.length;for(vari=0;i<length;++i){varev=group[i];if(ev)ev.update();}vargroup=this._commonEvents;varlength=group.length;for(vari=0;i<length;++i){varev=group[i];if(ev)ev.update();}}';
        var gmUpdPcb = gmUpdSrc === 'function(){_Game_Map_updateEvents.apply(this,arguments);this._dynamicEvents.forEach(interpreter=>interpreter.update());}';
        var geUpdSrc = srcLet(GE.update);
        var geStock = geUpdSrc === 'function(){Game_Character.prototype.update.call(this);this.checkEventTriggerAuto();this.updateParallel();}';
        var geSrdCam = geUpdSrc === 'function(){varlastScrolledX=this.scrolledX();varlastScrolledY=this.scrolledY();_Game_Event_update.apply(this,arguments);this.updateScroll(lastScrolledX,lastScrolledY);}' &&
            srcLet(GE.updateScroll) === 'function(lastScrolledX,lastScrolledY){if($gameScreen.focusEvent===this._eventId){Game_Character.prototype.updateScroll.apply(this,arguments);}}';
        var geYepEcp = geUpdSrc === 'function(){Yanfly.ECP.Game_Event_update.call(this);this.updateAlert();this.updateReturnPhase();}' &&
            typeof Yanfly !== 'undefined' && Yanfly.ECP &&
            srcLet(Yanfly.ECP.Game_Event_update) === 'function(){Game_Character.prototype.update.call(this);this.checkEventTriggerAuto();this.updateParallel();}' &&
            srcLet(GE.updateAlert) === 'function(){if(this._erased)return;this._alertLock--;if(this.alertConditions())this.activateAlert();if(this._alertPlayer)this._alertTimer--;}' &&
            srcLet(GE.alertConditions) === 'function(){return(this._chasePlayer||this._fleePlayer)&&!this._alertPlayer;}' &&
            srcLet(GE.updateReturnPhase) === 'function(){if(this._returnPhase)this._returnFrames--;}';
        var trigStock = srcLet(GE.checkEventTriggerAuto) === 'function(){if(this._trigger===3){this.start();}}';
        var parStock = srcLet(GE.updateParallel) === 'function(){if(this._interpreter){if(!this._interpreter.isRunning()){this._interpreter.setup(this.list(),this._eventId);}this._interpreter.update();}}';
        var GCE = typeof Game_CommonEvent === 'function' ? Game_CommonEvent.prototype : null;
        var ceUpdStock = GCE &&
            srcLet(GCE.update) === 'function(){if(this._interpreter){if(!this._interpreter.isRunning()){this._interpreter.setup(this.list());}this._interpreter.update();}}' &&
            srcLet(GCE.list) === 'function(){returnthis.event().list;}' &&
            srcLet(GCE.event) === 'function(){return$dataCommonEvents[this._commonEventId];}' &&
            srcLet(GI.isRunning) === 'function(){return!!this._list;}';
        var f_ceUpdate = ceUpdStock ? GCE.update : null, f_ceList = ceUpdStock ? GCE.list : null,
            f_ceEvent = ceUpdStock ? GCE.event : null, f_giRunning = ceUpdStock ? GI.isRunning : null;
        if (eventsIsStock && (gmUpdStock || gmUpdPcb) && (geStock || geYepEcp || geSrdCam) && trigStock && parStock) {
            var f_geUpdate = GE.update, f_trig = GE.checkEventTriggerAuto, f_par = GE.updateParallel;
            var f_alert = geYepEcp ? GE.updateAlert : null, f_alertCond = geYepEcp ? GE.alertConditions : null, f_ret = geYepEcp ? GE.updateReturnPhase : null;
            var f_updScroll = geSrdCam ? GE.updateScroll : null;
            var animInlineStock =
                srcLet(CB.animationWait) === 'function(){return(9-this.realMoveSpeed())*3;}' &&
                srcLet(CB.realMoveSpeed) === 'function(){returnthis._moveSpeed+(this.isDashing()?1:0);}' &&
                srcLet(CB.isDashing) === 'function(){returnfalse;}' &&
                srcLet(CB.updatePattern) === 'function(){if(!this.hasStepAnime()&&this._stopCount>0){this.resetPattern();}else{this._pattern=(this._pattern+1)%this.maxPattern();}}' &&
                srcLet(CB.maxPattern) === 'function(){return4;}';
            // A stepping event always advances its frame and never runs
            // resetPattern. Only the non-stepping path needs that guard.
            var resetInlineStock =
                srcLet(CB.resetPattern) === 'function(){this.setPattern(this._originalPattern);}' &&
                srcLet(CB.setPattern) === 'function(pattern){this._pattern=pattern;}';
            var f_animWait = CB.animationWait, f_realSpd = CB.realMoveSpeed, f_isDash = CB.isDashing,
                f_updPat = CB.updatePattern, f_maxPat = CB.maxPattern;
            function canCycleStandingEvent(ev) {
                return ev.animationWait === f_animWait && ev.realMoveSpeed === f_realSpd &&
                    ev.isDashing === f_isDash && ev.updatePattern === f_updPat &&
                    ev.maxPattern === f_maxPat && ev.hasStepAnime === f_step &&
                    ev.updateAnimation === f_anim && ev.updateAnimationCount === f_animCount &&
                    ev.updateStop === f_updateStop && ev.updateSelfMovement === f_usm &&
                    ev.isStopping === f_isStopping && ev.isMoving === f_isMoving &&
                    ev.isJumping === f_isJumping && ev.isMoveRouteForcing === f_forcing &&
                    ev.checkEventTriggerAuto === f_trig && ev.updateParallel === f_par &&
                    f_prevent && ev.preventSelfMovement === f_prevent &&
                    (!geYepEcp || (ev.updateAlert === f_alert && ev.alertConditions === f_alertCond &&
                        ev.updateReturnPhase === f_ret));
            }
            // Active-event partition: completely inert fixed events (stopCount>=2,
            // no movement/route/stepAnime/interpreter/auto-trigger/chase/flee/alert)
            // are removed from the per-tick scan list and woken on any mutating method.
            // Stored in a WeakMap/WeakSet so Game_Map and Game_Event gain zero own properties.
            var activeMap = typeof WeakMap === 'function' && typeof WeakSet === 'function' ? new WeakMap() : null;
            function wakeEvent(ev) {
                if (!activeMap || !ev || typeof $gameMap === 'undefined' || !$gameMap) return;
                var st = activeMap.get($gameMap);
                if (st && st.inert.has(ev)) {
                    st.inert.delete(ev);
                    st.active.push(ev);
                }
            }
            if (activeMap) {
                var hookWake = function(proto, names) {
                    if (!proto) return;
                    for (var hi = 0; hi < names.length; hi++) {
                        var hk = names[hi], horig = proto[hk];
                        if (typeof horig !== 'function') continue;
                        (function(fn, key) {
                            proto[key] = function() {
                                if (this && this.constructor === Game_Event) wakeEvent(this);
                                return fn.apply(this, arguments);
                            };
                        })(horig, hk);
                    }
                };
                // Do not wrap 'refresh': stock Game_Event.refresh() only mutates
                // an event by calling setupPage() (already hooked here), and
                // wrapping refresh() both broke applyIncrementalMapRefresh's
                // stock check and woke every inert event on every map refresh.
                hookWake(GE, ['setupPage', 'start', 'erase', 'lock', 'unlock',
                    'setAlertLock', 'chasePlayer', 'fleePlayer', 'activateAlert', 'returnToOrigin']);
                hookWake(GC, ['forceMoveRoute', 'setMoveRoute']);
                hookWake(CB, ['setPosition', 'locate', 'jump', 'moveStraight', 'moveDiagonally',
                    'setStepAnime', 'setMoveType', 'setMoveSpeed', 'setPattern', 'setDirection', 'setPriorityType']);
                // Refresh our saved references if any hooked method was one of them.
                f_geUpdate = GE.update;
            }
            var origGmUpdateEvents = Game_Map.prototype.updateEvents;
            Game_Map.prototype.updateEvents = function() {
                if (FLi.noIdle || !protoIdleValid() || !sameFn(GC.update, gcUpdate) || !sameFn(GE.update, f_geUpdate) ||
                    !sameFn(GE.checkEventTriggerAuto, f_trig) || !sameFn(GE.updateParallel, f_par) ||
                    (geYepEcp && (!sameFn(GE.updateAlert, f_alert) || !sameFn(GE.alertConditions, f_alertCond) || !sameFn(GE.updateReturnPhase, f_ret))) ||
                    (geSrdCam && !sameFn(GE.updateScroll, f_updScroll))) {
                    return origGmUpdateEvents.call(this);
                }
                var evs = this._events;
                var focusId = geSrdCam && typeof $gameScreen !== 'undefined' && $gameScreen ? $gameScreen.focusEvent : -1;
                var checkEvMemo = sync.checkEvMemo;
                var canStepInline = animInlineStock && sameFn(CB.animationWait, f_animWait) &&
                    sameFn(CB.realMoveSpeed, f_realSpd) && sameFn(CB.isDashing, f_isDash) &&
                    sameFn(CB.updatePattern, f_updPat) && sameFn(CB.maxPattern, f_maxPat);
                var st = null, list = evs, useActive = activeMap && !FLi.noActiveEvents && !geSrdCam;
                if (useActive) {
                    st = activeMap.get(this);
                    if (!st || st.evs !== evs || st.len !== evs.length) {
                        var act = [];
                        for (var ai = 0, al = evs.length; ai < al; ai++) {
                            if (evs[ai]) act.push(evs[ai]);
                        }
                        st = { evs: evs, len: evs.length, active: act, inert: new WeakSet() };
                        activeMap.set(this, st);
                    }
                    list = st.active;
                }
                for (var i = 0; i < list.length; i++) {
                    var ev = list[i];
                    if (!ev) continue;
                    if (ev.constructor === Game_Event && sameFn(ev.update, f_geUpdate) && ev._trigger !== 3 &&
                        ev._moveType === 0 && ev._realX === ev._x && ev._realY === ev._y &&
                        !(ev._jumpCount > 0) && !ev._locked && !ev._moveRouteForcing &&
                        (!geSrdCam || ev._eventId !== focusId) &&
                        (!geYepEcp || (!ev._chasePlayer && !ev._fleePlayer && !ev._alertPlayer && !ev._returnPhase))) {
                        var evInterp = ev._interpreter;
                        var interpOk = !evInterp || (checkEvMemo && !evInterp._list && !evInterp._childInterpreter &&
                            !(evInterp._waitCount > 0) && !evInterp._waitMode && checkEvMemo(evInterp, ev.list()));
                        if (interpOk) {
                            if (!ev._stepAnime && ev._pattern < 3 && ev._pattern === ev._originalPattern && ev._animationCount === 0) {
                                ev._stopCount++;
                                if (geYepEcp && !ev._erased) ev._alertLock--;
                                idleHits++;
                                if (useActive && !evInterp && ev._stopCount >= 2 && (!geYepEcp || ev._alertLock <= 0)) {
                                    st.inert.add(ev);
                                    var lastEv = list.pop();
                                    if (i < list.length) { list[i] = lastEv; i--; }
                                }
                                continue;
                            }
                            if (canStepInline && (resetInlineStock || (ev._stepAnime && !evInterp &&
                                !geSrdCam && canCycleStandingEvent(ev)))) {
                                ev._stopCount++;
                                if (ev._stepAnime || (ev._pattern < 3 ? ev._pattern : 1) !== ev._originalPattern) {
                                    ev._animationCount++;
                                }
                                if (ev._animationCount >= (9 - ev._moveSpeed) * 3) {
                                    if (!ev._stepAnime && ev._stopCount > 0) ev._pattern = ev._originalPattern;
                                    else ev._pattern = (ev._pattern + 1) % 4;
                                    ev._animationCount = 0;
                                }
                                if (geYepEcp && !ev._erased) ev._alertLock--;
                                idleHits++;
                                continue;
                            }
                        }
                    }
                    ev.update();
                }
                var ces = this._commonEvents, cn = ces.length;
                var ceInline = ceUpdStock && sameFn(GCE.update, f_ceUpdate) && sameFn(GCE.list, f_ceList) &&
                    sameFn(GCE.event, f_ceEvent) && sameFn(GI.isRunning, f_giRunning);
                if (ceInline) {
                    var dce = $dataCommonEvents;
                    var checkCeMemo = sync.checkCeMemo;
                    for (var j = 0; j < cn; j++) {
                        var ce = ces[j];
                        if (!ce) continue;
                        var interp = ce._interpreter;
                        if (interp) {
                            if (!interp._list) {
                                var clist = dce[ce._commonEventId].list;
                                if (checkCeMemo && !interp._childInterpreter && !(interp._waitCount > 0) && !interp._waitMode &&
                                    checkCeMemo(clist)) {
                                    continue;
                                }
                                interp.setup(clist);
                            }
                            interp.update();
                        }
                    }
                } else {
                    for (var j2 = 0; j2 < cn; j2++) {
                        var ce2 = ces[j2];
                        if (ce2) ce2.update();
                    }
                }
                if (gmUpdPcb && this._dynamicEvents) {
                    var dyn = this._dynamicEvents;
                    for (var d = 0; d < dyn.length; d++) dyn[d].update();
                }
            };
        }
        window.__hrpgIdleEventStats = function() { return {idle: idleHits, full: idleMiss}; };
        console.log('[logic-fast] idle event update on (inlined=' + (eventsIsStock && (gmUpdStock || gmUpdPcb) && (geStock || geYepEcp || geSrdCam)) + ')');
    }

    // Stale caches in saves. Runtime builds from November 2026 kept event
    // memos and the spatial grid as own properties of $gameMap, its events
    // and interpreters, so MV wrote them into save files (a Fear & Hunger 2
    // save: 470 KB of the 1.8 MB), and builds up to 0.7.5 kept VE_BasicModule
    // page notes with a copy of the page's command list on each event (another
    // 40 KB per noted event). Nothing reads these names any more, but a
    // loaded save keeps them and writes them back at every save and crash
    // rescue snapshot. Set them to undefined after a load: the object keeps
    // its shape (no delete, see issue 50) and JSON leaves undefined out.
    if (typeof DataManager !== 'undefined' && typeof DataManager.extractSaveContents === 'function' &&
        !DataManager.__hrpgStaleScrub) {
        DataManager.__hrpgStaleScrub = true;
        var STALE_KEYS = ['_hrpgMemo', '_hrpgSegMemo', '_hrpgGrid', '_hrpgGMap', '_hrpgGGen', '_hrpgGKey',
            '_hrpgGridOob', '_hrpgGW', '_hrpgGH', '_hrpgGEvs', '_hrpgGLen', '_hrpgGTick', '_hrpgGridGen',
            '__hrpgPnList', '__hrpgPnVal'];
        var scrubStale = function(o) {
            if (!o || typeof o !== 'object') return 0;
            var n = 0;
            for (var k = 0; k < STALE_KEYS.length; k++) {
                if (o[STALE_KEYS[k]] !== undefined && Object.prototype.hasOwnProperty.call(o, STALE_KEYS[k])) {
                    o[STALE_KEYS[k]] = undefined;
                    n++;
                }
            }
            return n;
        };
        var scrubInterp = function(it) {
            var n = 0;
            for (var d = 0; it && d < 64; d++) { n += scrubStale(it); it = it._childInterpreter; }
            return n;
        };
        var origExtract = DataManager.extractSaveContents;
        DataManager.extractSaveContents = function(contents) {
            var r = origExtract.apply(this, arguments);
            try {
                var gm = typeof $gameMap !== 'undefined' ? $gameMap : null, n = 0;
                if (gm) {
                    n += scrubStale(gm) + scrubInterp(gm._interpreter);
                    var evs = gm._events, ces = gm._commonEvents, i;
                    if (evs) for (i = 0; i < evs.length; i++) if (evs[i]) n += scrubStale(evs[i]) + scrubInterp(evs[i]._interpreter);
                    if (ces) for (i = 0; i < ces.length; i++) if (ces[i]) n += scrubStale(ces[i]) + scrubInterp(ces[i]._interpreter);
                }
                if (typeof $gamePlayer !== 'undefined') n += scrubStale($gamePlayer);
                if (n) console.log('[logic-fast] dropped ' + n + ' stale cache fields from the loaded save');
            } catch (e) {}
            return r;
        };
    }

    // Native single-pass C++ JsonEx.stringify + non-deleting fast JsonEx.parse
    // (both MV @c/@r/@a and MZ @ formats). Eliminates MV's 4-pass live-object
    // mutation + delete (which de-optimizes $game* objects into V8 dictionary
    // mode) and Object.setPrototypeOf de-opts on load.
    if (typeof JsonEx !== 'undefined' && typeof JsonEx.stringify === 'function' &&
        !window.__hrpgNoNativeJsonEx && !JsonEx.__hrpgFastInstalled) {
        var jeStrSrc = srcLet(JsonEx.stringify);
        var jeEncSrc = srcLet(JsonEx._encode);
        var jeParseSrc = srcLet(JsonEx.parse);
        var jeDecSrc = srcLet(JsonEx._decode);
        var isMvJe = jeStrSrc === 'function(object){varcircular=[];JsonEx._id=1;varjson=JSON.stringify(this._encode(object,circular,0));this._cleanMetadata(object);this._restoreCircularReference(circular);returnjson;}' &&
            jeEncSrc.indexOf("value['@c']=JsonEx._generateId()") !== -1;
        var isMzJe = jeStrSrc === 'function(object){returnJSON.stringify(this._encode(object,0));}' &&
            (jeEncSrc.indexOf('value["@"]=constructorName') !== -1 || jeEncSrc.indexOf("value['@']=constructorName") !== -1);
        if (!isMvJe && !isMzJe) {
            console.log('[logic-fast] JsonEx not stock, native stringify off (' + jeStrSrc.length + '/' + jeEncSrc.length + ')');
        }
        if (isMvJe || isMzJe) {
            JsonEx.__hrpgFastInstalled = true;
            if (typeof window.__hrpgJsonExStringify === 'function') {
                var origJsonExStringify = JsonEx.stringify;
                JsonEx.stringify = function(object) {
                    if (!window.__hrpgNoNativeJsonEx && object && typeof object === 'object') {
                        var res = window.__hrpgJsonExStringify(object, isMvJe, this.maxDepth || 100);
                        if (typeof res === 'string') return res;
                    }
                    return origJsonExStringify.call(this, object);
                };
                console.log('[logic-fast] native C++ JsonEx.stringify on (' + (isMvJe ? 'MV' : 'MZ') + ')');
            }
            var isMvParse = isMvJe &&
                jeParseSrc === 'function(json){varcircular=[];varregistry={};varcontents=this._decode(JSON.parse(json),circular,registry);this._cleanMetadata(contents);this._linkCircularReference(contents,circular,registry);returncontents;}' &&
                jeDecSrc.indexOf("value[key]['@a']") !== -1 && jeDecSrc.indexOf("value[key]['@r']") !== -1;
            var isMzParse = isMzJe &&
                jeParseSrc === 'function(json){returnthis._decode(JSON.parse(json));}' &&
                (jeDecSrc.indexOf('value["@"]') !== -1 || jeDecSrc.indexOf("value['@']") !== -1);
            // Revived save objects must stay fast V8 objects. Copying the
            // saved properties with a computed key (dst[k] = ...) turns an
            // object into a dictionary (hash table) object after about a
            // dozen properties. A Game_Event has ~80, so after a load every
            // event, the player and the map were dictionary objects and map
            // logic ran ~1.8x slower per event (issue 50: Noelle Does Her
            // Best! map 3, 60 fps on a new game, 30-49 after a load or crash
            // rescue resume). One compiled builder per class and key list
            // stores the properties by name, in the saved order, the way a
            // constructor does. Hash-like plain objects (self switch tables,
            // id-keyed maps) keep the keyed copy.
            var shapeBuilders = new Map(), shapeBuilderCount = 0, shapeBuilderOff = false;
            var shapeIdentRe = /^[A-Za-z_$][\w$]*$/;
            var shapeBuilderFor = function(cls, keys, plain) {
                if (shapeBuilderOff || keys.length === 0 || keys.length > 120) return null;
                if (plain && keys.length < 8) return null;   // small: already fast
                var sig = cls + '|' + keys.join('\u0001');
                var b = shapeBuilders.get(sig);
                if (b !== undefined) return b;
                b = null;
                var ok = true;
                for (var i = 0; i < keys.length && ok; i++) {
                    var key = keys[i];
                    if (key === '__proto__' || /^(0|[1-9][0-9]*)$/.test(key)) ok = false;
                    else if (plain && !shapeIdentRe.test(key)) ok = false;
                }
                if (ok && shapeBuilderCount < 4096) {
                    var body = '';
                    for (var j = 0; j < keys.length; j++) {
                        var q = JSON.stringify(keys[j]);
                        body += 'd[' + q + ']=f(o[' + q + '],d,' + q + ');';
                    }
                    try { b = new Function('d', 'o', 'f', body); ++shapeBuilderCount; }
                    catch (e) { b = null; }
                    if (shapeBuilderCount >= 4096) console.log('[logic-fast] JsonEx shape builder cap reached');
                }
                shapeBuilders.set(sig, b);
                return b;
            };
            if (window.__hrpgNoShapeBuilders) shapeBuilderOff = true;
            if (isMvParse) {
                var origJsonExParseMv = JsonEx.parse;
                var decodeMvNode = function(val, circular, registry) {
                    if (!val || typeof val !== 'object') return val;
                    if (Array.isArray(val)) {
                        for (var i = 0, n = val.length; i < n; i++) {
                            var el = val[i];
                            if (el && typeof el === 'object') {
                                if (el['@a']) {
                                    var body = el['@a'];
                                    if (el['@c'] !== undefined) registry[el['@c']] = body;
                                    val[i] = decodeMvNode(body, circular, registry);
                                } else if (el['@r'] !== undefined) {
                                    circular.push([i, val, el['@r']]);
                                } else {
                                    val[i] = decodeMvNode(el, circular, registry);
                                }
                            }
                        }
                        return val;
                    }
                    var cid = val['@c'];
                    var ctorName = val['@'];
                    var ctor = ctorName ? window[ctorName] : null;
                    var dst = (ctor && ctor.prototype) ? Object.create(ctor.prototype) : {};
                    if (cid !== undefined) registry[cid] = dst;
                    var mvKeys = [];
                    for (var kk in val) {
                        if (kk !== '@' && kk !== '@c' && Object.prototype.hasOwnProperty.call(val, kk)) mvKeys.push(kk);
                    }
                    var mvBuild = shapeBuilderFor((ctor && ctor.prototype) ? ctorName : '', mvKeys, !(ctor && ctor.prototype));
                    if (mvBuild) {
                        mvBuild(dst, val, function(child, d, key) {
                            if (!child || typeof child !== 'object') return child;
                            if (child['@a']) {
                                var abody2 = child['@a'];
                                if (child['@c'] !== undefined) registry[child['@c']] = abody2;
                                return decodeMvNode(abody2, circular, registry);
                            }
                            if (child['@r'] !== undefined) { circular.push([key, d, child['@r']]); return null; }
                            return decodeMvNode(child, circular, registry);
                        });
                        return dst;
                    }
                    for (var k in val) {
                        if (k === '@' || k === '@c' || !Object.prototype.hasOwnProperty.call(val, k)) continue;
                        var child = val[k];
                        if (child && typeof child === 'object') {
                            if (child['@a']) {
                                var abody = child['@a'];
                                if (child['@c'] !== undefined) registry[child['@c']] = abody;
                                dst[k] = decodeMvNode(abody, circular, registry);
                            } else if (child['@r'] !== undefined) {
                                circular.push([k, dst, child['@r']]);
                                dst[k] = null;
                            } else {
                                dst[k] = decodeMvNode(child, circular, registry);
                            }
                        } else {
                            dst[k] = child;
                        }
                    }
                    return dst;
                };
                JsonEx.parse = function(json) {
                    if (window.__hrpgNoNativeJsonEx) return origJsonExParseMv.call(this, json);
                    var raw = JSON.parse(json);
                    if (!raw || typeof raw !== 'object') return raw;
                    var circular = [];
                    var registry = Object.create(null);
                    var out;
                    if (raw['@a']) {
                        var rbody = raw['@a'];
                        if (raw['@c'] !== undefined) registry[raw['@c']] = rbody;
                        out = decodeMvNode(rbody, circular, registry);
                    } else {
                        out = decodeMvNode(raw, circular, registry);
                    }
                    for (var c = 0, cn = circular.length; c < cn; c++) {
                        var rec = circular[c];
                        rec[1][rec[0]] = registry[rec[2]];
                    }
                    return out;
                };
                console.log('[logic-fast] non-deleting fast JsonEx.parse on (MV)');
            } else if (isMzParse) {
                var origJsonExParseMz = JsonEx.parse;
                var mzChild = function(child) {
                    return (child && typeof child === 'object') ? decodeMzNode(child) : child;
                };
                var decodeMzNode = function(val) {
                    if (!val || typeof val !== 'object') return val;
                    if (Array.isArray(val)) {
                        for (var i = 0, n = val.length; i < n; i++) {
                            var el = val[i];
                            if (el && typeof el === 'object') val[i] = decodeMzNode(el);
                        }
                        return val;
                    }
                    var ctorName = val['@'];
                    if (ctorName) {
                        var ctor = window[ctorName];
                        if (ctor && ctor.prototype) {
                            var dst = Object.create(ctor.prototype);
                            var mzKeys = [];
                            for (var kk in val) {
                                if (kk !== '@' && Object.prototype.hasOwnProperty.call(val, kk)) mzKeys.push(kk);
                            }
                            var mzBuild = shapeBuilderFor(ctorName, mzKeys, false);
                            if (mzBuild) {
                                mzBuild(dst, val, mzChild);
                                return dst;
                            }
                            for (var k in val) {
                                if (k === '@' || !Object.prototype.hasOwnProperty.call(val, k)) continue;
                                var child = val[k];
                                dst[k] = (child && typeof child === 'object') ? decodeMzNode(child) : child;
                            }
                            return dst;
                        }
                    }
                    for (var k2 in val) {
                        if (!Object.prototype.hasOwnProperty.call(val, k2)) continue;
                        var ch2 = val[k2];
                        if (ch2 && typeof ch2 === 'object') val[k2] = decodeMzNode(ch2);
                    }
                    return val;
                };
                JsonEx.parse = function(json) {
                    if (window.__hrpgNoNativeJsonEx) return origJsonExParseMz.call(this, json);
                    var raw = JSON.parse(json);
                    return (raw && typeof raw === 'object') ? decodeMzNode(raw) : raw;
                };
                console.log('[logic-fast] non-deleting fast JsonEx.parse on (MZ)');
            }
        }
        if (typeof JsonEx.makeDeepCopy === 'function' &&
            srcLet(JsonEx.makeDeepCopy) === 'function(object){returnthis.parse(this.stringify(object));}') {
            var origMakeDeepCopy = JsonEx.makeDeepCopy;
            var curJeStr = JsonEx.stringify, curJeParse = JsonEx.parse;
            JsonEx.makeDeepCopy = function(object) {
                if (object !== null && typeof object === 'object' &&
                    Object.getPrototypeOf(object) === Object.prototype &&
                    this.stringify === curJeStr && this.parse === curJeParse) {
                    var empty = true;
                    for (var k in object) {
                        if (Object.prototype.hasOwnProperty.call(object, k)) { empty = false; break; }
                    }
                    if (empty) return {};
                }
                return origMakeDeepCopy.call(this, object);
            };
            console.log('[logic-fast] fast empty-object JsonEx.makeDeepCopy on');
        }
    }

    // Window palette reads consume exactly one pixel. The native scalar
    // helper follows the same getImageData path without creating an array.
    var stockGetPixel = "function(x,y){vardata=this._context.getImageData(x,y,1,1).data;varresult='#';for(vari=0;i<3;i++){result+=data[i].toString(16).padZero(2);}returnresult;}";
    if (typeof Bitmap !== 'undefined' && srcLet(Bitmap.prototype.getPixel) === stockGetPixel &&
        srcLet(String.prototype.padZero) === "function(length){vars=this;while(s.length<length){s='0'+s;}returns;}") {
        var originalPixel = Bitmap.prototype.getPixel;
        var nativeImageData = null;
        Bitmap.prototype.getPixel = function(x, y) {
            var context = this._context;
            if (context && typeof context.__hrpgReadRGB === 'function' &&
                typeof x === 'number' && typeof y === 'number') {
                if (!nativeImageData && typeof context.getImageData === 'function' &&
                    Function.prototype.toString.call(context.getImageData).indexOf('[native code]') >= 0)
                    nativeImageData = context.getImageData;
                if (nativeImageData && context.getImageData === nativeImageData) {
                    var rgb = context.__hrpgReadRGB(x, y);
                    if (rgb >= 0) return '#' + (rgb + 0x1000000).toString(16).slice(1);
                }
            }
            return originalPixel.call(this, x, y);
        };
        console.log('[logic-fast] scalar MV palette reads on');
    }
    // MZ asks for the colour of every actor name and HP value on every frame
    // and reads it out of the window picture each time. The answer is kept
    // until the picture is another one or was drawn on (dirtyId).
    if (typeof ColorManager !== 'undefined' && !window.__hrpgNoTextColorCache && typeof Bitmap !== 'undefined' &&
        srcLet(ColorManager.textColor) === 'function(n){varpx=96+(n%8)*12+6;varpy=144+Math.floor(n/8)*12+6;returnthis._windowskin.getPixel(px,py);}' &&
        srcLet(Bitmap.prototype.getPixel).replace(/"/g, "'") === stockGetPixel.replace('this._context', 'this.context')) {
        var stockTextColor = ColorManager.textColor, mzGetPixel = Bitmap.prototype.getPixel;
        var colorSkin = null, colorBase = null, colorDirty = -1, colors = [];
        ColorManager.textColor = function(n) {
            var skin = this._windowskin, base = skin && skin._baseTexture;
            if (!base || typeof base.dirtyId !== 'number' || !(n >= 0 && n < 32 && n === (n | 0)) ||
                !skin.isReady() || skin.getPixel !== mzGetPixel) return stockTextColor.apply(this, arguments);
            if (skin !== colorSkin || base !== colorBase || base.dirtyId !== colorDirty) {
                colorSkin = skin; colorBase = base; colorDirty = base.dirtyId; colors = [];
            }
            return colors[n] || (colors[n] = stockTextColor.call(this, n));
        };
        console.log('[logic-fast] MZ text colour cache on');
    }
    // An MZ gauge draws its bar and both texts again on every frame of its
    // animation, a time gauge on every frame of the battle, although the bar
    // only grows by whole pixels. While the animation runs, a redraw with the
    // same bar, texts, fonts and colours as the frame before is left out.
    if (typeof Sprite_Gauge === 'function' && !window.__hrpgNoGaugeSkip && Utils.RPGMAKER_NAME === 'MZ') {
        var GP = Sprite_Gauge.prototype, gaugeWant = {
            redraw: "function(){this.bitmap.clear();varcurrentValue=this.currentValue();if(!isNaN(currentValue)){this.drawGauge();if(this._statusType!=='time'){this.drawLabel();if(this.isValid()){this.drawValue();}}}}",
            drawGauge: "function(){vargaugeX=this.gaugeX();vargaugeY=this.textHeight()-this.gaugeHeight();vargaugewidth=this.bitmapWidth()-gaugeX;vargaugeHeight=this.gaugeHeight();this.drawGaugeRect(gaugeX,gaugeY,gaugewidth,gaugeHeight);}",
            drawGaugeRect: "function(x,y,width,height){varrate=this.gaugeRate();varfillW=Math.floor((width-2)*rate);varfillH=height-2;varcolor0=this.gaugeBackColor();varcolor1=this.gaugeColor1();varcolor2=this.gaugeColor2();this.bitmap.fillRect(x,y,width,height,color0);this.bitmap.gradientFillRect(x+1,y+1,fillW,fillH,color1,color2);}",
            gaugeX: "function(){if(this._statusType==='time'){return0;}else{returnthis.measureLabelWidth()+6;}}",
            measureLabelWidth: "function(){this.setupLabelFont();varlabels=[TextManager.hpA,TextManager.mpA,TextManager.tpA];varwidths=labels.map(str=>this.bitmap.measureTextWidth(str));returnMath.ceil(Math.max(...widths));}",
            drawLabel: "function(){varlabel=this.label();varx=this.labelOutlineWidth()/2;vary=this.labelY();varwidth=this.bitmapWidth();varheight=this.textHeight();this.setupLabelFont();this.bitmap.paintOpacity=this.labelOpacity();this.bitmap.drawText(label,x,y,width,height,'left');this.bitmap.paintOpacity=255;}",
            setupLabelFont: "function(){this.bitmap.fontFace=this.labelFontFace();this.bitmap.fontSize=this.labelFontSize();this.bitmap.textColor=this.labelColor();this.bitmap.outlineColor=this.labelOutlineColor();this.bitmap.outlineWidth=this.labelOutlineWidth();}",
            drawValue: "function(){varcurrentValue=this.currentValue();varwidth=this.bitmapWidth();varheight=this.textHeight();this.setupValueFont();this.bitmap.drawText(currentValue,0,0,width,height,'right');}",
            setupValueFont: "function(){this.bitmap.fontFace=this.valueFontFace();this.bitmap.fontSize=this.valueFontSize();this.bitmap.textColor=this.valueColor();this.bitmap.outlineColor=this.valueOutlineColor();this.bitmap.outlineWidth=this.valueOutlineWidth();}"
        }, gaugeStock = {}, gaugeNames = Object.keys(gaugeWant);
        if (gaugeNames.every(function(k) {
            gaugeStock[k] = GP[k];
            var now = srcLet(GP[k]).replace(/"/g, "'"), want = gaugeWant[k];
            // MZ 1.0 to 1.3: the bitmap's height for the text's, other label widths.
            return now === want || now === want.replace(/this\.textHeight\(\)/g, 'this.bitmapHeight()') ||
                k === 'measureLabelWidth' && (now === want.replace('Math.ceil(Math.max(...widths))', 'Math.max(...widths)') ||
                    now === 'function(){this.setupLabelFont();returnthis.bitmap.measureTextWidth(this.label());}');
        })) {
            var gaugeRedraw = GP.redraw, gaugeNow = [];
            GP.redraw = function() {
                var b = this.bitmap, old = this._hrpgGauge, frame = Graphics.frameCount, i, v = gaugeNow;
                // Not part of a running animation: draw as always.
                if (!old || !(frame - old.frame >= 0 && frame - old.frame <= 1) || !b || !b._baseTexture) {
                    gaugeRedraw.apply(this, arguments);
                    if (!old) {
                        for (i = 1; i < gaugeNames.length; i++) if (this[gaugeNames[i]] !== gaugeStock[gaugeNames[i]]) return;
                        old = this._hrpgGauge = { frame: 0, bitmap: null, dirty: -1, key: [] };
                    }
                    old.frame = frame; old.bitmap = null; old.key.length = 0;
                    return;
                }
                var value = this.currentValue(), valid = this.isValid(), time = this._statusType === 'time', n = 0;
                // The label width only depends on what is compared below.
                v[n++] = this._statusType; v[n++] = valid;
                v[n++] = TextManager.hpA; v[n++] = TextManager.mpA; v[n++] = TextManager.tpA;
                v[n++] = this.labelFontFace(); v[n++] = this.labelFontSize(); v[n++] = this.labelOutlineWidth();
                v[n++] = b.fontBold; v[n++] = b.fontItalic;
                v[n++] = this.bitmapWidth(); v[n++] = this.bitmapHeight(); v[n++] = this.gaugeHeight();
                v[n++] = this.textHeight ? this.textHeight() : 0; v[n++] = this.label();
                var x = 0, fresh = old.key;
                if (!time) {
                    for (i = 0; i < n && fresh[i] === v[i]; i++);
                    x = i === n ? old.x : this.gaugeX();
                }
                old.x = x;
                v[n++] = Math.floor((this.bitmapWidth() - x - 2) * this.gaugeRate());
                v[n++] = value !== value; v[n++] = time ? 0 : value;
                v[n++] = this.gaugeBackColor(); v[n++] = this.gaugeColor1(); v[n++] = this.gaugeColor2();
                if (!time) {
                    v[n++] = this.labelY(); v[n++] = this.labelOpacity();
                    v[n++] = this.labelColor(); v[n++] = this.labelOutlineColor();
                    v[n++] = this.valueFontFace(); v[n++] = this.valueFontSize(); v[n++] = this.valueColor();
                    v[n++] = this.valueOutlineColor(); v[n++] = this.valueOutlineWidth();
                }
                var same = old.bitmap === b && old.dirty === b._baseTexture.dirtyId && fresh.length === n;
                for (i = 0; i < n; i++) if (fresh[i] !== v[i]) { fresh[i] = v[i]; same = false; }
                fresh.length = n;
                old.frame = frame;
                if (same) return;
                gaugeRedraw.apply(this, arguments);
                old.bitmap = b; old.dirty = b._baseTexture.dirtyId;
            };
            console.log('[logic-fast] MZ gauges redraw only what changed');
        }
    }

    // Keep the YEP wrapper's own position rounding. Fuse only the exact
    // stock text sequence, and honor plugins overriding either drawing pass.
    if (typeof Bitmap !== 'undefined') {
        var textOwner = Bitmap.prototype, textKey = 'drawText';
        if (typeof Yanfly !== 'undefined' && Yanfly && Yanfly.Core &&
            srcLet(textOwner.drawText) === 'function(text,x,y,mW,l,align){x=Math.floor(x);y=Math.floor(y);if(mW<0)mW=0;mW=Math.floor(mW);l=Math.floor(l);Yanfly.Core.Bitmap_drawText.call(this,text,x,y,mW,l,align);}') {
            textOwner = Yanfly.Core;
            textKey = 'Bitmap_drawText';
        }
        var drawStock = textOwner[textKey];
        var outlineStock = Bitmap.prototype._drawTextOutline, bodyStock = Bitmap.prototype._drawTextBody;
        if (srcLet(drawStock) === "function(text,x,y,maxWidth,lineHeight,align){if(text!==undefined){vartx=x;varty=y+lineHeight-(lineHeight-this.fontSize*0.7)/2;varcontext=this._context;varalpha=context.globalAlpha;maxWidth=maxWidth||0xffffffff;if(align==='center'){tx+=maxWidth/2;}if(align==='right'){tx+=maxWidth;}context.save();context.font=this._makeFontNameText();context.textAlign=align;context.textBaseline='alphabetic';context.globalAlpha=1;this._drawTextOutline(text,tx,ty,maxWidth);context.globalAlpha=alpha;this._drawTextBody(text,tx,ty,maxWidth);context.restore();this._setDirty();}}" &&
            srcLet(outlineStock) === "function(text,tx,ty,maxWidth){varcontext=this._context;context.strokeStyle=this.outlineColor;context.lineWidth=this.outlineWidth;context.lineJoin='round';context.strokeText(text,tx,ty,maxWidth);}" &&
            srcLet(bodyStock) === 'function(text,tx,ty,maxWidth){varcontext=this._context;context.fillStyle=this.textColor;context.fillText(text,tx,ty,maxWidth);}') {
            var textMethods = null;
            function nativeTextMethods(c) {
                if (!textMethods) {
                    var f = [c.save, c.restore, c.strokeText, c.fillText];
                    for (var j = 0; j < f.length; ++j)
                        if (typeof f[j] !== 'function' ||
                            Function.prototype.toString.call(f[j]).indexOf('[native code]') < 0) return false;
                    textMethods = f;
                }
                return c.save === textMethods[0] && c.restore === textMethods[1] &&
                    c.strokeText === textMethods[2] && c.fillText === textMethods[3];
            }
            textOwner[textKey] = function(text, x, y, maxWidth, lineHeight, align) {
                if (text === undefined) return;
                var c = this._context;
                if (this._drawTextOutline !== outlineStock || this._drawTextBody !== bodyStock ||
                    !c || typeof c.__hrpgBitmapText !== 'function' ||
                    (typeof text !== 'string' && typeof text !== 'number') ||
                    typeof x !== 'number' || typeof y !== 'number' || typeof lineHeight !== 'number' ||
                    (maxWidth !== undefined && typeof maxWidth !== 'number') ||
                    (align !== undefined && typeof align !== 'string') ||
                    typeof this.textColor !== 'string' || typeof this.outlineColor !== 'string' ||
                    typeof this.outlineWidth !== 'number' || !nativeTextMethods(c))
                    return drawStock.apply(this, arguments);
                var tx = x, ty = y + lineHeight - (lineHeight - this.fontSize * 0.7) / 2;
                maxWidth = maxWidth || 0xffffffff;
                if (align === 'center') tx += maxWidth / 2;
                if (align === 'right') tx += maxWidth;
                c.__hrpgBitmapText(text, tx, ty, maxWidth, this._makeFontNameText(), align,
                                   this.outlineColor, this.outlineWidth, this.textColor);
                this._setDirty();
            };
            console.log('[logic-fast] stock MV text in one canvas call on');
        }
    }

    if (typeof Bitmap !== 'undefined' && srcLet(Bitmap.prototype.measureTextWidth) ===
        'function(text){varcontext=this._context;context.save();context.font=this._makeFontNameText();varwidth=context.measureText(text).width;context.restore();returnwidth;}') {
        var measureStock = Bitmap.prototype.measureTextWidth;
        var measureMethods = null;
        Bitmap.prototype.measureTextWidth = function(text) {
            var c = this._context;
            if (!c || typeof c.__hrpgMeasureWidth !== 'function' ||
                (typeof text !== 'string' && typeof text !== 'number'))
                return measureStock.call(this, text);
            if (!measureMethods) {
                var f = [c.save, c.restore, c.measureText];
                for (var j = 0; j < f.length; ++j)
                    if (typeof f[j] !== 'function' ||
                        Function.prototype.toString.call(f[j]).indexOf('[native code]') < 0)
                        return measureStock.call(this, text);
                measureMethods = f;
            }
            if (c.save !== measureMethods[0] || c.restore !== measureMethods[1] ||
                c.measureText !== measureMethods[2]) return measureStock.call(this, text);
            return c.__hrpgMeasureWidth(this._makeFontNameText(), text);
        };
        console.log('[logic-fast] scalar MV text width on');
    }

    // J. Bitmap.adjustTone in C. Every window tints its background with it
    // (getImageData, a JS loop over every pixel, putImageData: ~40 ms per
    // window on the Vita). The native call gives the same pixels; see
    // canvas2d::adjustTone.
    var stockTone = 'function(r,g,b){if((r||g||b)&&this.width>0&&this.height>0){varcontext=this._context;varimageData=context.getImageData(0,0,this.width,this.height);varpixels=imageData.data;for(vari=0;i<pixels.length;i+=4){pixels[i+0]+=r;pixels[i+1]+=g;pixels[i+2]+=b;}context.putImageData(imageData,0,0);this._setDirty();}}';
    if (typeof Bitmap !== 'undefined' && src(Bitmap.prototype.adjustTone) === stockTone) {
        var stockAdjust = Bitmap.prototype.adjustTone;
        Bitmap.prototype.adjustTone = function(r, g, b) {
            if ((r || g || b) && this.width > 0 && this.height > 0) {
                var context = this._context;
                if (!context || typeof context.__hrpgAdjustTone !== 'function' ||
                    context.canvas && (context.canvas.width !== this.width || context.canvas.height !== this.height))
                    return stockAdjust.call(this, r, g, b);
                context.__hrpgAdjustTone(r, g, b);
                this._setDirty();
            }
        };
        console.log('[logic-fast] native adjustTone on');
    }

    // J1. Hard-edged pixel fonts: a snippet passed around for MV (A_PixelFix.js
    // and others) reads the whole bitmap back after every drawText, clears each
    // pixel under an alpha limit in a JS loop and writes it all again. For a
    // message window that is 63,000 pixels per typed letter (#103).
    if (typeof Bitmap !== 'undefined' && Bitmap.prototype._drawTextBody) {
        var cutM = /^function\(text,tx,ty,maxWidth\)\{varcontext=this\._context;(context\.imageSmoothingEnabled=false;)?context\.fillStyle=this\.textColor;context\.fillText\(text,tx,ty,maxWidth(\*2)?\);varimageData=context\.getImageData\(0,0,this\.width,this\.height\);vardata=imageData\.data;for\(vari=0;i<data\.length;i\+=4\)\{if\(data\[i\+3\]<(\d{1,3})\)\{?data\[i\+3\]=0;\}?(?:data\[i\]=data\[i\];data\[i\+1\]=data\[i\+1\];data\[i\+2\]=data\[i\+2\];)?\}context\.putImageData\(imageData,0,0\);\}$/
            .exec(srcNoComments(Bitmap.prototype._drawTextBody));
        if (cutM) {
            var stockCutBody = Bitmap.prototype._drawTextBody, cutSmooth = !!cutM[1], cutTwice = cutM[2] ? 2 : 1, cutAt = +cutM[3];
            Bitmap.prototype._drawTextBody = function(text, tx, ty, maxWidth) {
                var context = this._context, cv = context && context.canvas;
                if (!cv || typeof context.__hrpgCutAlpha !== 'function' || cv.width !== this.width || cv.height !== this.height)
                    return stockCutBody.call(this, text, tx, ty, maxWidth);
                if (cutSmooth) context.imageSmoothingEnabled = false;
                context.fillStyle = this.textColor;
                context.fillText(text, tx, ty, maxWidth * cutTwice);
                context.__hrpgCutAlpha(cutAt);
            };
            console.log('[logic-fast] native text alpha cut on');
        }
    }

    // J3. A picture that ImageManager loads with a hue is recoloured while it
    // is decoded (hue_rotate.h), off the game thread, and rotateHue finds
    // nothing left to do. The Image reads the hue when its src is set: at once
    // for a plain file, through Image.prototype because Bitmap.load makes the
    // Image itself; later for an encrypted one, from the Image. Any picture
    // this misses is recoloured by rotateHue as before.
    function hueWhileDecoding() {
        if (typeof ImageManager === 'undefined' || typeof Image === 'undefined') return;
        var loadNormal = ImageManager.loadNormalBitmap, load = Bitmap.load;
        if (typeof loadNormal !== 'function' || typeof load !== 'function') return;
        var ln = src(String(loadNormal).replace(/\/\/[^\n]*/g, '')), ld = src(load);
        // A plugin that only edits the path and hands the rest on is fine.
        var handsOn = /^function\(path,hue\)\{return\w+\.call\(this,path(?:\.replace\('[^']*','[^']*'\))*,hue\);\}$/.test(ln);
        if (!handsOn && !/Bitmap\.load\((?:path|decodeURIComponent\(path\))\);/.test(ln) ||
            !handsOn && !/bitmap\.addLoadListener\(function\(\)\{(?:bitmap\.smooth=smooth;)?bitmap\.rotateHue\(hue\);\}\);/.test(ln) ||
            !/^function\(url\)\{varbitmap=(?:Object\.create\(Bitmap\.prototype\)|newBitmap\(\));/.test(ld) ||
            !/bitmap\._requestImage\(url\);returnbitmap;\}$|bitmap\._image=newImage\(\);/.test(ld)) {
            console.log('[logic-fast] hue while decoding off: other image loader');
            return;
        }
        var proto = Object.getPrototypeOf(new Image()), own = Object.prototype.hasOwnProperty, pending = 0;
        ImageManager.loadNormalBitmap = function(path, hue) {
            if (!hue || typeof hue !== 'number' || !isFinite(hue) || hue % 360 === 0)
                return loadNormal.apply(this, arguments);
            var before = pending;
            pending = hue;
            try { return loadNormal.apply(this, arguments); } finally { pending = before; }
        };
        ImageManager.loadNormalBitmap.__hrpgOrig = loadNormal;
        Bitmap.load = function(url) {
            var hue = pending;
            if (!hue) return load.apply(this, arguments);
            pending = 0;
            proto.__hrpgHue = hue;
            var bitmap;
            try { bitmap = load.apply(this, arguments); } finally { delete proto.__hrpgHue; }
            if (bitmap) {
                bitmap.__hrpgHue = hue;
                var image = bitmap._image;
                if (image && !own.call(image, '__hrpgHue')) image.__hrpgHue = hue;
            }
            return bitmap;
        };
        Bitmap.load.__hrpgOrig = load;
        console.log('[logic-fast] hue while decoding on');
    }

    // J2. Bitmap.rotateHue in C. Stock MV/MZ allocates a full ImageData
    // Uint8ClampedArray + temp C++ readback buffer (2 x W*H*4 bytes on top of
    // c->pixels) and runs a multi-second JS RGB<->HSL loop over 1M+ pixels.
    if (typeof Bitmap !== 'undefined' && typeof Bitmap.prototype.rotateHue === 'function') {
        var rhSrc = src(Bitmap.prototype.rotateHue);
        if (rhSrc.indexOf('functionrgbToHsl(') !== -1 &&
            rhSrc.indexOf('functionhslToRgb(') !== -1 &&
            rhSrc.indexOf('context.getImageData(0,0,this.width,this.height)') !== -1 &&
            rhSrc.indexOf('context.putImageData(imageData,0,0)') !== -1) {
            var stockRotateHue = Bitmap.prototype.rotateHue;
            Bitmap.prototype.rotateHue = function(offset) {
                if (offset && this.width > 0 && this.height > 0) {
                    if (this.__hrpgHue === offset) {
                        this.__hrpgHue = 0;
                        var image = this._image;
                        if (image && image.__hrpgHueDone === offset) {
                            image.__hrpgHueDone = 0;
                            this._setDirty();
                            return;
                        }
                    }
                    var context = this._context;
                    if (!context || typeof context.__hrpgRotateHue !== 'function' ||
                        (context.canvas && (context.canvas.width !== this.width || context.canvas.height !== this.height)))
                        return stockRotateHue.call(this, offset);
                    context.__hrpgRotateHue(offset);
                    this._setDirty();
                }
            };
            console.log('[logic-fast] native rotateHue on');
            hueWhileDecoding();
        }
    }

    // K. Map refresh only for the events whose page conditions changed.
    if (!window.__hrpgFullMapRefresh)
        applyIncrementalMapRefresh(src, metaIds, !!(O && O.___Game_Switches_value___ && O.___Game_Variables_value___), sync);

    // K2. YEP_ButtonCommonEvents: stock updateButtonEvents iterates ~100 keys
    // in Yanfly.Param.BCEList every tick. When no button is pressed
    // (Input._latestButton === null), stock Input.isRepeated is always false.
    if (typeof Scene_Map !== 'undefined' && typeof Input !== 'undefined' &&
        typeof Scene_Map.prototype.updateButtonEvents === 'function' &&
        srcLet(Scene_Map.prototype.updateButtonEvents) === 'function(){for(varkeyinYanfly.Param.BCEList){vareventId=Yanfly.Param.BCEList[key];if(eventId<=0)continue;if(!Input.isRepeated(key))continue;$gameTemp.reserveCommonEvent(eventId);break;}}' &&
        srcLet(Input.isRepeated) === "function(keyName){if(this._isEscapeCompatible(keyName)&&this.isRepeated('escape')){returntrue;}else{return(this._latestButton===keyName&&(this._pressedTime===0||(this._pressedTime>=this.keyRepeatWait&&this._pressedTime%this.keyRepeatInterval===0)));}}") {
        var origBce = Scene_Map.prototype.updateButtonEvents, f_isRep = Input.isRepeated;
        Scene_Map.prototype.updateButtonEvents = function() {
            if (!Input._latestButton && Input.isRepeated === f_isRep) return;
            return origBce.call(this);
        };
        console.log('[logic-fast] YEP_ButtonCommonEvents idle skip on');
    }

    // L. Break triple-buffer 40 FPS / 30 FPS limit cycles on MV fixed-timestep
    // loops (stock SceneManager.updateMain and TDDP_FluidTimestep). When 1 logic
    // tick + render fits under 16.67 ms (<15.2 ms) AND wall-clock frame time
    // confirms the GPU also finishes in 1 VSync (<20 ms), damping one bounce
    // frame lets the loop re-lock to 1 tick/frame at 59.94 FPS (full 60 ticks/s).
    // If a damped 1-tick frame still misses VSync (>=22 ms wall-clock, e.g. GPU
    // bound), back off so logic update rate is never slowed down.
    if (typeof SceneManager !== 'undefined' && typeof SceneManager.updateMain === 'function' &&
        typeof SceneManager.updateScene === 'function' &&
        (typeof SceneManager._dt === 'number' || typeof SceneManager._deltaTime === 'number') &&
        typeof SceneManager._accumulator === 'number' && !window.__hrpgNoVSyncDamp) {
        var origUm = SceneManager.updateMain, origUs = SceneManager.updateScene;
        var tickCount = 0, prevTicks = 0, multiRun = 0, probeCooldown = 0;
        var ema1 = 15.0, dampNext = false, dampCount = 0, lastFrameT = 0, justDamped = false, lastSceneRef = null;
        var wrappedUs = function() {
            tickCount++;
            return origUs.apply(this, arguments);
        };
        var wrappedUm = function() {
            var wallT0 = performance.now();
            var wallDt = lastFrameT > 0 ? (wallT0 - lastFrameT) : 16.7;
            lastFrameT = wallT0;
            // After a scene/map load stall (>=100 ms) or right as a new scene
            // takes over, clamp elapsed time to 1 tick so fixed-timestep catch-up
            // (stock MV or TDDP_FluidTimestep) never jumps a fade-in from black
            // to visible in a single frame.
            var curScene = this._scene;
            var sceneSwitched = curScene !== lastSceneRef;
            lastSceneRef = curScene;
            if (typeof this._accumulator === 'number' && this._accumulator < 0) {
                this._accumulator = 0;
            }
            if ((wallDt >= 100.0 || sceneSwitched) && typeof this._currentTime === 'number') {
                var dtClamp = typeof this._dt === 'number' ? this._dt : this._deltaTime;
                if (dtClamp > 0) {
                    var nowClamp = typeof this.getTimeInMs === 'function' ? this.getTimeInMs() :
                        (typeof this._getTimeInMsWithoutMobileSafari === 'function' ? this._getTimeInMsWithoutMobileSafari() : wallT0);
                    if ((nowClamp - this._currentTime) / 1000 > dtClamp * 1.5 || this._accumulator > dtClamp) {
                        this._currentTime = nowClamp - dtClamp * 1000 - 0.5;
                        this._accumulator = 0;
                    }
                }
            }
            if (justDamped) {
                justDamped = false;
                if (wallDt >= 22.0) probeCooldown = 120; // 1-tick frame still missed VSync (GPU-bound)
            }
            if (dampNext) {
                dampNext = false;
                var dt = typeof this._dt === 'number' ? this._dt : this._deltaTime;
                if (dt > 0 && typeof this._currentTime === 'number') {
                    var nowMs = typeof this.getTimeInMs === 'function' ? this.getTimeInMs() :
                        (typeof this._getTimeInMsWithoutMobileSafari === 'function' ? this._getTimeInMsWithoutMobileSafari() : wallT0);
                    var ft = (nowMs - this._currentTime) / 1000;
                    if (ft > dt && ft < dt * 2.6 && this._accumulator + ft >= dt * 2) {
                        this._currentTime = nowMs - dt * 1000 - 0.5;
                        this._accumulator = 0;
                        dampCount++;
                        justDamped = true;
                    }
                }
            }
            tickCount = 0;
            var t0 = performance.now();
            origUm.call(this);
            var el = performance.now() - t0;
            if (probeCooldown > 0) probeCooldown--;
            if (tickCount === 1) {
                ema1 = ema1 * 0.75 + el * 0.25;
                multiRun = 0;
                if (probeCooldown === 0 && prevTicks >= 2 && el < 16.0 && ema1 < 16.0) {
                    dampNext = true;
                } else if (el >= 16.4) {
                    probeCooldown = 60;
                }
            } else if (tickCount >= 2) {
                multiRun++;
                if (multiRun >= 3 && probeCooldown === 0 && el < 31.0) {
                    dampNext = true;
                    multiRun = 0;
                    probeCooldown = 30;
                }
            }
            prevTicks = tickCount;
        };
        wrappedUs.__profWrapped = true;
        wrappedUm.__profWrapped = true;
        SceneManager.updateScene = wrappedUs;
        SceneManager.updateMain = wrappedUm;
        window.__hrpgVSyncDampStats = function() { return { damped: dampCount, ema1: +ema1.toFixed(2) }; };
        console.log('[logic-fast] VSync multi-tick dampener on');
    }

    // Q. GALV_VisibilityRange: stock Sprite_GalvVisRange.loadBitmap allocates a
    // (Graphics.boxWidth * 4) x (Graphics.boxHeight * 4) bitmap (3264x2496 =
    // 32.6 MB CPU + 32.6 MB GPU) just to surround a small center vignette with
    // solid color, causing OOM on 512 MB Vita hardware. Sprite_GalvVisRange is
    // closure-private inside GALV_VisibilityRange.js, so intercept the public
    // Spriteset_Map.prototype.setVisibilityRange, instantiate the first sprite
    // with galvVis=null (preventing the 32.6 MB loadBitmap during initialize),
    // patch Object.getPrototypeOf(this._galvVisRange).loadBitmap once with a
    // 1-center + 4-disjoint-1x1-border sprite composition (~16 B vs ~62 MB),
    // and then apply the requested image.
    if (typeof Spriteset_Map !== 'undefined' && Spriteset_Map.prototype &&
        typeof Spriteset_Map.prototype.setVisibilityRange === 'function' &&
        !window.__hrpgNoFastGalvVis) {
        var svrSrc = srcLet(Spriteset_Map.prototype.setVisibilityRange);
        if (svrSrc.indexOf('newSprite_GalvVisRange()') !== -1 &&
            svrSrc.indexOf('$gameSystem.galvVis=image') !== -1) {
            var origSetVisRange = Spriteset_Map.prototype.setVisibilityRange;
            var galvVisPatched = false;
            var fastGalvVisLoadBitmap = function() {
                var visName = (typeof $gameSystem !== 'undefined' && $gameSystem) ? $gameSystem.galvVis : null;
                if (!visName) {
                    if (this._hrpgVisSprites) {
                        for (var ci = 0; ci < this._hrpgVisSprites.length; ci++) {
                            this._hrpgVisSprites[ci].visible = false;
                        }
                    }
                    this.name = visName;
                    return;
                }
                var img = ImageManager.loadSystem(visName);
                if (!img || !img.isReady()) return;
                if (this.bitmap) {
                    var oldBm = this.bitmap;
                    this.bitmap = null;
                    if (!oldBm._url) {
                        var oldC = oldBm.__canvas || oldBm._canvas;
                        if (oldC && typeof oldC.__hrpgRelease === 'function') oldC.__hrpgRelease();
                    }
                }
                var iw = img.width;
                var ih = img.height;
                var color = img.getPixel(0, 0);
                var fillBm = this._hrpgVisFillBm;
                if (!fillBm || this._hrpgVisFillColor !== color) {
                    if (fillBm && !fillBm._url) {
                        var oldFc = fillBm.__canvas || fillBm._canvas;
                        if (oldFc && typeof oldFc.__hrpgRelease === 'function') oldFc.__hrpgRelease();
                    }
                    // 2x2, not 1x1: the fast transform walk (pixi_walk_fast.js
                    // isEmptyBitmap) treats a URL-less 1x1 bitmap as MV's empty
                    // placeholder and skips its transform, which left the border
                    // fills at stale positions (Termina fog cut off on the left).
                    fillBm = new Bitmap(2, 2);
                    var fc = fillBm.__canvas || fillBm._canvas;
                    if (fc && typeof fc.__hrpgSetPreferCpu === 'function') fc.__hrpgSetPreferCpu(true);
                    fillBm.fillRect(0, 0, 2, 2, color);
                    this._hrpgVisFillBm = fillBm;
                    this._hrpgVisFillColor = color;
                }
                if (!this._hrpgVisSprites) {
                    var sTop = new Sprite();
                    var sBot = new Sprite();
                    var sLeft = new Sprite();
                    var sRight = new Sprite();
                    var sCenter = new Sprite();
                    sCenter.anchor.x = 0.5;
                    sCenter.anchor.y = 0.5;
                    this._hrpgVisSprites = [sTop, sBot, sLeft, sRight, sCenter];
                    this.addChild(sTop);
                    this.addChild(sBot);
                    this.addChild(sLeft);
                    this.addChild(sRight);
                    this.addChild(sCenter);
                }
                var totalW = Graphics.boxWidth * 4;
                var totalH = Graphics.boxHeight * 4;
                var hw = totalW * 0.5;
                var hh = totalH * 0.5;
                var ihw = iw * 0.5;
                var ihh = ih * 0.5;
                var topH = Math.max(0, hh - ihh);
                var sideW = Math.max(0, hw - ihw);

                var topS = this._hrpgVisSprites[0];
                topS.bitmap = fillBm;
                topS.x = -hw; topS.y = -hh;
                topS.scale.x = totalW / 2; topS.scale.y = topH / 2;
                topS.visible = topH > 0;

                var botS = this._hrpgVisSprites[1];
                botS.bitmap = fillBm;
                botS.x = -hw; botS.y = ihh;
                botS.scale.x = totalW / 2; botS.scale.y = topH / 2;
                botS.visible = topH > 0;

                var leftS = this._hrpgVisSprites[2];
                leftS.bitmap = fillBm;
                leftS.x = -hw; leftS.y = -ihh;
                leftS.scale.x = sideW / 2; leftS.scale.y = ih / 2;
                leftS.visible = sideW > 0 && ih > 0;

                var rightS = this._hrpgVisSprites[3];
                rightS.bitmap = fillBm;
                rightS.x = ihw; rightS.y = -ihh;
                rightS.scale.x = sideW / 2; rightS.scale.y = ih / 2;
                rightS.visible = sideW > 0 && ih > 0;

                var cenS = this._hrpgVisSprites[4];
                cenS.bitmap = img;
                cenS.x = 0; cenS.y = 0;
                cenS.visible = true;

                this.anchor.x = 0.5;
                this.anchor.y = 0.5;
                if (typeof $gamePlayer !== 'undefined' && $gamePlayer) {
                    this.x = $gamePlayer.screenX();
                    this.y = $gamePlayer.screenY();
                }
                if (typeof Galv !== 'undefined' && Galv.VR) this.z = Galv.VR.z;
                this.name = visName;
            };
            Spriteset_Map.prototype.setVisibilityRange = function(image) {
                if (!galvVisPatched && !this._galvVisRange) {
                    origSetVisRange.call(this, null);
                    if (this._galvVisRange) {
                        var proto = Object.getPrototypeOf(this._galvVisRange);
                        if (proto && typeof proto.loadBitmap === 'function') {
                            var gvrSrc = srcLet(proto.loadBitmap);
                            if (gvrSrc.indexOf('Graphics.boxWidth*4') !== -1 &&
                                gvrSrc.indexOf('Graphics.boxHeight*4') !== -1 &&
                                gvrSrc.indexOf('this.bitmap.fillRect(') !== -1 &&
                                gvrSrc.indexOf('this.bitmap.clearRect(') !== -1 &&
                                gvrSrc.indexOf('this.bitmap.blt(') !== -1) {
                                proto.loadBitmap = fastGalvVisLoadBitmap;
                                console.log('[logic-fast] GALV_VisibilityRange 5-sprite low-mem mode on');
                            }
                        }
                    }
                    galvVisPatched = true;
                    $gameSystem.galvVis = image;
                    if (this._galvVisRange && image) this._galvVisRange.update();
                    return;
                }
                return origSetVisRange.call(this, image);
            };
            console.log('[logic-fast] GALV_VisibilityRange hook armed');
        }
    }

    // Z. Zero-alloc stock MV/MZ per-frame hot methods.
    // Eliminates per-call closures, RegExp matches, Point/Rectangle/Array
    // temporaries, and for..of ArrayIterators in stock engine loops.
    // Off switch: ux0:/data/runtime_no_zero_alloc_hot.flag (__hrpgFlags.noZeroAllocHot).
    if (!(window.__hrpgFlags && window.__hrpgFlags.noZeroAllocHot) && !window.__hrpgNoZeroAllocHot) {
        var zaCount = [];
        // Z1. String.prototype.format: avoid RegExp + closure per call.
        if (typeof String.prototype.format === 'function') {
            var fmtSrc = srcLet(String.prototype.format);
            if (fmtSrc === 'function(){returnthis.replace(/%([0-9]+)/g,(s,n)=>arguments[Number(n)-1]);}' ||
                fmtSrc === 'function(){varargs=arguments;returnthis.replace(/%([0-9]+)/g,function(s,n){returnargs[Number(n)-1];});}') {
                String.prototype.format = function() {
                    var str = '' + this;
                    var first = str.indexOf('%');
                    if (first < 0) return str;
                    var len = str.length, out = '', pos = 0, p = first;
                    while (p >= 0) {
                        var i = p + 1;
                        if (i < len) {
                            var c = str.charCodeAt(i);
                            if (c >= 48 && c <= 57) {
                                var num = c - 48;
                                i++;
                                while (i < len) {
                                    c = str.charCodeAt(i);
                                    if (c < 48 || c > 57) break;
                                    num = num * 10 + (c - 48);
                                    i++;
                                }
                                if (p > pos) out += str.slice(pos, p);
                                out += String(arguments[num - 1]);
                                pos = i;
                                p = str.indexOf('%', pos);
                                continue;
                            }
                        }
                        p = str.indexOf('%', p + 1);
                    }
                    if (pos === 0) return str;
                    if (pos < len) out += str.slice(pos);
                    return out;
                };
                zaCount.push('String.format');
            }
        }
        // Z2. AudioManager.checkErrors: avoid [..] + push(...se) + for..of every frame.
        if (typeof AudioManager === 'function' && typeof AudioManager.checkErrors === 'function') {
            var acSrc = srcLet(AudioManager.checkErrors);
            if (acSrc === 'function(){varbuffers=[this._bgmBuffer,this._bgsBuffer,this._meBuffer];buffers.push(...this._seBuffers);buffers.push(...this._staticBuffers);for(varbufferofbuffers){if(buffer&&buffer.isError()){this.throwLoadError(buffer);}}}') {
                AudioManager.checkErrors = function() {
                    var b = this._bgmBuffer;
                    if (b && b.isError()) this.throwLoadError(b);
                    b = this._bgsBuffer;
                    if (b && b.isError()) this.throwLoadError(b);
                    b = this._meBuffer;
                    if (b && b.isError()) this.throwLoadError(b);
                    var list = this._seBuffers;
                    if (list) {
                        for (var i = 0, n = list.length; i < n; i++) {
                            b = list[i];
                            if (b && b.isError()) this.throwLoadError(b);
                        }
                    }
                    list = this._staticBuffers;
                    if (list) {
                        for (var j = 0, m = list.length; j < m; j++) {
                            b = list[j];
                            if (b && b.isError()) this.throwLoadError(b);
                        }
                    }
                };
                zaCount.push('AudioManager.checkErrors');
            }
        }
        // Z3. Game_Screen.prototype.updatePictures: index loop instead of for..of.
        if (typeof Game_Screen === 'function' && Game_Screen.prototype &&
            typeof Game_Screen.prototype.updatePictures === 'function') {
            var upSrc = srcLet(Game_Screen.prototype.updatePictures);
            if (upSrc === 'function(){for(varpictureofthis._pictures){if(picture){picture.update();}}}' ||
                upSrc === 'function(){this._pictures.forEach(function(picture){if(picture){picture.update();}});}') {
                Game_Screen.prototype.updatePictures = function() {
                    var pics = this._pictures;
                    for (var i = 0, n = pics.length; i < n; i++) {
                        var p = pics[i];
                        if (p) p.update();
                    }
                };
                zaCount.push('Game_Screen.updatePictures');
            }
        }
        // Z4. Game_Map.updateEvents / updateVehicles & Game_Followers.update: avoid for..of iterators.
        if (typeof Game_Map === 'function' && Game_Map.prototype) {
            if (srcLet(Game_Map.prototype.updateEvents) ===
                'function(){for(vareventofthis.events()){event.update();}for(varcommonEventofthis._commonEvents){commonEvent.update();}}') {
                Game_Map.prototype.updateEvents = function() {
                    var evs = this.events();
                    for (var i = 0, n = evs.length; i < n; i++) evs[i].update();
                    var ces = this._commonEvents;
                    for (var j = 0, m = ces.length; j < m; j++) ces[j].update();
                };
                zaCount.push('Game_Map.updateEvents');
            }
            if (srcLet(Game_Map.prototype.updateVehicles) ===
                'function(){for(varvehicleofthis._vehicles){vehicle.update();}}') {
                Game_Map.prototype.updateVehicles = function() {
                    var vs = this._vehicles;
                    for (var i = 0, n = vs.length; i < n; i++) vs[i].update();
                };
                zaCount.push('Game_Map.updateVehicles');
            }
        }
        if (typeof Game_Followers === 'function' && Game_Followers.prototype &&
            srcLet(Game_Followers.prototype.update) ===
            'function(){if(this.areGathering()){if(!this.areMoving()){this.updateMove();}if(this.areGathered()){this._gathering=false;}}for(varfollowerofthis._data){follower.update();}}') {
            Game_Followers.prototype.update = function() {
                if (this.areGathering()) {
                    if (!this.areMoving()) this.updateMove();
                    if (this.areGathered()) this._gathering = false;
                }
                var data = this._data;
                for (var i = 0, n = data.length; i < n; i++) data[i].update();
            };
            zaCount.push('Game_Followers.update');
        }
        // Z5. Sprite_Clickable.isBeingTouched & hitTest: reuse scratch Points, scalar rect test.
        if (typeof Sprite_Clickable === 'function' && Sprite_Clickable.prototype &&
            typeof Point === 'function') {
            var scTouchSrc = srcLet(Sprite_Clickable.prototype.isBeingTouched);
            if (scTouchSrc === 'function(){vartouchPos=newPoint(TouchInput.x,TouchInput.y);varlocalPos=this.worldTransform.applyInverse(touchPos);returnthis.hitTest(localPos.x,localPos.y);}') {
                var scPtA = new Point(0, 0), scPtB = new Point(0, 0);
                Sprite_Clickable.prototype.isBeingTouched = function() {
                    scPtA.x = TouchInput.x;
                    scPtA.y = TouchInput.y;
                    var lp = this.worldTransform.applyInverse(scPtA, scPtB);
                    return this.hitTest(lp.x, lp.y);
                };
                zaCount.push('Sprite_Clickable.isBeingTouched');
            }
            var scHitSrc = srcLet(Sprite_Clickable.prototype.hitTest);
            if (scHitSrc === 'function(x,y){varrect=newRectangle(-this.anchor.x*this.width,-this.anchor.y*this.height,this.width,this.height);returnrect.contains(x,y);}') {
                Sprite_Clickable.prototype.hitTest = function(x, y) {
                    var w = this.width, h = this.height;
                    if (w <= 0 || h <= 0) return false;
                    var rx = -this.anchor.x * w, ry = -this.anchor.y * h;
                    return x >= rx && x < rx + w && y >= ry && y < ry + h;
                };
                zaCount.push('Sprite_Clickable.hitTest');
            }
        }
        // Z6. Window.prototype._updateFilterArea: read wt.tx/wt.ty directly (no new Point x2).
        if (typeof Window === 'function' && Window.prototype &&
            typeof Window.prototype._updateFilterArea === 'function') {
            var faSrc = srcLet(Window.prototype._updateFilterArea);
            if (faSrc === 'function(){varpos=this._clientArea.worldTransform.apply(newPoint(0,0));varfilterArea=this._clientArea.filterArea;filterArea.x=pos.x+this.origin.x;filterArea.y=pos.y+this.origin.y;filterArea.width=this.innerWidth;filterArea.height=this.innerHeight;}') {
                Window.prototype._updateFilterArea = function() {
                    var wt = this._clientArea.worldTransform;
                    var filterArea = this._clientArea.filterArea;
                    filterArea.x = wt.tx + this.origin.x;
                    filterArea.y = wt.ty + this.origin.y;
                    filterArea.width = this.innerWidth;
                    filterArea.height = this.innerHeight;
                };
                zaCount.push('Window._updateFilterArea');
            } else if (typeof VisuMZ === 'object' && VisuMZ && VisuMZ.CoreEngine &&
                       faSrc.indexOf('newPoint(0x0,0x0)') !== -1 &&
                       faSrc.indexOf("['filterArea']") !== -1 &&
                       faSrc.indexOf("['innerHeight']") !== -1 &&
                       faSrc.indexOf("['scale']") !== -1 &&
                       faSrc.indexOf("['ceil']") !== -1) {
                Window.prototype._updateFilterArea = function() {
                    var wt = this._clientArea.worldTransform;
                    var filterArea = this._clientArea.filterArea;
                    filterArea.x = wt.tx + this.origin.x;
                    filterArea.y = wt.ty + this.origin.y;
                    filterArea.width = Math.ceil(this.innerWidth * this.scale.x);
                    filterArea.height = Math.ceil(this.innerHeight * this.scale.y);
                };
                zaCount.push('Window._updateFilterArea(scaled)');
            }
        }
        // Z7. Window_Scrollable.isTouchedInsideFrame: reuse Points + scalar innerRect check.
        var stockInnerRect = false;
        if (typeof Window === 'function' && Window.prototype) {
            var irDesc = Object.getOwnPropertyDescriptor(Window.prototype, 'innerRect');
            stockInnerRect = !!(irDesc && typeof irDesc.get === 'function' &&
                srcLet(irDesc.get) === 'function(){returnnewRectangle(this._padding,this._padding,this.innerWidth,this.innerHeight);}');
        }
        if (typeof Window_Scrollable === 'function' && Window_Scrollable.prototype &&
            typeof Point === 'function' && stockInnerRect) {
            if (srcLet(Window_Scrollable.prototype.isTouchedInsideFrame) ===
                'function(){vartouchPos=newPoint(TouchInput.x,TouchInput.y);varlocalPos=this.worldTransform.applyInverse(touchPos);returnthis.innerRect.contains(localPos.x,localPos.y);}') {
                var wsPtA = new Point(0, 0), wsPtB = new Point(0, 0);
                Window_Scrollable.prototype.isTouchedInsideFrame = function() {
                    wsPtA.x = TouchInput.x;
                    wsPtA.y = TouchInput.y;
                    var lp = this.worldTransform.applyInverse(wsPtA, wsPtB);
                    var iw = this.innerWidth, ih = this.innerHeight;
                    if (iw <= 0 || ih <= 0) return false;
                    var pad = this._padding;
                    return lp.x >= pad && lp.x < pad + iw && lp.y >= pad && lp.y < pad + ih;
                };
                zaCount.push('Window_Scrollable.isTouchedInsideFrame');
            }
        }
        // Z8. Sprite_Picture.updateTone: avoid [0,0,0,0] array allocation per visible picture.
        if (typeof Sprite_Picture === 'function' && Sprite_Picture.prototype &&
            srcLet(Sprite_Picture.prototype.updateTone) ===
            'function(){varpicture=this.picture();if(picture.tone()){this.setColorTone(picture.tone());}else{this.setColorTone([0,0,0,0]);}}') {
            var zeroTone = Object.freeze([0, 0, 0, 0]);
            Sprite_Picture.prototype.updateTone = function() {
                var picture = this.picture();
                this.setColorTone(picture.tone() || zeroTone);
            };
            zaCount.push('Sprite_Picture.updateTone');
        }
        if (zaCount.length > 0) {
            console.log('[logic-fast] zero-alloc stock hot methods on (' + zaCount.join(',') + ')');
        }
    }
}

// Every switch, variable or self switch change makes MV refresh the map,
// which re-checks the page conditions of every event on it (F&H dungeon maps:
// 320 events, 800+ condition checks, every tick, because parallel events
// change some value each tick). A page choice depends only on the values its
// conditions name. So when the map is set up, the switch and variable ids its
// events' pages name are listed once, with the events that use each; a
// refresh then compares just those values with their last ones (direct
// writes included) and re-checks only the events that use a changed one, any
// whose own self switch changed, any whose page or erased state was changed
// outside a refresh, and every event whose conditions read something not
// tracked here (items, actors, Olivia meta switches/variables), as before.
// The tile event list is rebuilt when any event's tile state changed.
// Anything structural (new map or map data, new events, a loaded save, new
// switch or self switch stores) takes the stock full refresh. Common events
// are refreshed exactly as before.
function applyIncrementalMapRefresh(src, metaIds, oliviaReads, sync) {
    var STOCK = {
        mapRefresh: 'function(){this.events().forEach(function(event){event.refresh();});this._commonEvents.forEach(function(event){event.refresh();});this.refreshTileEvents();this._needsRefresh=false;}',
        eventRefresh: 'function(){varnewPageIndex=this._erased?-1:this.findProperPageIndex();if(this._pageIndex!==newPageIndex){this._pageIndex=newPageIndex;this.setupPage();}}',
        findPage: 'function(){varpages=this.event().pages;for(vari=pages.length-1;i>=0;i--){varpage=pages[i];if(this.meetsConditions(page)){returni;}}return-1;}',
        meets: "function(page){varc=page.conditions;if(c.switch1Valid){if(!$gameSwitches.value(c.switch1Id)){returnfalse;}}if(c.switch2Valid){if(!$gameSwitches.value(c.switch2Id)){returnfalse;}}if(c.variableValid){if($gameVariables.value(c.variableId)<c.variableValue){returnfalse;}}if(c.selfSwitchValid){varkey=[this._mapId,this._eventId,c.selfSwitchCh];if($gameSelfSwitches.value(key)!==true){returnfalse;}}if(c.itemValid){varitem=$dataItems[c.itemId];if(!$gameParty.hasItem(item)){returnfalse;}}if(c.actorValid){varactor=$gameActors.actor(c.actorId);if(!$gameParty.members().contains(actor)){returnfalse;}}returntrue;}",
        event: 'function(){return$dataMap.events[this._eventId];}',
        swValue: 'function(switchId){return!!this._data[switchId];}',
        varValue: 'function(variableId){returnthis._data[variableId]||0;}',
        ssValue: 'function(key){return!!this._data[key];}',
        tileEvents: 'function(){this.tileEvents=this.events().filter(function(event){returnevent.isTile();});}',
        isTile: 'function(){returnthis._tileId>0&&this._priorityType===0;}'
    };
    var M = Game_Map.prototype, E = Game_Event.prototype;
    var off = [];
    if (src(M.refresh) !== STOCK.mapRefresh) off.push('Game_Map.refresh');
    if (src(E.refresh) !== STOCK.eventRefresh) off.push('Game_Event.refresh');
    if (src(E.findProperPageIndex) !== STOCK.findPage) off.push('findProperPageIndex');
    if (src(E.meetsConditions) !== STOCK.meets) off.push('meetsConditions');
    if (src(E.event) !== STOCK.event) off.push('Game_Event.event');
    if (src(M.refreshTileEvents) !== STOCK.tileEvents) off.push('refreshTileEvents');
    if (src(E.isTile) !== STOCK.isTile) off.push('isTile');
    // Olivia_MetaControls: its value() is stock for untagged ids (section D);
    // tagged ids are read from its own store, so events using them are
    // re-checked every time.
    if (!oliviaReads && src(Game_Switches.prototype.value) !== STOCK.swValue) off.push('Game_Switches.value');
    if (!oliviaReads && src(Game_Variables.prototype.value) !== STOCK.varValue) off.push('Game_Variables.value');
    if (src(Game_SelfSwitches.prototype.value) !== STOCK.ssValue) off.push('Game_SelfSwitches.value');
    if (off.length) {
        console.log('[logic-fast] incremental map refresh off: not stock: ' + off.join(', '));
        return;
    }
    var metaSw = null, metaVar = null;   // read once $dataSystem is loaded

    // Self switch writes come from sync.ssDirty (recorded in setValue above).
    var ssChanged = sync ? sync.ssDirty : [];
    if (!sync) {
        var ssSet = Game_SelfSwitches.prototype.setValue;
        Game_SelfSwitches.prototype.setValue = function(key, value) {
            if (!!this._data[key] !== !!value) ssChanged.push(String(key));
            return ssSet.apply(this, arguments);
        };
    }

    var stats = window.__hrpgMapRefresh = { full: 0, partial: 0, fast: 0, checked: 0, skipped: 0, tiles: 0, mismatch: 0, ms: 0 };
    // ux0:/data/runtime_check_map_refresh.flag: also run the stock page check
    // for every skipped event and log any difference (slow; for tests).
    var check = !!window.__hrpgCheckMapRefresh;
    var stockRefresh = M.refresh;
    var GCEp = typeof Game_CommonEvent === 'function' ? Game_CommonEvent.prototype : null;
    var ceRefreshStock = GCEp &&
        src(GCEp.refresh) === 'function(){if(this.isActive()){if(!this._interpreter){this._interpreter=newGame_Interpreter();}}else{this._interpreter=null;}}' &&
        src(GCEp.isActive) === 'function(){varevent=this.event();returnevent.trigger===2&&$gameSwitches.value(event.switchId);}' &&
        src(GCEp.event) === 'function(){return$dataCommonEvents[this._commonEventId];}';
    var f_ceRef = ceRefreshStock ? GCEp.refresh : null, f_ceAct = ceRefreshStock ? GCEp.isActive : null, f_ceEv = ceRefreshStock ? GCEp.event : null;
    // Per map object, outside it: $gameMap is saved with every own property.
    var refreshState = new WeakMap();

    function isTile(ev) { return ev._tileId > 0 && ev._priorityType === 0; }
    function changedVar(cur, prev) {
        if (cur === prev) return typeof cur === 'object' && cur !== null;   // may change in place
        return (cur || 0) !== (prev || 0) || typeof cur === 'object';
    }

    function buildRefreshState(map) {
        if (!metaSw) {
            metaSw = oliviaReads ? metaIds($dataSystem.switches) : [];
            metaVar = oliviaReads ? metaIds($dataSystem.variables) : [];
        }
        var evs = [], always = [], swAt = {}, vrAt = {}, ssAt = {}, ceSwAt = {};
        var st = {
            mapId: map._mapId, dataMap: $dataMap, events: map._events, count: map._events.length,
            commonEvents: map._commonEvents, ceCount: map._commonEvents.length,
            sw: $gameSwitches, swData: $gameSwitches._data, vr: $gameVariables, vrData: $gameVariables._data,
            ss: $gameSelfSwitches, ssData: $gameSelfSwitches._data,
            evs: evs, always: always, swAt: swAt, vrAt: vrAt, ceSwAt: ceSwAt,
            swIds: [], swPrev: [], swEv: [], vrIds: [], vrPrev: [], vrEv: [],
            ssEv: ssAt, pg: [], er: [], tl: [], mark: null, list: []
        };
        function use(at, ids, evLists, id, k) {
            var slot = at[id];
            if (slot === undefined) { slot = at[id] = ids.length; ids.push(id); evLists.push([]); }
            var list = evLists[slot];
            if (list[list.length - 1] !== k) list.push(k);
        }
        var events = map._events;
        for (var i = 0; i < events.length; i++) {
            var ev = events[i];
            if (!ev) continue;
            var k = evs.length, data = ev.event(), pages = data && data.pages, every = !pages;
            evs.push(ev);
            if (pages) for (var p = 0; p < pages.length && !every; p++) {
                var c = pages[p] && pages[p].conditions;
                if (!c || c.itemValid || c.actorValid) { every = true; break; }
                if (c.switch1Valid) { if (metaSw[c.switch1Id]) every = true; else use(swAt, st.swIds, st.swEv, c.switch1Id, k); }
                if (c.switch2Valid) { if (metaSw[c.switch2Id]) every = true; else use(swAt, st.swIds, st.swEv, c.switch2Id, k); }
                if (c.variableValid) { if (metaVar[c.variableId]) every = true; else use(vrAt, st.vrIds, st.vrEv, c.variableId, k); }
                if (c.selfSwitchValid) {
                    var own = ssAt[ev._eventId] || (ssAt[ev._eventId] = []);
                    if (own[own.length - 1] !== k) own.push(k);
                }
            }
            if (every) always.push(k);
            st.pg.push(ev._pageIndex);
            st.er.push(ev._erased);
            st.tl.push(isTile(ev));
        }
        var ces = map._commonEvents, dce = $dataCommonEvents;
        for (var ci = 0; ci < ces.length; ci++) {
            var ce = ces[ci];
            if (!ce) continue;
            var cev = dce[ce._commonEventId];
            if (cev && cev.trigger === 2 && cev.switchId > 0) {
                var arr = ceSwAt[cev.switchId];
                if (!arr) ceSwAt[cev.switchId] = [ci];
                else arr.push(ci);
            }
        }
        var sw = $gameSwitches._data, vr = $gameVariables._data;
        for (var s = 0; s < st.swIds.length; s++) st.swPrev.push(!!sw[st.swIds[s]]);
        for (var v = 0; v < st.vrIds.length; v++) st.vrPrev.push(vr[st.vrIds[v]]);
        st.mark = new Uint8Array(evs.length);
        refreshState.set(map, st);
        ssChanged.length = 0;
        if (sync) { sync.swDirty.length = 0; sync.varDirty.length = 0; sync.externalRefresh = false; }
    }

    function full(map) {
        stockRefresh.call(map);
        stats.full++;
        buildRefreshState(map);
    }

    var origSetupEvents = M.setupEvents;
    if (typeof origSetupEvents === 'function') {
        M.setupEvents = function() {
            var r = origSetupEvents.apply(this, arguments);
            if ($dataMap && Array.isArray(this._events) && Array.isArray(this._commonEvents) &&
                typeof $gameSwitches === 'object' && $gameSwitches &&
                typeof $gameVariables === 'object' && $gameVariables &&
                typeof $gameSelfSwitches === 'object' && $gameSelfSwitches) {
                buildRefreshState(this);
            }
            return r;
        };
    }

    function markList(ks, mark, list) {
        for (var n = 0; n < ks.length; n++) {
            var x = ks[n];
            if (!mark[x]) { mark[x] = 1; list.push(x); }
        }
    }

    M.refresh = function() {
        var st = refreshState.get(this);
        if (!st || st.mapId !== this._mapId || st.dataMap !== $dataMap || st.events !== this._events ||
            st.count !== this._events.length || st.commonEvents !== this._commonEvents ||
            st.ceCount !== this._commonEvents.length ||
            st.sw !== $gameSwitches || st.swData !== $gameSwitches._data ||
            st.vr !== $gameVariables || st.vrData !== $gameVariables._data ||
            st.ss !== $gameSelfSwitches || st.ssData !== $gameSelfSwitches._data)
            return full(this);

        var t0 = performance.now();
        var evs = st.evs, mark = st.mark, list = st.list;
        list.length = 0;
        var sw = $gameSwitches._data, vr = $gameVariables._data;
        var ceStockNow = ceRefreshStock && GCEp.refresh === f_ceRef && GCEp.isActive === f_ceAct && GCEp.event === f_ceEv;
        var i, j, k, ids;

        // O(dirty) fast path: when every refresh request since last refresh came
        // solely from Game_Switches/Variables/SelfSwitches.setValue and no map
        // event uses untracked conditions (always.length === 0).
        if (sync && !sync.externalRefresh && !check && st.always.length === 0 && ceStockNow) {
            var swD = sync.swDirty, vrD = sync.varDirty;
            var swAt = st.swAt, vrAt = st.vrAt, ceSwAt = st.ceSwAt;
            var ces0 = this._commonEvents, dce0 = $dataCommonEvents, gsw0 = $gameSwitches;
            for (i = 0; i < swD.length; i++) {
                var sid = swD[i];
                var slot = swAt[sid];
                if (slot !== undefined) {
                    var b0 = !!sw[sid];
                    if (b0 !== st.swPrev[slot]) { st.swPrev[slot] = b0; markList(st.swEv[slot], mark, list); }
                }
                var ceList = ceSwAt[sid];
                if (ceList !== undefined) {
                    for (j = 0; j < ceList.length; j++) {
                        var ce0 = ces0[ceList[j]];
                        if (!ce0) continue;
                        var cev0 = dce0[ce0._commonEventId];
                        if (cev0.trigger === 2 && gsw0.value(cev0.switchId)) {
                            if (!ce0._interpreter) ce0._interpreter = new Game_Interpreter();
                        } else {
                            ce0._interpreter = null;
                        }
                    }
                }
            }
            swD.length = 0;
            for (i = 0; i < vrD.length; i++) {
                var vid = vrD[i];
                var vslot = vrAt[vid];
                if (vslot !== undefined) {
                    var val0 = vr[vid];
                    if (changedVar(val0, st.vrPrev[vslot])) { st.vrPrev[vslot] = val0; markList(st.vrEv[vslot], mark, list); }
                }
            }
            vrD.length = 0;
            for (i = 0; i < ssChanged.length; i++) {
                var parts0 = ssChanged[i].split(',');
                if (+parts0[0] === this._mapId && st.ssEv[+parts0[1]]) markList(st.ssEv[+parts0[1]], mark, list);
            }
            ssChanged.length = 0;
            if (list.length > 0) {
                var pg0 = st.pg, er0 = st.er, tl0 = st.tl, tileChanged0 = false;
                if (list.length > 1) list.sort(function(a, b) { return a - b; });
                for (j = 0; j < list.length; j++) {
                    k = list[j];
                    var ev0 = evs[k];
                    ev0.refresh();
                    pg0[k] = ev0._pageIndex;
                    er0[k] = ev0._erased;
                    var t0v = isTile(ev0);
                    if (t0v !== tl0[k]) { tl0[k] = t0v; tileChanged0 = true; }
                    mark[k] = 0;
                }
                if (tileChanged0) { this.refreshTileEvents(); stats.tiles++; }
            }
            this._needsRefresh = false;
            stats.ms += performance.now() - t0;
            stats.partial++;
            stats.fast++;
            stats.checked += list.length;
            stats.skipped += evs.length - list.length;
            if (stats.partial % 600 === 1)
                console.log('[logic-fast] map refresh: full=' + stats.full + ' partial=' + stats.partial + ' fast=' + stats.fast +
                            ' events checked=' + stats.checked + ' skipped=' + stats.skipped + ' tile rebuilds=' + stats.tiles +
                            ' ms/refresh=' + (stats.ms / stats.partial).toFixed(3) +
                            ' watched sw=' + st.swIds.length + ' var=' + st.vrIds.length + ' always=' + st.always.length);
            return;
        }

        if (sync) { sync.swDirty.length = 0; sync.varDirty.length = 0; sync.externalRefresh = false; }
        ids = st.swIds;
        for (i = 0; i < ids.length; i++) {
            var b = !!sw[ids[i]];
            if (b !== st.swPrev[i]) { st.swPrev[i] = b; markList(st.swEv[i], mark, list); }
        }
        ids = st.vrIds;
        for (i = 0; i < ids.length; i++) {
            var val = vr[ids[i]];
            if (changedVar(val, st.vrPrev[i])) { st.vrPrev[i] = val; markList(st.vrEv[i], mark, list); }
        }
        for (i = 0; i < ssChanged.length; i++) {
            var parts = ssChanged[i].split(',');
            if (+parts[0] === this._mapId && st.ssEv[+parts[1]]) markList(st.ssEv[+parts[1]], mark, list);
        }
        ssChanged.length = 0;
        if (st.always.length) markList(st.always, mark, list);
        var pg = st.pg, er = st.er, tl = st.tl, tileChanged = false;
        for (k = 0; k < evs.length; k++) {
            var e = evs[k];
            if (e._pageIndex !== pg[k] || e._erased !== er[k]) { if (!mark[k]) { mark[k] = 1; list.push(k); } }
            else if (isTile(e) !== tl[k]) { tl[k] = !tl[k]; tileChanged = true; }
        }

        if (list.length > 1) list.sort(function(a, b) { return a - b; });   // stock order
        for (j = 0; j < list.length; j++) {
            k = list[j];
            var ev = evs[k];
            ev.refresh();
            pg[k] = ev._pageIndex;
            er[k] = ev._erased;
            var t = isTile(ev);
            if (t !== tl[k]) { tl[k] = t; tileChanged = true; }
            mark[k] = 0;
        }
        if (check) {
            for (k = 0; k < evs.length; k++) {
                var w = evs[k], want = w._erased ? -1 : w.findProperPageIndex();
                if (want !== w._pageIndex && stats.mismatch++ < 20)
                    console.log('[logic-fast] map refresh MISMATCH map=' + this._mapId + ' event=' + w._eventId +
                                ' page=' + w._pageIndex + ' stock=' + want);
            }
        }
        var ces = this._commonEvents, cn = ces.length;
        if (ceStockNow) {
            var dce = $dataCommonEvents, gsw = $gameSwitches;
            for (var c = 0; c < cn; c++) {
                var ce = ces[c];
                if (!ce) continue;
                var cev = dce[ce._commonEventId];
                if (cev.trigger === 2 && gsw.value(cev.switchId)) {
                    if (!ce._interpreter) ce._interpreter = new Game_Interpreter();
                } else {
                    ce._interpreter = null;
                }
            }
        } else {
            for (var c2 = 0; c2 < cn; c2++) {
                if (ces[c2]) ces[c2].refresh();
            }
        }
        if (tileChanged) { this.refreshTileEvents(); stats.tiles++; }
        this._needsRefresh = false;

        stats.ms += performance.now() - t0;
        stats.partial++;
        stats.checked += list.length;
        stats.skipped += evs.length - list.length;
        if (stats.partial % 600 === 1)
            console.log('[logic-fast] map refresh: full=' + stats.full + ' partial=' + stats.partial + ' fast=' + stats.fast +
                        ' events checked=' + stats.checked + ' skipped=' + stats.skipped + ' tile rebuilds=' + stats.tiles +
                        ' ms/refresh=' + (stats.ms / stats.partial).toFixed(3) +
                        ' watched sw=' + st.swIds.length + ' var=' + st.vrIds.length + ' always=' + st.always.length +
                        (check ? ' mismatches=' + stats.mismatch : ''));
    };
    console.log('[logic-fast] incremental map refresh on' + (check ? ' (checking against stock)' : ''));
}

// When the game is slower than 60 fps, MV runs two logic ticks per drawn
// frame, and each tick updates every map sprite, although only the second
// tick's picture is ever shown. Here Spriteset_Map.update only counts the
// ticks; right before the frame is drawn (or snapshotted) it runs once per
// counted tick, so every per-tick counter in it (tile animation, battle
// animations on the map, balloons, weather, plugin pop-ups) still advances
// once per tick. Only the parts that copy game state into sprites run on the
// last of those passes: character sprites, and a stock Terrax light mask.
// Trade-off: a Terrax tint fade or light-grow steps once per drawn frame
// instead of once per tick.
function applyVisualsOncePerFrame(src) {
    var SM = Spriteset_Map.prototype, stockSmUpdate = SM.update;   // includes plugin hooks
    var pending = null, count = 0, flushing = false, lastPass = true;
    var stats = window.__hrpgVisualsOnce = { frames: 0, passes: 0, lightmask: false };
    SM.update = function() {
        if (flushing) return stockSmUpdate.apply(this, arguments);
        if (pending !== this) { pending = this; count = 0; }
        count++;
    };
    var lightmaskTried = false;
    function wrapLightmask(spriteset) {
        lightmaskTried = true;
        var lm = spriteset._lightmask, proto = lm && Object.getPrototypeOf(lm);
        if (!proto || src(proto.update) !== 'function(){this._updateMask();}') return;
        var lmUpdate = proto.update;
        proto.update = function() { if (lastPass) return lmUpdate.apply(this, arguments); };
        stats.lightmask = true;
    }
    function flush() {
        var s = pending, n = count;
        if (!s || !n) return;
        pending = null; count = 0;
        var scene = SceneManager._scene;
        if (!scene || scene._spriteset !== s) return;   // left the map: nothing to show
        if (!lightmaskTried) wrapLightmask(s);
        stats.frames++; stats.passes += n;
        flushing = true;
        try {
            if (n > 1 && s._tilemap && (!s._animationSprites || s._animationSprites.length === 0) &&
                (typeof $gameScreen === 'undefined' || !$gameScreen || $gameScreen.weatherType() === 'none')) {
                s._tilemap.animationCount += n - 1;
                setLastPass(true);
                s.update();
            } else {
                for (var k = 1; k <= n; k++) {
                    setLastPass(k === n);
                    s.update();   // through any later wrapper (profiler), back into stockSmUpdate
                }
            }
        } finally { flushing = false; setLastPass(true); }
    }
    var FLv = window.__hrpgFlags || (window.__hrpgFlags = {});
    var SC = Sprite_Character.prototype, scUpdate = SC.update;   // after section E
    var useSkipFlag = !!(scUpdate && scUpdate.__hrpgSupportsSkip);
    if (!useSkipFlag) {
        SC.update = function() { if (lastPass) return arguments.length === 0 ? scUpdate.call(this) : scUpdate.apply(this, arguments); };
        SC.update.__hrpgInner = scUpdate;   // the quiet-sprite check reads through this gate
    }
    function setLastPass(v) {
        lastPass = v;
        if (useSkipFlag) FLv.skipScUpdate = !v;
    }
    if (typeof SceneManager.renderScene === 'function') {
        var render = SceneManager.renderScene;
        SceneManager.renderScene = function() {
            // MV's own frame skip draws nothing; the ticks stay counted for the next draw.
            if (this.isCurrentSceneStarted() && !(Graphics._skipCount > 0)) flush();
            return render.apply(this, arguments);
        };
    } else if (typeof Graphics !== 'undefined' && typeof Graphics._canRender === 'function') {
        var canRender = Graphics._canRender;
        Graphics._canRender = function() {
            var ok = canRender.apply(this, arguments);
            if (ok && SceneManager._scene &&
                (typeof SceneManager.isCurrentSceneStarted === 'function'
                    ? SceneManager.isCurrentSceneStarted()
                    : (typeof SceneManager._scene.isStarted === 'function' && SceneManager._scene.isStarted()))) {
                flush();
            }
            return ok;
        };
    }
    window.__hrpgFlushMapVisuals = flush;
    var snap = Bitmap.snap;
    Bitmap.snap = function(stage) {
        if (stage && stage === SceneManager._scene) flush();
        return snap.apply(this, arguments);
    };
    Bitmap.snap.__hrpgOrigSnap = snap;
    console.log('[logic-fast] map visuals once per drawn frame on');
}

function __hrpgFnv(text) {
    var h = 0x811c9dc5;
    for (var i = 0; i < text.length; i++) {
        h ^= text.charCodeAt(i);
        h = Math.imul(h, 16777619) >>> 0;
    }
    return h;
}

function applyCompiledEvents(GI, skipStock, mzExec, enterPure, exitPure, sync) {
    function src(f) { return f ? String(f).replace(/\s+/g, '') : ''; }
    function srcLet(f) { return f ? String(f).replace(/\/\*[\s\S]*?\*\//g, '').replace(/\/\/[^\n]*/g, '').replace(/\b(?:const|let)\b/g, 'var').replace(/\s+/g, '') : ''; }
    // MV 1.x, MZ, and YEP_CoreEngine command111 (whitespace-free source hashed; it is 2.6 KB).
    var STOCK_111 = [1616495891, 467636640, 240403153, 4294665047];
    var yep111 = typeof Yanfly !== 'undefined' && Yanfly.Core && Yanfly.Core.Game_Interpreter_command111 &&
        __hrpgFnv(srcLet(GI.command111)) === 519637007 &&
        STOCK_111.indexOf(__hrpgFnv(src(Yanfly.Core.Game_Interpreter_command111))) >= 0 &&
        srcLet(Game_Switches.prototype.value) === 'function(switchId){return!!this._data[switchId];}';
    var if111 = skipStock && (STOCK_111.indexOf(__hrpgFnv(src(GI.command111))) >= 0 ||
                              STOCK_111.indexOf(__hrpgFnv(srcLet(GI.command111))) >= 0 ||
                              yep111);
    var else411 = skipStock &&
        srcLet(GI.command411) === 'function(){if(this._branch[this._indent]!==false){this.skipBranch();}returntrue;}';
    var freezeStock = srcLet(GI.checkFreeze) === 'function(){if(this._frameCount!==Graphics.frameCount){this._frameCount=Graphics.frameCount;this._freezeChecker=0;}if(this._freezeChecker++>=100000){returntrue;}else{returnfalse;}}';
    var GP = Game_Party.prototype, GA = Game_Actor.prototype, GIt = Game_Item.prototype;
    var containsStock = !Array.prototype.contains ||
        src(Array.prototype.contains) === 'function(element){returnthis.indexOf(element)>=0;}' ||
        src(Array.prototype.contains) === 'function(element){returnthis.includes(element);}';
    var partyStock = containsStock &&
        srcLet(GP.members) === 'function(){returnthis.inBattle()?this.battleMembers():this.allMembers();}' &&
        (srcLet(GP.allMembers) === 'function(){returnthis._actors.map(function(id){return$gameActors.actor(id);});}' ||
         srcLet(GP.allMembers) === 'function(){returnthis._actors.map(id=>$gameActors.actor(id));}') &&
        (srcLet(GP.battleMembers) === 'function(){returnthis.allMembers().slice(0,this.maxBattleMembers()).filter(function(actor){returnactor.isAppeared();});}' ||
         (srcLet(GP.battleMembers) === 'function(){returnthis.allBattleMembers().filter(actor=>actor.isAppeared());}' &&
          srcLet(GP.allBattleMembers) === 'function(){returnthis.allMembers().slice(0,this.maxBattleMembers());}'));
    var stockEqSrc1 = 'function(){returnthis._equips.map(function(item){returnitem.object();});}';
    var stockEqSrc2 = 'function(){returnthis._equips.map(item=>item.object());}';
    var gaEqSrc = srcLet(GA.equips);
    var equipsStockPlain = containsStock && (gaEqSrc === stockEqSrc1 || gaEqSrc === stockEqSrc2);
    var equipsYepCore = containsStock && !equipsStockPlain &&
        typeof Yanfly === 'object' && Yanfly && Yanfly.Equip &&
        typeof Yanfly.Equip.Game_Actor_equips === 'function' &&
        (srcLet(Yanfly.Equip.Game_Actor_equips) === stockEqSrc1 ||
         srcLet(Yanfly.Equip.Game_Actor_equips) === stockEqSrc2) &&
        gaEqSrc === 'function(){for(vari=0;i<this.currentClass().equipSlots.length;++i){if(this._equips[i]===undefined||this._equips[i]===null){this._equips[i]=newGame_Item();}}returnYanfly.Equip.Game_Actor_equips.call(this);}';
    var equipsStock = equipsStockPlain || equipsYepCore;
    var stockHwSrc1 = 'function(weapon){returnthis.weapons().contains(weapon);}';
    var stockHwSrc2 = 'function(weapon){returnthis.weapons().includes(weapon);}';
    var stockHaSrc1 = 'function(armor){returnthis.armors().contains(armor);}';
    var stockHaSrc2 = 'function(armor){returnthis.armors().includes(armor);}';
    var gaHwSrc = srcLet(GA.hasWeapon);
    var gaHaSrc = srcLet(GA.hasArmor);
    var yepItemCoreBase = typeof Yanfly === 'object' && Yanfly && Yanfly.Item &&
        typeof DataManager.isIndependent === 'function' &&
        srcLet(GA.hasBaseItem) === "function(baseItem){if(!DataManager.isIndependent(baseItem))returnfalse;vartype=(DataManager.isWeapon(baseItem))?'weapon':'armor';for(vari=0;i<this.equips().length;++i){varequip=this.equips()[i];if(!equip)continue;if(!equip.baseItemId)continue;if(DataManager.isWeapon(equip)&&type==='weapon'){if(equip.baseItemId===baseItem.id)returntrue;}elseif(DataManager.isArmor(equip)&&type==='armor'){if(equip.baseItemId===baseItem.id)returntrue;}}returnfalse;}";
    var weaponYepItem = yepItemCoreBase &&
        typeof Yanfly.Item.Game_Actor_hasWeapon === 'function' &&
        (srcLet(Yanfly.Item.Game_Actor_hasWeapon) === stockHwSrc1 || srcLet(Yanfly.Item.Game_Actor_hasWeapon) === stockHwSrc2) &&
        gaHwSrc === 'function(weapon){if(this.hasBaseItem(weapon))returntrue;returnYanfly.Item.Game_Actor_hasWeapon.call(this,weapon);}';
    var armorYepItem = yepItemCoreBase &&
        typeof Yanfly.Item.Game_Actor_hasArmor === 'function' &&
        (srcLet(Yanfly.Item.Game_Actor_hasArmor) === stockHaSrc1 || srcLet(Yanfly.Item.Game_Actor_hasArmor) === stockHaSrc2) &&
        gaHaSrc === 'function(armor){if(this.hasBaseItem(armor))returntrue;returnYanfly.Item.Game_Actor_hasArmor.call(this,armor);}';
    var weaponStock = equipsStock &&
        (gaHwSrc === stockHwSrc1 || gaHwSrc === stockHwSrc2 || weaponYepItem) &&
        (srcLet(GA.weapons) === 'function(){returnthis.equips().filter(function(item){returnitem&&DataManager.isWeapon(item);});}' ||
         srcLet(GA.weapons) === 'function(){returnthis.equips().filter(item=>item&&DataManager.isWeapon(item));}');
    var armorStock = equipsStock &&
        (gaHaSrc === stockHaSrc1 || gaHaSrc === stockHaSrc2 || armorYepItem) &&
        (srcLet(GA.armors) === 'function(){returnthis.equips().filter(function(item){returnitem&&DataManager.isArmor(item);});}' ||
         srcLet(GA.armors) === 'function(){returnthis.equips().filter(item=>item&&DataManager.isArmor(item));}');
    var itemObjStock = srcLet(GIt.object) === 'function(){if(this.isSkill()){return$dataSkills[this._itemId];}elseif(this.isItem()){return$dataItems[this._itemId];}elseif(this.isWeapon()){return$dataWeapons[this._itemId];}elseif(this.isArmor()){return$dataArmors[this._itemId];}else{returnnull;}}' &&
        srcLet(GIt.isWeapon).replace(/"/g, "'") === "function(){returnthis._dataClass==='weapon';}" &&
        srcLet(GIt.isArmor).replace(/"/g, "'") === "function(){returnthis._dataClass==='armor';}" &&
        srcLet(DataManager.isWeapon) === 'function(item){returnitem&&$dataWeapons.contains(item);}' ||
        srcLet(DataManager.isWeapon) === 'function(item){returnitem&&$dataWeapons.includes(item);}';
    var selfStock = srcLet(Game_SelfSwitches.prototype.value) === 'function(key){return!!this._data[key];}';
    var comment108Stock = (srcLet(GI.command108) === 'function(){this._comments=[this._params[0]];while(this.nextEventCode()===408){this._index++;this._comments.push(this.currentCommand().parameters[0]);}returntrue;}' ||
                           srcLet(GI.command108) === 'function(params){this._comments=[params[0]];while(this.nextEventCode()===408){this._index++;this._comments.push(this.currentCommand().parameters[0]);}returntrue;}') &&
        srcLet(GI.nextEventCode) === 'function(){varcommand=this._list[this._index+1];if(command){returncommand.code;}else{return0;}}';
    var sw121Stock = srcLet(GI.command121) === 'function(){for(vari=this._params[0];i<=this._params[1];i++){$gameSwitches.setValue(i,this._params[2]===0);}returntrue;}' ||
                     srcLet(GI.command121) === 'function(params){for(vari=params[0];i<=params[1];i++){$gameSwitches.setValue(i,params[2]===0);}returntrue;}';
    var stock122MV = 'function(){varvalue=0;switch(this._params[3]){case0:value=this._params[4];break;case1:value=$gameVariables.value(this._params[4]);break;case2:value=this._params[5]-this._params[4]+1;for(vari=this._params[0];i<=this._params[1];i++){this.operateVariable(i,this._params[2],this._params[4]+Math.randomInt(value));}returntrue;break;case3:value=this.gameDataOperand(this._params[4],this._params[5],this._params[6]);break;case4:value=eval(this._params[4]);break;}for(vari=this._params[0];i<=this._params[1];i++){this.operateVariable(i,this._params[2],value);}returntrue;}';
    var yep122 = typeof Yanfly !== 'undefined' && Yanfly.Core && Yanfly.Core.Game_Interpreter_command122 &&
        srcLet(GI.command122) === "function(){switch(this._params[3]){case4:varvalue=0;varcode=this._params[4];try{value=eval(code);}catch(e){Yanfly.Util.displayError(e,code,'CONTROLVARIABLESCRIPTERROR');}for(vari=this._params[0];i<=this._params[1];i++){this.operateVariable(i,this._params[2],value);}returntrue;break;}returnYanfly.Core.Game_Interpreter_command122.call(this);}" &&
        srcLet(Yanfly.Core.Game_Interpreter_command122) === stock122MV;
    var var122Stock = (srcLet(GI.command122) === stock122MV ||
                       yep122 ||
                       srcLet(GI.command122) === 'function(params){varstartId=params[0];varendId=params[1];varoperationType=params[2];varoperand=params[3];varvalue=0;varrandomMax=1;switch(operand){case0:value=params[4];break;case1:value=$gameVariables.value(params[4]);break;case2:value=params[4];randomMax=params[5]-params[4]+1;randomMax=Math.max(randomMax,1);break;case3:value=this.gameDataOperand(params[4],params[5],params[6]);break;case4:value=eval(params[4]);break;}for(vari=startId;i<=endId;i++){if(typeofvalue==="number"){varrealValue=value+Math.randomInt(randomMax);this.operateVariable(i,operationType,realValue);}else{this.operateVariable(i,operationType,value);}}returntrue;}') &&
        (srcLet(GI.operateVariable) === 'function(variableId,operationType,value){try{varoldValue=$gameVariables.value(variableId);switch(operationType){case0:$gameVariables.setValue(variableId,oldValue=value);break;case1:$gameVariables.setValue(variableId,oldValue+value);break;case2:$gameVariables.setValue(variableId,oldValue-value);break;case3:$gameVariables.setValue(variableId,oldValue*value);break;case4:$gameVariables.setValue(variableId,oldValue/value);break;case5:$gameVariables.setValue(variableId,oldValue%value);break;}}catch(e){$gameVariables.setValue(variableId,0);}}' ||
         srcLet(GI.operateVariable) === 'function(variableId,operationType,value){try{varoldValue=$gameVariables.value(variableId);switch(operationType){case0:$gameVariables.setValue(variableId,value);break;case1:$gameVariables.setValue(variableId,oldValue+value);break;case2:$gameVariables.setValue(variableId,oldValue-value);break;case3:$gameVariables.setValue(variableId,oldValue*value);break;case4:$gameVariables.setValue(variableId,oldValue/value);break;case5:$gameVariables.setValue(variableId,oldValue%value);break;}}catch(e){$gameVariables.setValue(variableId,0);}}');

    var wait230Stock = (srcLet(GI.command230) === 'function(){this.wait(this._params[0]);returntrue;}' ||
                        srcLet(GI.command230) === 'function(params){this.wait(params[0]);returntrue;}') &&
        srcLet(GI.wait) === 'function(duration){this._waitCount=duration;}';
    var ce117Stock = (srcLet(GI.command117) === 'function(){varcommonEvent=$dataCommonEvents[this._params[0]];if(commonEvent){vareventId=this.isOnCurrentMap()?this._eventId:0;this.setupChild(commonEvent.list,eventId);}returntrue;}' ||
                      srcLet(GI.command117) === 'function(params){varcommonEvent=$dataCommonEvents[params[0]];if(commonEvent){vareventId=this.isOnCurrentMap()?this._eventId:0;this.setupChild(commonEvent.list,eventId);}returntrue;}') &&
        srcLet(GI.isOnCurrentMap) === 'function(){returnthis._mapId===$gameMap.mapId();}';
    var setBattlerStock = sync ? !!sync.setBattlerStock : (GA && srcLet(GA.setBattlerImage) === 'function(battlerName){this._battlerName=battlerName;}');
    var setCharStock = sync ? !!sync.setCharStock : (GA && srcLet(GA.setCharacterImage) === 'function(characterName,characterIndex){this._characterName=characterName;this._characterIndex=characterIndex;}');
    var setFaceStock = sync ? !!sync.setFaceStock : (GA && srcLet(GA.setFaceImage) === 'function(faceName,faceIndex){this._faceName=faceName;this._faceIndex=faceIndex;}');
    var chgImg322Stock = setCharStock && setFaceStock && setBattlerStock &&
        (srcLet(GI.command322) === 'function(){varactor=$gameActors.actor(this._params[0]);if(actor){actor.setCharacterImage(this._params[1],this._params[2]);actor.setFaceImage(this._params[3],this._params[4]);actor.setBattlerImage(this._params[5]);}$gamePlayer.refresh();returntrue;}' ||
         srcLet(GI.command322) === 'function(params){varactor=$gameActors.actor(params[0]);if(actor){actor.setCharacterImage(params[1],params[2]);actor.setFaceImage(params[3],params[4]);actor.setBattlerImage(params[5]);}$gamePlayer.refresh();returntrue;}');
    var reSetBattler = /^\s*\$gameActors\.actor\(\s*0*(\d+)\s*\)\.setBattlerImage\(\s*(['"])([^'"]*)\2\s*\)\s*;?\s*$/;
    var reSetChar = /^\s*\$gameActors\.actor\(\s*0*(\d+)\s*\)\.setCharacterImage\(\s*(['"])([^'"]*)\2\s*,\s*(\d+)\s*\)\s*;?\s*$/;
    var reSetFace = /^\s*\$gameActors\.actor\(\s*0*(\d+)\s*\)\.setFaceImage\(\s*(['"])([^'"]*)\2\s*,\s*(\d+)\s*\)\s*;?\s*$/;
    var rePlayerRefresh = /^\s*\$gamePlayer\.refresh\(\s*\)\s*;?\s*$/;
    var reSetMoveSpeed = /^\s*\$gamePlayer\.setMoveSpeed\(\s*(\d+(?:\.\d+)?)\s*\)\s*;?\s*$/;
    var rePlayerMoving = /^\s*\$gamePlayer\.isMoving\(\s*\)\s*;?\s*$/;
    var rePlayerDashing = /^\s*\$gamePlayer\.isDashing\(\s*\)\s*;?\s*$/;
    var reInputPressed = /^\s*Input\.isPressed\(\s*(['"])([a-zA-Z0-9_]+)\1\s*\)\s*;?\s*$/;
    var reInputTriggered = /^\s*Input\.isTriggered\(\s*(['"])([a-zA-Z0-9_]+)\1\s*\)\s*;?\s*$/;
    var reActorNoWeapons = /^\s*\$gameActors\.actor\(\s*0*(\d+)\s*\)\.weapons\(\)\.length\s*===?\s*0\s*;?\s*$/;
    var reVisRangePure = /^\s*VISRANGE\s+(\S+)\s*$/i;
    var charDirStock = typeof Game_CharacterBase === 'function' &&
        srcLet(Game_CharacterBase.prototype.direction) === 'function(){returnthis._direction;}';
    var charMovingStock = typeof Game_CharacterBase === 'function' &&
        srcLet(Game_CharacterBase.prototype.isMoving) === 'function(){returnthis._realX!==this._x||this._realY!==this._y;}';
    var setMoveSpeedStock = typeof Game_CharacterBase === 'function' &&
        srcLet(Game_CharacterBase.prototype.setMoveSpeed) === 'function(moveSpeed){this._moveSpeed=moveSpeed;}';
    var charDashingStock = typeof Game_Player === 'function' &&
        typeof Game_Player.prototype.isDashing === 'function';

    // Opcodes. Pure ones (< OP_CALL) run back to back.
    var OP_NOP = 0, OP_IF = 1, OP_ELSE = 2, OP_COMMENT = 3, OP_SW = 4, OP_VAR = 5, OP_WAIT = 6, OP_CE = 7, OP_SET_IMG = 8, OP_CHG_IMG = 9, OP_PLAYER_REFRESH = 10, OP_SET_MOVE_SPEED = 11, OP_VISRANGE_NOOP = 12, OP_CALL = 13;
    // Branch condition kinds answered here.
    var C_SWITCH = 1, C_VAR = 2, C_SELF = 3, C_PARTY = 4, C_SKILL = 5, C_WEAPON = 6,
        C_ARMOR = 7, C_STATE = 8, C_BTN = 9, C_ITEM = 10, C_PWEAPON = 11, C_PARMOR = 12,
        C_CHAR_DIR = 13, C_PLAYER_MOVING = 14, C_PLAYER_DASHING = 15,
        C_SCRIPT_BTN_PRESSED = 16, C_SCRIPT_BTN_TRIGGERED = 17, C_ACTOR_NO_WEAPONS = 18;

    function conditionKind(p) {
        switch (p[0]) {
        case 0: return C_SWITCH;
        case 1: return C_VAR;
        case 2: return selfStock ? C_SELF : 0;
        case 4:
            switch (p[2]) {
            case 0: return partyStock ? C_PARTY : 0;
            case 3: return C_SKILL;
            case 4: return weaponStock ? C_WEAPON : 0;
            case 5: return armorStock ? C_ARMOR : 0;
            case 6: return C_STATE;
            }
            return 0;
        case 6: return charDirStock ? C_CHAR_DIR : 0;
        case 8: return C_ITEM;
        case 9: return C_PWEAPON;
        case 10: return C_PARMOR;
        case 11: return C_BTN;
        case 12:
            if (typeof p[1] === 'string') {
                if (charMovingStock && rePlayerMoving.test(p[1])) return C_PLAYER_MOVING;
                if (charDashingStock && rePlayerDashing.test(p[1])) return C_PLAYER_DASHING;
                var bm;
                if ((bm = reInputPressed.exec(p[1]))) { p.__hrpgBtn = bm[2]; return C_SCRIPT_BTN_PRESSED; }
                if ((bm = reInputTriggered.exec(p[1]))) { p.__hrpgBtn = bm[2]; return C_SCRIPT_BTN_TRIGGERED; }
                if (weaponStock && (bm = reActorNoWeapons.exec(p[1]))) { p.__hrpgActorId = +bm[1]; return C_ACTOR_NO_WEAPONS; }
            }
            return 0;
        }
        return 0;
    }

    var PROG = typeof Symbol === 'function' ? Symbol('hrpgProg') : '__hrpgProg';
    var names = [];
    function methodName(code) {
        var name = names[code];
        if (name === undefined) {
            name = Object.keys({['command' + code]: 0})[0];
            names[code] = name;
        }
        return name;
    }

    // Both native steppers stop before an unknown opcode. Leave untaken
    // blocks untouched until the interpreter reaches their first command.
    var OP_DEFER = 255;
    function compile(list) {
        var n = list.length;
        var ops = new Uint8Array(n), kinds = new Uint8Array(n), skip = new Int32Array(n);
        var argI32 = (typeof window !== 'undefined' && typeof window.__hrpgStepProg === 'function')
            ? new Int32Array(n * 6) : null;
        var prog = { list: list, n: n, cmds: list.slice(), ops: ops, kinds: kinds, skip: skip, argI32: argI32, imgArgs: null, ceMemo: null, segMemo: null };
        if (n >= 768) {
            // Only command codes and indentations are needed to determine
            // branch destinations. Classify scripts and pack native arguments
            // in blocks of eight as needed, including after native jumps.
            ops.fill(OP_DEFER);
            skip.fill(-1);
            var pending = -1;
            for (var i = 0; i < n; i++) {
                var c = list[i];
                while (pending >= 0 && !(c.indent > list[pending].indent)) {
                    var prev = skip[pending];
                    skip[pending] = i - 1;
                    pending = prev;
                }
                if (c.code === 111 || c.code === 411) {
                    skip[i] = pending;
                    pending = i;
                }
            }
            while (pending >= 0) {
                var next = skip[pending];
                skip[pending] = -1;
                pending = next;
            }
        } else {
            packRange(prog, 0, n, false);
        }
        try {
            Object.defineProperty(list, PROG, { value: prog, writable: true, configurable: true });
        } catch (e) {}
        return prog;
    }

    function packBlock(prog, index) {
        var start = index & ~7;
        packRange(prog, start, Math.min(prog.n, start + 8), true);
    }

    function packRange(prog, start, end, indexed) {
        var list = prog.cmds, n = prog.n, ops = prog.ops, kinds = prog.kinds;
        var argI32 = prog.argI32, skip = prog.skip;
        var mswC = argI32 && sync ? sync.metaSw() : null;
        var mvrC = argI32 && sync ? sync.metaVar() : null;
        var imgArgs = prog.imgArgs;
        // Use pending skip entries as a stack, ending each branch at the
        // first command at the same or a shallower indent. This avoids
        // rescanning deeply nested lists for every enclosing condition.
        var pending = -1;
        for (var i = start; i < end; i++) {
            var c = list[i], code = c.code;
            while (pending >= 0 && !(c.indent > list[pending].indent)) {
                var prev = skip[pending];
                skip[pending] = i - 1;
                pending = prev;
            }
            if (!indexed) skip[i] = -1;
            if (code === 111 && if111) {
                var kind = conditionKind(c.parameters);
                if (kind) { ops[i] = OP_IF; kinds[i] = kind; }
                else ops[i] = OP_CALL;
            } else if (code === 411 && else411) {
                ops[i] = OP_ELSE;
            } else if (code === 108 && comment108Stock) {
                ops[i] = OP_COMMENT;
            } else if (code === 121 && sw121Stock) {
                ops[i] = OP_SW;
            } else if (code === 122 && var122Stock && (c.parameters[3] === 0 || c.parameters[3] === 1 || c.parameters[3] === 3)) {
                ops[i] = OP_VAR;
            } else if (code === 230 && wait230Stock) {
                ops[i] = OP_WAIT;
            } else if (code === 117 && ce117Stock) {
                ops[i] = OP_CE;
            } else if (code === 322 && chgImg322Stock) {
                ops[i] = OP_CHG_IMG;
            } else if (code === 355 && (i + 1 >= n || list[i + 1].code !== 655) && typeof c.parameters[0] === 'string') {
                var line = c.parameters[0], m;
                if (setBattlerStock && (m = reSetBattler.exec(line))) {
                    ops[i] = OP_SET_IMG; kinds[i] = 1;
                    if (!imgArgs) imgArgs = {};
                    imgArgs[i] = [+m[1], m[3], 0];
                } else if (setCharStock && (m = reSetChar.exec(line))) {
                    ops[i] = OP_SET_IMG; kinds[i] = 2;
                    if (!imgArgs) imgArgs = {};
                    imgArgs[i] = [+m[1], m[3], +m[4]];
                } else if (setFaceStock && (m = reSetFace.exec(line))) {
                    ops[i] = OP_SET_IMG; kinds[i] = 3;
                    if (!imgArgs) imgArgs = {};
                    imgArgs[i] = [+m[1], m[3], +m[4]];
                } else if (rePlayerRefresh.test(line)) {
                    ops[i] = OP_PLAYER_REFRESH;
                } else if (setMoveSpeedStock && (m = reSetMoveSpeed.exec(line))) {
                    ops[i] = OP_SET_MOVE_SPEED;
                    if (!imgArgs) imgArgs = {};
                    imgArgs[i] = +m[1];
                } else {
                    ops[i] = OP_CALL;
                }
            } else if (code === 356 && typeof c.parameters[0] === 'string' && (m = reVisRangePure.exec(c.parameters[0]))) {
                ops[i] = OP_VISRANGE_NOOP;
                if (!imgArgs) imgArgs = {};
                imgArgs[i] = m[1];
            } else if (typeof GI[methodName(code)] !== 'function') {
                ops[i] = OP_NOP;   // no method: stock only steps past it
            } else {
                ops[i] = OP_CALL;
            }
            if (indexed) {
                if (ops[i] !== OP_IF && ops[i] !== OP_ELSE) skip[i] = -1;
                else if (skip[i] < 0) ops[i] = OP_CALL;
            } else if (ops[i] === OP_IF || ops[i] === OP_ELSE) {
                skip[i] = pending;
                pending = i;
            }
            if (argI32) {
                var ao = i * 6, cp = c.parameters, opi = ops[i];
                argI32[ao] = c.indent | 0;
                if (opi === OP_IF) {
                    var ki = kinds[i];
                    if (ki === C_SWITCH) {
                        argI32[ao + 1] = cp[1] | 0;
                        argI32[ao + 2] = cp[2] | 0;
                    } else if (ki === C_VAR && (cp[2] === 0 || cp[2] === 1) && (cp[3] | 0) === cp[3]) {
                        argI32[ao + 1] = cp[1] | 0;
                        argI32[ao + 2] = cp[2] | 0;
                        argI32[ao + 3] = cp[3] | 0;
                        argI32[ao + 4] = cp[4] | 0;
                    } else if (ki === C_VAR) {
                        argI32[ao + 4] = -1; // non-int32 rhs: let JS evaluate
                    }
                } else if (opi === OP_SW) {
                    var s0 = cp[0] | 0, s1 = cp[1] | 0, sSafe = (s0 >= 0 && s1 >= s0 && (s1 - s0) <= 64) ? 1 : 0;
                    if (sSafe && mswC) {
                        for (var si = s0; si <= s1; si++) { if (mswC[si]) { sSafe = 0; break; } }
                    }
                    argI32[ao + 1] = s0;
                    argI32[ao + 2] = s1;
                    argI32[ao + 3] = cp[2] === 0 ? 1 : 0;
                    argI32[ao + 4] = sSafe;
                } else if (opi === OP_VAR) {
                    var v0 = cp[0] | 0, v1 = cp[1] | 0;
                    var vSafe = ((cp[3] === 0 || cp[3] === 1) && v0 >= 0 && v1 >= v0 && (v1 - v0) <= 32 && (cp[4] | 0) === cp[4]);
                    if (vSafe && mvrC) {
                        for (var vi = v0; vi <= v1; vi++) { if (mvrC[vi]) { vSafe = false; break; } }
                        if (vSafe && cp[3] === 1 && mvrC[cp[4] | 0]) vSafe = false;
                    }
                    argI32[ao + 1] = v0;
                    argI32[ao + 2] = v1;
                    argI32[ao + 3] = cp[2] | 0;
                    argI32[ao + 4] = vSafe ? (cp[3] | 0) : -1;
                    argI32[ao + 5] = cp[4] | 0;
                } else if (opi === OP_COMMENT) {
                    var cj = i + 1;
                    while (cj < n && list[cj] && list[cj].code === 408) cj++;
                    argI32[ao + 1] = cj;
                } else if (opi === OP_WAIT) {
                    argI32[ao + 1] = cp[0] | 0;
                }
            }
        }
        // Unclosed branches must still go through the game's own handlers.
        while (pending >= 0) {
            var next = skip[pending];
            ops[pending] = OP_CALL;
            if (argI32) argI32.fill(0, pending * 6 + 1, pending * 6 + 6);
            skip[pending] = -1;
            pending = next;
        }
        prog.imgArgs = imgArgs;
    }

    function progFor(list) {
        var prog = list[PROG];
        if (prog === undefined || prog.n !== list.length) prog = compile(list);
        return prog;
    }

    function partyHas(actorId, actor) {
        var party = $gameParty, ids = party._actors, k = ids.indexOf(actorId);
        if (k < 0) return false;
        if (!party.inBattle()) return true;
        return k < party.maxBattleMembers() && actor.isAppeared();
    }

    var stockItemObjFn = itemObjStock ? GIt.object : null;
    function hasEquip(actor, item, isKind, cls, table) {
        if (!item) return false;
        var equips = actor._equips;
        var checkIndep = ((cls === 'weapon' && weaponYepItem) || (cls === 'armor' && armorYepItem)) &&
            DataManager.isIndependent(item);
        if (stockItemObjFn && GIt.object === stockItemObjFn) {
            for (var i = 0; i < equips.length; i++) {
                var eq = equips[i];
                if (!eq || eq._dataClass !== cls) continue;
                var obj0 = table[eq._itemId];
                if (obj0 && (obj0 === item || (checkIndep && obj0.baseItemId === item.id))) return true;
            }
            return false;
        }
        for (var k = 0; k < equips.length; k++) {
            var slot = equips[k];
            if (!slot) continue;
            var obj = slot.object();
            if (obj && (obj === item || (checkIndep && obj.baseItemId === item.id)) && isKind.call(DataManager, obj)) return true;
        }
        return false;
    }

    var actorStock = typeof Game_Actors === 'function' &&
        srcLet(Game_Actors.prototype.actor) === 'function(actorId){if($dataActors[actorId]){if(!this._data[actorId]){this._data[actorId]=newGame_Actor(actorId);}returnthis._data[actorId];}returnnull;}';
    var stockActorFn = actorStock ? Game_Actors.prototype.actor : null;

    var FLm = (typeof window !== 'undefined' ? window : globalThis).__hrpgFlags || ((typeof window !== 'undefined' ? window : globalThis).__hrpgFlags = {});
    var pureMemoStats = { hits: 0, records: 0, ceInline: 0, nativeSteps: 0 };
    (typeof window !== 'undefined' ? window : globalThis).__hrpgPureMemoStats = function() { return pureMemoStats; };

    // Scratch trace buffers for pure parallel interpreter memoization.
    var tActive = false, tPure = false, tUsesActor = false, tVisImg = null;
    var tSwIds = [], tSwVals = [], tVarIds = [], tVarVals = [], tSsKeys = [], tSsVals = [], tBtnKeys = [], tCharDeps = [];
    function isVisRangePureNoop(img) {
        if (typeof Galv === 'undefined' || !Galv || !Galv.VR) return false;
        if (typeof $gameSystem === 'undefined' || !$gameSystem || $gameSystem.galvVis !== img) return false;
        if (typeof SceneManager === 'undefined' || !SceneManager._scene) return false;
        var sp = SceneManager._scene._spriteset;
        return !!(sp && sp._galvVisRange);
    }
    var btnInputStock = typeof Input !== 'undefined' && typeof Input._currentState === 'object' &&
        srcLet(Input.isPressed) === "function(keyName){if(this._isEscapeCompatible(keyName)&&this.isPressed('escape')){returntrue;}else{return!!this._currentState[keyName];}}";
    function recBtn(key) {
        if (!tActive || !tPure) return;
        if (!btnInputStock || key === 'cancel' || key === 'menu' || key === 'escape') { tPure = false; return; }
        for (var k = 0; k < tBtnKeys.length; k++) { if (tBtnKeys[k] === key) return; }
        if (tBtnKeys.length >= 16) { tPure = false; return; }
        tBtnKeys.push(key);
    }
    function recChar(ch, prop, val) {
        if (!tActive || !tPure || !ch) return;
        for (var k = 0; k < tCharDeps.length; k += 3) {
            if (tCharDeps[k] === ch && tCharDeps[k + 1] === prop) return;
        }
        if (tCharDeps.length >= 64) { tPure = false; return; }
        tCharDeps.push(ch, prop, val);
    }
    function recSw(id, val) {
        if (!tActive || !tPure) return;
        var msw = sync ? sync.metaSw() : null;
        if (msw && msw[id]) { tPure = false; return; }
        for (var k = 0; k < tSwIds.length; k++) { if (tSwIds[k] === id) return; }
        if (tSwIds.length >= 384) { tPure = false; return; }
        tSwIds.push(id); tSwVals.push(val);
    }
    function recVar(id, val) {
        if (!tActive || !tPure) return;
        var mvr = sync ? sync.metaVar() : null;
        if (mvr && mvr[id]) { tPure = false; return; }
        if (typeof val === 'object' && val !== null) { tPure = false; return; }
        for (var k = 0; k < tVarIds.length; k++) { if (tVarIds[k] === id) return; }
        if (tVarIds.length >= 128) { tPure = false; return; }
        tVarIds.push(id); tVarVals.push(val);
    }
    function recSs(key, val) {
        if (!tActive || !tPure) return;
        for (var k = 0; k < tSsKeys.length; k++) { if (tSsKeys[k] === key) return; }
        if (tSsKeys.length >= 16) { tPure = false; return; }
        tSsKeys.push(key); tSsVals.push(val);
    }

    var nativeCheckMemo = (typeof window !== 'undefined' && typeof window.__hrpgCheckMemo === 'function')
        ? window.__hrpgCheckMemo : null;
    var nativeCheckMemoShadow = (typeof window !== 'undefined' && typeof window.__hrpgCheckMemoShadow === 'function' && sync && sync.syncShadows)
        ? window.__hrpgCheckMemoShadow : null;
    var nativeStepProg = (typeof window !== 'undefined' && typeof window.__hrpgStepProg === 'function')
        ? window.__hrpgStepProg : null;
    var nativeStepProgShadow = (typeof window !== 'undefined' && typeof window.__hrpgStepProgShadow === 'function' && sync && sync.syncShadows)
        ? window.__hrpgStepProgShadow : null;
    var nativeStepOut = (nativeStepProg || nativeStepProgShadow) ? new Int32Array(4) : null;

    function packMemoI32(swIds, swVals, varIds, varVals) {
        if (!nativeCheckMemoShadow && !nativeCheckMemo) return null;
        var ns = swIds.length, nv = varIds.length;
        var minCnt = nativeCheckMemoShadow ? 1 : 4;
        if (ns + nv < minCnt) return null;
        for (var k = 0; k < nv; k++) {
            var vv = varVals[k];
            if (typeof vv !== 'number' || (vv | 0) !== vv) return null;
        }
        var out = new Int32Array(2 + ns * 2 + nv * 2);
        var pos = 0;
        out[pos++] = ns;
        for (var i = 0; i < ns; i++) {
            out[pos++] = swIds[i] | 0;
            out[pos++] = swVals[i] ? 1 : 0;
        }
        out[pos++] = nv;
        for (var j = 0; j < nv; j++) {
            out[pos++] = varIds[j] | 0;
            out[pos++] = varVals[j] | 0;
        }
        return out;
    }

    function memoValid(m, list) {
        if (!m || FLm.noPureMemo || m.list !== list || m.n !== list.length) return false;
        var swData = $gameSwitches._data, varData = $gameVariables._data, ssData = $gameSelfSwitches._data;
        if (m.swData !== swData || m.varData !== varData || m.ssData !== ssData) return false;
        if (m.usesActor && (!sync || m.actorEpoch !== sync.actorEpoch || m.inBattle !== $gameParty.inBattle())) return false;
        if (m.visImg && !isVisRangePureNoop(m.visImg)) return false;
        var ids, vals, k;
        if (m.packedI32 && nativeCheckMemoShadow) {
            sync.syncShadows();
            if (!nativeCheckMemoShadow(m.packedI32, sync.getSwShadow(), sync.getVarShadow(), sync.getVarTag())) return false;
        } else if (m.packedI32 && nativeCheckMemo) {
            if (!nativeCheckMemo(m.packedI32, swData, varData)) return false;
        } else {
            ids = m.swIds; vals = m.swVals;
            for (k = 0; k < ids.length; k++) if (!!swData[ids[k]] !== vals[k]) return false;
            ids = m.varIds; vals = m.varVals;
            for (k = 0; k < ids.length; k++) if ((varData[ids[k]] || 0) !== vals[k]) return false;
        }
        ids = m.ssKeys; vals = m.ssVals;
        for (k = 0; k < ids.length; k++) if (!!ssData[ids[k]] !== vals[k]) return false;
        if (m.btnKeys && m.btnKeys.length) {
            var cur = Input._currentState;
            for (k = 0; k < m.btnKeys.length; k++) if (cur[m.btnKeys[k]]) return false;
        }
        if (m.charDeps && m.charDeps.length) {
            var cd = m.charDeps;
            for (k = 0; k < cd.length; k += 3) {
                var cch = cd[k], cp = cd[k + 1], cv = cd[k + 2];
                var actual;
                if (cp === 0) actual = cch._x;
                else if (cp === 1) actual = cch._y;
                else if (cp === 2) actual = cch._direction;
                else if (cp === 3) actual = (cch._realX !== cch._x || cch._realY !== cch._y);
                else if (cp === 4) actual = !!cch.isDashing();
                else actual = cch._moveSpeed;
                if (actual !== cv) return false;
            }
        }
        pureMemoStats.hits++;
        return true;
    }

    var interpMemoByObj = typeof WeakMap === 'function' ? new WeakMap() : null;
    var interpSegMemoByObj = typeof WeakMap === 'function' ? new WeakMap() : null;
    if (sync) {
        sync.checkCeMemo = function(list) {
            if (!list) return false;
            var prog = list[PROG];
            return !!(prog && prog.ceMemo && memoValid(prog.ceMemo, list));
        };
        sync.checkEvMemo = function(interp, list) {
            if (!list || !interp) return false;
            var m = interpMemoByObj ? interpMemoByObj.get(interp) : null;
            return !!(m && memoValid(m, list));
        };
    }

    function condition(interp, kind, p, evIdOverride, tmpVars) {
        switch (kind) {
        case C_SWITCH: {
            var sv = $gameSwitches.value(p[1]);
            if (tActive) recSw(p[1], !!sv);
            return sv === (p[2] === 0);
        }
        case C_VAR: {
            var v1;
            if (tmpVars && Object.prototype.hasOwnProperty.call(tmpVars, p[1])) {
                v1 = tmpVars[p[1]];
            } else {
                v1 = $gameVariables.value(p[1]);
                if (tActive) recVar(p[1], v1 || 0);
            }
            var v2;
            if (p[2] === 0) {
                v2 = p[3];
            } else if (tmpVars && Object.prototype.hasOwnProperty.call(tmpVars, p[3])) {
                v2 = tmpVars[p[3]];
            } else {
                v2 = $gameVariables.value(p[3]);
                if (tActive) recVar(p[3], v2 || 0);
            }
            switch (p[4]) {
            case 0: return v1 === v2;
            case 1: return v1 >= v2;
            case 2: return v1 <= v2;
            case 3: return v1 > v2;
            case 4: return v1 < v2;
            case 5: return v1 !== v2;
            }
            return false;
        }
        case C_SELF: {
            var eid = evIdOverride !== undefined ? evIdOverride : interp._eventId;
            if (eid > 0) {
                var skey = interp._mapId + ',' + eid + ',' + p[1];
                var ssv = !!$gameSelfSwitches._data[skey];
                if (tActive) recSs(skey, ssv);
                return ssv === (p[2] === 0);
            }
            return false;
        }
        case C_BTN: {
            var bres = false;
            switch (p[2] || 0) {
            case 0: bres = Input.isPressed(p[1]); break;
            case 1: bres = Input.isTriggered(p[1]); break;
            case 2: bres = Input.isRepeated(p[1]); break;
            }
            if (tActive) {
                if (bres) tPure = false;
                else recBtn(p[1]);
            }
            return bres;
        }
        case C_ITEM:
            if (tActive) tUsesActor = true;
            return $gameParty.hasItem($dataItems[p[1]]);
        case C_PWEAPON:
            if (tActive) tUsesActor = true;
            return $gameParty.hasItem($dataWeapons[p[1]], !!p[2]);
        case C_PARMOR:
            if (tActive) tUsesActor = true;
            return $gameParty.hasItem($dataArmors[p[1]], !!p[2]);
        case C_CHAR_DIR: {
            var dch = interp.character(p[1]);
            if (!dch) { if (tActive) tPure = false; return false; }
            var dir = dch._direction;
            if (tActive) recChar(dch, 2, dir);
            return dir === p[2];
        }
        case C_PLAYER_MOVING: {
            var plm = $gamePlayer;
            if (!plm) { if (tActive) tPure = false; return false; }
            var isMv = plm._realX !== plm._x || plm._realY !== plm._y;
            if (tActive) recChar(plm, 3, isMv);
            return isMv;
        }
        case C_PLAYER_DASHING: {
            var pld = $gamePlayer;
            if (!pld) { if (tActive) tPure = false; return false; }
            var isDs = !!pld.isDashing();
            if (tActive) recChar(pld, 4, isDs);
            return isDs;
        }
        case C_SCRIPT_BTN_PRESSED: {
            var sbn = p.__hrpgBtn;
            var sbr = Input.isPressed(sbn);
            if (tActive) {
                if (sbr) tPure = false;
                else recBtn(sbn);
            }
            return sbr;
        }
        case C_SCRIPT_BTN_TRIGGERED: {
            var sbtn = p.__hrpgBtn;
            var sbtr = Input.isTriggered(sbtn);
            if (tActive) {
                if (sbtr) tPure = false;
                else recBtn(sbtn);
            }
            return sbtr;
        }
        case C_ACTOR_NO_WEAPONS: {
            if (tActive) tUsesActor = true;
            var nawId = p.__hrpgActorId;
            var nawActor = (actorStock && $gameActors.actor === stockActorFn)
                ? ($gameActors._data[nawId] || $gameActors.actor(nawId))
                : $gameActors.actor(nawId);
            if (!nawActor) return true;
            var nawEq = nawActor._equips;
            if (!nawEq) return true;
            for (var nwi = 0, nwl = nawEq.length; nwi < nwl; nwi++) {
                var nws = nawEq[nwi];
                if (nws && nws._itemId > 0 && nws._dataClass === 'weapon') return false;
            }
            return true;
        }
        }
        if (tActive) tUsesActor = true;
        var actor = (actorStock && $gameActors.actor === stockActorFn)
            ? ($gameActors._data[p[1]] || $gameActors.actor(p[1]))
            : $gameActors.actor(p[1]);
        if (!actor) return false;
        switch (kind) {
        case C_PARTY: return partyHas(p[1], actor);
        case C_SKILL: return actor.hasSkill(p[3]);
        case C_WEAPON: return hasEquip(actor, $dataWeapons[p[3]], DataManager.isWeapon, 'weapon', $dataWeapons);
        case C_ARMOR: return hasEquip(actor, $dataArmors[p[3]], DataManager.isArmor, 'armor', $dataArmors);
        case C_STATE: return actor.isStateAffected(p[3]);
        }
        return false;
    }

    function isSetImgNoop(kind, arg) {
        var actor = (actorStock && $gameActors.actor === stockActorFn)
            ? ($gameActors._data[arg[0]] || $gameActors.actor(arg[0]))
            : $gameActors.actor(arg[0]);
        if (!actor) return true;
        if (kind === 1) return actor._battlerName === arg[1];
        if (kind === 2) return actor._characterName === arg[1] && actor._characterIndex === arg[2];
        if (kind === 3) return actor._faceName === arg[1] && actor._faceIndex === arg[2];
        return false;
    }

    function applySetImg(kind, arg) {
        var actor = (actorStock && $gameActors.actor === stockActorFn)
            ? ($gameActors._data[arg[0]] || $gameActors.actor(arg[0]))
            : $gameActors.actor(arg[0]);
        if (!actor) return;
        if (kind === 1) actor.setBattlerImage(arg[1]);
        else if (kind === 2) actor.setCharacterImage(arg[1], arg[2]);
        else if (kind === 3) actor.setFaceImage(arg[1], arg[2]);
    }

    // Synchronously run a stock command117 child Common Event only if its entire
    // taken path has ZERO net side effects. Supports speculative constant/var
    // OP_VAR arithmetic (e.g. Party_Check resetting a counter to 0 and adding
    // back to the same value): commits nothing if every modified variable ends
    // equal to its starting value, otherwise aborts with zero state mutated so
    // the caller falls back to stock this.setupChild(childList, childEventId).
    function tryRunChildPure(interp, childList, childEventId, depth, parentTmpVars) {
        if (!childList || depth > 6) return false;
        var cprog = progFor(childList);
        var cops = cprog.ops, ckinds = cprog.kinds, cskips = cprog.skip, ccmds = cprog.cmds, cn = cprog.n, cimg = cprog.imgArgs;
        var cbranch = {}, ci = 0;
        var swData = $gameSwitches._data, varData = $gameVariables._data;
        var msw = sync ? sync.metaSw() : null;
        var mvr = sync ? sync.metaVar() : null;
        var tmpVars = parentTmpVars || null;
        var ownedTmp = !parentTmpVars;
        while (ci < cn) {
            var cc = childList[ci];
            if (cc !== ccmds[ci]) { cprog = compile(childList); cops = cprog.ops; ckinds = cprog.kinds; cskips = cprog.skip; ccmds = cprog.cmds; cn = cprog.n; cimg = cprog.imgArgs; continue; }
            if (cops[ci] === OP_DEFER) { packBlock(cprog, ci); cimg = cprog.imgArgs; }
            var cop = cops[ci];
            if (cop === OP_IF) {
                var cres = condition(interp, ckinds[ci], cc.parameters, childEventId, tmpVars);
                cbranch[cc.indent] = cres;
                ci = cres === false ? cskips[ci] + 1 : ci + 1;
            } else if (cop === OP_ELSE) {
                ci = cbranch[cc.indent] !== false ? cskips[ci] + 1 : ci + 1;
            } else if (cop === OP_NOP) {
                ci++;
            } else if (cop === OP_COMMENT) {
                while (ci + 1 < cn && childList[ci + 1].code === 408) ci++;
                ci++;
            } else if (cop === OP_SW) {
                var cp = cc.parameters, cswVal = cp[2] === 0;
                for (var cs = cp[0]; cs <= cp[1]; cs++) {
                    if ((msw && msw[cs]) || !!swData[cs] !== cswVal) return false;
                    recSw(cs, cswVal);
                }
                ci++;
            } else if (cop === OP_VAR) {
                var vp = cc.parameters;
                // Only handle pure constant (0) or variable (1) operands speculatively.
                if (vp[3] !== 0 && vp[3] !== 1) return false;
                var vop;
                if (vp[3] === 0) {
                    vop = vp[4];
                } else {
                    if (tmpVars && Object.prototype.hasOwnProperty.call(tmpVars, vp[4])) {
                        vop = tmpVars[vp[4]];
                    } else {
                        if (mvr && mvr[vp[4]]) return false;
                        vop = $gameVariables.value(vp[4]);
                        recVar(vp[4], vop || 0);
                    }
                }
                if (!tmpVars) tmpVars = {};
                for (var vid = vp[0]; vid <= vp[1]; vid++) {
                    if (mvr && mvr[vid]) return false;
                    var curV;
                    if (Object.prototype.hasOwnProperty.call(tmpVars, vid)) {
                        curV = tmpVars[vid];
                    } else {
                        curV = varData[vid] || 0;
                        if (typeof curV !== 'number') return false;
                        recVar(vid, curV);
                    }
                    var nextV;
                    switch (vp[2]) {
                    case 0: nextV = vop; break;
                    case 1: nextV = curV + vop; break;
                    case 2: nextV = curV - vop; break;
                    case 3: nextV = curV * vop; break;
                    case 4: if (vop === 0) return false; nextV = curV / vop; break;
                    case 5: if (vop === 0) return false; nextV = curV % vop; break;
                    default: return false;
                    }
                    if (typeof nextV !== 'number' || !isFinite(nextV)) return false;
                    tmpVars[vid] = nextV;
                }
                ci++;
            } else if (cop === OP_SET_IMG) {
                if (!cimg || !isSetImgNoop(ckinds[ci], cimg[ci])) return false;
                tUsesActor = true;
                ci++;
            } else if (cop === OP_CHG_IMG) {
                var cp2 = cc.parameters;
                var ca = (actorStock && $gameActors.actor === stockActorFn) ? ($gameActors._data[cp2[0]] || $gameActors.actor(cp2[0])) : $gameActors.actor(cp2[0]);
                if (ca && (ca._characterName !== cp2[1] || ca._characterIndex !== cp2[2] || ca._faceName !== cp2[3] || ca._faceIndex !== cp2[4] || ca._battlerName !== cp2[5])) return false;
                tUsesActor = true;
                ci++;
            } else if (cop === OP_SET_MOVE_SPEED) {
                var csp = cimg && cimg[ci];
                if (!$gamePlayer || $gamePlayer._moveSpeed !== csp) return false;
                recChar($gamePlayer, 5, csp);
                ci++;
            } else if (cop === OP_VISRANGE_NOOP) {
                var cvimg = cimg && cimg[ci];
                if (!cvimg || !isVisRangePureNoop(cvimg)) return false;
                if (tVisImg && tVisImg !== cvimg) return false;
                tVisImg = cvimg;
                ci++;
            } else if (cop === OP_CE) {
                var sub = $dataCommonEvents[cc.parameters[0]];
                if (sub && sub.list && !tryRunChildPure(interp, sub.list, childEventId, depth + 1, tmpVars)) return false;
                ci++;
            } else {
                return false;
            }
        }
        if (ownedTmp && tmpVars) {
            var keys = Object.keys(tmpVars);
            for (var ki = 0; ki < keys.length; ki++) {
                var kvid = +keys[ki];
                if (tmpVars[kvid] !== (varData[kvid] || 0)) return false;
            }
        }
        pureMemoStats.ceInline++;
        return true;
    }

    var stats = (typeof window !== 'undefined' ? window : globalThis).__hrpgCompiledEvents = { fused: 0, calls: 0 };
    var termStock = srcLet(GI.terminate).replace(/"/g, "'") === "function(){this._list=null;this._comments='';}";
    var stockTermFn = termStock ? GI.terminate : null;
    var smChangingStock0 = typeof SceneManager !== 'undefined' &&
        srcLet(SceneManager.isSceneChanging) === 'function(){returnthis._exiting||!!this._nextScene;}';
    var f_smCh0 = smChangingStock0 ? SceneManager.isSceneChanging : null;

    GI.executeCommand = function() {
        var list = this._list, i = this._index;
        if (!list[i]) {
            this.terminate();
            return true;
        }
        var prog = progFor(list);
        var ops = prog.ops, kinds = prog.kinds, skips = prog.skip, cmds = prog.cmds, n = prog.n, fused = 0, command;
        var startIdx = i;
        var topLevel = !FLm.noPureMemo && !this._childInterpreter && !(this._waitCount > 0) && !this._waitMode && this._depth === 0;
        if (topLevel && sync) {
            var smMap = this._eventId === 0 ? prog.segMemo : (interpSegMemoByObj ? interpSegMemoByObj.get(this) : null);
            var sm = (i === 0 ? (this._eventId === 0 ? prog.ceMemo : (interpMemoByObj ? interpMemoByObj.get(this) : null)) : null) ||
                     (smMap ? smMap[i] : null);
            if (sm && memoValid(sm, list)) {
                if (sm.terminate) {
                    if (termStock && this.terminate === stockTermFn) {
                        this._list = null;
                        this._comments = '';
                    } else {
                        this.terminate();
                    }
                    return true;
                }
                this._index = sm.endIndex;
                this._waitCount = sm.waitCount;
                return true;
            }
        }
        var canTrace = topLevel && (i === 0 || (i > 0 && ops[i - 1] === OP_WAIT));
        var hitWaitDur = -1;
        if (canTrace) {
            tActive = true; tPure = true; tUsesActor = false; tVisImg = null;
            tSwIds.length = 0; tSwVals.length = 0;
            tVarIds.length = 0; tVarVals.length = 0;
            tSsKeys.length = 0; tSsVals.length = 0; tBtnKeys.length = 0; tCharDeps.length = 0;
        } else {
            tActive = false;
        }
        if (enterPure) enterPure();
        // Pure commands back to back.
        while (i < n) {
            command = list[i];
            if (command !== cmds[i]) { prog = compile(list); ops = prog.ops; kinds = prog.kinds; skips = prog.skip; cmds = prog.cmds; n = prog.n; continue; }
            if (ops[i] === OP_DEFER) packBlock(prog, i);
            if ((!tActive || !tPure) && (nativeStepProgShadow || nativeStepProg) && prog.argI32 && list.length === n) {
                var nf = 0;
                if (nativeStepProgShadow) {
                    sync.syncShadows();
                    nf = nativeStepProgShadow(ops, kinds, skips, prog.argI32, i, n,
                        sync.getSwShadow(), sync.getVarShadow(), sync.getVarTag(), this._branch, nativeStepOut);
                } else {
                    nf = nativeStepProg(ops, kinds, skips, prog.argI32, i, n,
                        $gameSwitches._data, $gameVariables._data, this._branch, nativeStepOut);
                }
                if (nf > 0) {
                    pureMemoStats.nativeSteps += nf;
                    i = nativeStepOut[0];
                    fused += nf;
                    if (nativeStepOut[3] >= 0) this._indent = nativeStepOut[3];
                    if (nativeStepOut[1] >= 0) {
                        this._waitCount = nativeStepOut[1];
                        break;
                    }
                    if (i >= n) break;
                    command = list[i];
                    if (command !== cmds[i]) { prog = compile(list); ops = prog.ops; kinds = prog.kinds; skips = prog.skip; cmds = prog.cmds; n = prog.n; continue; }
                    if (ops[i] === OP_DEFER) packBlock(prog, i);
                }
            }
            var op = ops[i];
            if (op >= OP_CALL) { tPure = false; break; }
            var p = command.parameters;
            if (!mzExec) this._params = p;
            this._indent = command.indent;
            if (op === OP_IF) {
                var result = condition(this, kinds[i], p);
                this._branch[command.indent] = result;
                i = result === false ? skips[i] + 1 : i + 1;
            } else if (op === OP_ELSE) {
                i = this._branch[command.indent] !== false ? skips[i] + 1 : i + 1;
            } else if (op === OP_COMMENT) {
                var comments = [p[0]];
                while (i + 1 < n && list[i + 1].code === 408) {
                    i++;
                    comments.push(list[i].parameters[0]);
                }
                this._comments = comments;
                i++;
            } else if (op === OP_SW) {
                var swVal = p[2] === 0;
                var swData = $gameSwitches._data;
                var msw = sync ? sync.metaSw() : null;
                var anyWrite = false;
                for (var s = p[0]; s <= p[1]; s++) {
                    if ((msw && msw[s]) || !!swData[s] !== swVal) {
                        anyWrite = true;
                        $gameSwitches.setValue(s, swVal);
                    } else if (tActive && tPure) {
                        recSw(s, swVal);
                    }
                }
                if (anyWrite) { tPure = false; if (enterPure) enterPure(); }
                i++;
            } else if (op === OP_VAR) {
                var val, varPureSrc = false;
                if (p[3] === 0) {
                    val = p[4];
                    varPureSrc = true;
                } else if (p[3] === 1) {
                    val = $gameVariables.value(p[4]);
                    if (tActive && tPure) recVar(p[4], val || 0);
                    varPureSrc = true;
                } else if (p[3] === 3 && p[4] === 5 && (p[6] === 0 || p[6] === 1 || p[6] === 2)) {
                    var cch = this.character(p[5]);
                    if (cch) {
                        val = p[6] === 0 ? cch._x : (p[6] === 1 ? cch._y : cch._direction);
                        if (tActive && tPure) recChar(cch, p[6], val);
                        varPureSrc = true;
                    } else {
                        val = 0;
                    }
                } else if (p[3] === 3 && (p[4] === 3 || p[4] === 0)) {
                    val = this.gameDataOperand(p[4], p[5], p[6]);
                    if (tActive && tPure) tUsesActor = true;
                    varPureSrc = true;
                } else {
                    val = this.gameDataOperand(p[4], p[5], p[6]);
                }
                if (p[2] === 0 && varPureSrc) {
                    var vData = $gameVariables._data;
                    var mvr = sync ? sync.metaVar() : null;
                    var anyVWrite = false;
                    for (var v = p[0]; v <= p[1]; v++) {
                        if ((mvr && mvr[v]) || vData[v] !== val) {
                            anyVWrite = true;
                            this.operateVariable(v, 0, val);
                        } else if (tActive && tPure) {
                            recVar(v, val);
                        }
                    }
                    if (anyVWrite) { tPure = false; if (enterPure) enterPure(); }
                } else {
                    tPure = false;
                    for (var v2 = p[0]; v2 <= p[1]; v2++) this.operateVariable(v2, p[2], val);
                    if (enterPure) enterPure();
                }
                i++;
            } else if (op === OP_WAIT) {
                if (tActive && tPure && fused > 0) {
                    hitWaitDur = p[0];
                } else {
                    tPure = false;
                }
                this._waitCount = p[0];
                i++;
            } else if (op === OP_SET_IMG) {
                var imgArg = prog.imgArgs && prog.imgArgs[i];
                if (imgArg && isSetImgNoop(kinds[i], imgArg)) {
                    if (tActive) tUsesActor = true;
                } else {
                    tPure = false;
                    if (imgArg) applySetImg(kinds[i], imgArg);
                }
                i++;
            } else if (op === OP_CHG_IMG) {
                var ia = (actorStock && $gameActors.actor === stockActorFn)
                    ? ($gameActors._data[p[0]] || $gameActors.actor(p[0]))
                    : $gameActors.actor(p[0]);
                if (!ia || (ia._characterName === p[1] && ia._characterIndex === p[2] &&
                    ia._faceName === p[3] && ia._faceIndex === p[4] && ia._battlerName === p[5])) {
                    if (tActive) tUsesActor = true;
                } else {
                    tPure = false;
                    ia.setCharacterImage(p[1], p[2]);
                    ia.setFaceImage(p[3], p[4]);
                    ia.setBattlerImage(p[5]);
                    $gamePlayer.refresh();
                }
                i++;
            } else if (op === OP_PLAYER_REFRESH) {
                if (sync && sync.lastPlayerRefreshEpoch === sync.actorEpoch &&
                    sync.lastPlayerObj === $gamePlayer &&
                    $gamePlayer && $gamePlayer.refresh === sync.wrappedPlayerRefresh) {
                    if (tActive) tUsesActor = true;
                } else {
                    tPure = false;
                    $gamePlayer.refresh();
                }
                i++;
            } else if (op === OP_SET_MOVE_SPEED) {
                var spVal = prog.imgArgs && prog.imgArgs[i];
                if ($gamePlayer && $gamePlayer._moveSpeed === spVal) {
                    if (tActive && tPure) recChar($gamePlayer, 5, spVal);
                } else {
                    tPure = false;
                    if ($gamePlayer) $gamePlayer.setMoveSpeed(spVal);
                }
                i++;
            } else if (op === OP_VISRANGE_NOOP) {
                var vimg = prog.imgArgs && prog.imgArgs[i];
                if (vimg && isVisRangePureNoop(vimg)) {
                    if (tActive && tPure) {
                        if (tVisImg && tVisImg !== vimg) tPure = false;
                        else tVisImg = vimg;
                    }
                    i++;
                } else {
                    tPure = false;
                    break;
                }
            } else if (op === OP_CE) {
                var cev = $dataCommonEvents[p[0]];
                if (cev && cev.list) {
                    var ceEvId = this._mapId === $gameMap.mapId() ? this._eventId : 0;
                    if (tActive && tPure && tryRunChildPure(this, cev.list, ceEvId, 1)) {
                        i++;
                    } else {
                        tPure = false;
                        this.setupChild(cev.list, ceEvId);
                        i++;
                        fused++;
                        break;
                    }
                } else {
                    i++;
                }
            } else {
                i++;
            }
            fused++;
            // The checks update() makes between commands must still pass.
            if (this._childInterpreter || this._waitCount > 0 || this._waitMode) break;
        }
        var savePure = tActive && tPure;
        tActive = false;
        if (exitPure) exitPure();
        this._index = i;
        var termNow = fused > 0 && i >= n && termStock && this.terminate === stockTermFn &&
            !this._childInterpreter && !(this._waitCount > 0) && !this._waitMode &&
            (!smChangingStock0 || (SceneManager.isSceneChanging === f_smCh0 && !(SceneManager._exiting || SceneManager._nextScene)));
        if (fused && freezeStock) {
            // Count them toward MV's freeze guard as stock would (it resets per frame).
            if (this._frameCount !== Graphics.frameCount) {
                this._frameCount = Graphics.frameCount;
                this._freezeChecker = 0;
            }
            if (termNow && this._freezeChecker + fused < 100000) {
                this._freezeChecker += fused;
                this._list = null;
                this._comments = '';
            } else {
                this._freezeChecker += fused - 1;
                termNow = false;
            }
        } else if (termNow) {
            this._list = null;
            this._comments = '';
        }
        if (savePure && sync && (termNow || hitWaitDur >= 0)) {
            var swIdsCopy = tSwIds.slice(), swValsCopy = tSwVals.slice();
            var varIdsCopy = tVarIds.slice(), varValsCopy = tVarVals.slice();
            var memo = {
                list: list, n: n,
                swData: $gameSwitches._data, varData: $gameVariables._data, ssData: $gameSelfSwitches._data,
                swIds: swIdsCopy, swVals: swValsCopy,
                varIds: varIdsCopy, varVals: varValsCopy,
                packedI32: packMemoI32(swIdsCopy, swValsCopy, varIdsCopy, varValsCopy),
                ssKeys: tSsKeys.slice(), ssVals: tSsVals.slice(),
                btnKeys: tBtnKeys.length ? tBtnKeys.slice() : null,
                charDeps: tCharDeps.length ? tCharDeps.slice() : null,
                usesActor: tUsesActor,
                actorEpoch: sync.actorEpoch,
                inBattle: tUsesActor ? $gameParty.inBattle() : false,
                visImg: tVisImg,
                terminate: termNow,
                endIndex: i,
                waitCount: hitWaitDur >= 0 ? hitWaitDur : 0
            };
            if (startIdx === 0 && termNow) {
                if (this._eventId === 0) prog.ceMemo = memo;
                else if (interpMemoByObj) interpMemoByObj.set(this, memo);
            } else {
                if (this._eventId === 0) {
                    if (!prog.segMemo) prog.segMemo = {};
                    prog.segMemo[startIdx] = memo;
                } else if (interpSegMemoByObj) {
                    var segObj = interpSegMemoByObj.get(this);
                    if (!segObj) { segObj = {}; interpSegMemoByObj.set(this, segObj); }
                    segObj[startIdx] = memo;
                }
            }
            pureMemoStats.records++;
        }
        stats.fused += fused;
        if (fused) return true;   // back to update(): it checks, then calls us again
        // One command through its own method, exactly as stock executeCommand.
        command = list[i];
        if (sync && command.code === 355) {
            var s355 = command.parameters && command.parameters[0];
            if (typeof s355 === 'string' && /_(?:actors|skills|states|equips|items|weapons|armors)\b/.test(s355))
                sync.actorEpoch++;
        }
        stats.calls++;
        if (!mzExec) this._params = command.parameters;
        this._indent = command.indent;
        var name = methodName(command.code);
        if (typeof this[name] === 'function') {
            if (!(mzExec ? this[name](command.parameters) : this[name]())) return false;
        }
        this._index++;
        return true;
    };

    var giUpdStock = srcLet(GI.update) === 'function(){while(this.isRunning()){if(this.updateChild()||this.updateWait()){break;}if(SceneManager.isSceneChanging()){break;}if(!this.executeCommand()){break;}if(this.checkFreeze()){break;}}}' &&
        srcLet(GI.isRunning) === 'function(){return!!this._list;}' &&
        srcLet(GI.updateChild) === 'function(){if(this._childInterpreter){this._childInterpreter.update();if(this._childInterpreter.isRunning()){returntrue;}else{this._childInterpreter=null;}}returnfalse;}' &&
        srcLet(GI.updateWait) === 'function(){returnthis.updateWaitCount()||this.updateWaitMode();}' &&
        srcLet(GI.updateWaitCount) === 'function(){if(this._waitCount>0){this._waitCount--;returntrue;}returnfalse;}' &&
        freezeStock;
    var smChangingStock = typeof SceneManager !== 'undefined' &&
        srcLet(SceneManager.isSceneChanging) === 'function(){returnthis._exiting||!!this._nextScene;}';
    var uwmSrc = srcLet(GI.updateWaitMode);
    var waitModeEmptyNoop = uwmSrc.indexOf('function(){varwaiting=false;switch(this._waitMode){') === 0 ||
        uwmSrc.indexOf('function(){varcharacter=null;varwaiting=false;switch(this._waitMode){') === 0 ||
        (uwmSrc === "function(){if(this._waitMode==='gab'){returnthis.isGabRunning();}else{returnYanfly.Gab.Game_Interpreter_updateWaitMode.call(this);}}" &&
         typeof Yanfly !== 'undefined' && Yanfly.Gab &&
         srcLet(Yanfly.Gab.Game_Interpreter_updateWaitMode).indexOf('function(){varwaiting=false;switch(this._waitMode){') === 0);
    if (giUpdStock) {
        var f_giUpd = GI.update, f_giRun = GI.isRunning, f_giCh = GI.updateChild,
            f_giW = GI.updateWait, f_giWc = GI.updateWaitCount, f_giWm = GI.updateWaitMode,
            f_giFr = GI.checkFreeze, f_smCh = smChangingStock ? SceneManager.isSceneChanging : null;
        GI.update = function() {
            if (this.isRunning !== f_giRun || this.updateChild !== f_giCh || this.updateWait !== f_giW ||
                this.updateWaitCount !== f_giWc || this.checkFreeze !== f_giFr) {
                return f_giUpd.call(this);
            }
            var fastWm = waitModeEmptyNoop && this.updateWaitMode === f_giWm;
            var fastSm = smChangingStock && SceneManager.isSceneChanging === f_smCh;
            while (this._list) {
                if (this._childInterpreter && this.updateChild()) break;
                if (this._waitCount > 0) {
                    this._waitCount--;
                    break;
                }
                if (fastWm ? (this._waitMode && this.updateWaitMode()) : this.updateWaitMode()) break;
                if (fastSm ? (SceneManager._exiting || SceneManager._nextScene) : SceneManager.isSceneChanging()) break;
                if (!this.executeCommand()) break;
                if (this._frameCount !== Graphics.frameCount) {
                    this._frameCount = Graphics.frameCount;
                    this._freezeChecker = 0;
                }
                if (this._freezeChecker++ >= 100000) break;
            }
        };
    }

    console.log('[logic-fast] compiled event lists on (if=' + if111 + ' else=' + else411 +
        ' party=' + partyStock + ' weapon=' + weaponStock + ' armor=' + armorStock + ' self=' + selfStock +
        ' sw121=' + sw121Stock + ' var122=' + var122Stock + ' wait230=' + wait230Stock +
        ' giUpd=' + giUpdStock + ' wmSkip=' + waitModeEmptyNoop + ')');
}

// True when no plugin can show anything on the sprite of an event without a
// graphic: every step that could add a child or draw something is stock MV/MZ,
// or a known plugin layer that only changes the sprite's own (blank) image.
// Name labels, damage popups, lights, icons... replace one of these steps
// (TMNamePop, CharacterPopupDamage, KNS_EventIcon, TMAnimeLight, #71).
var CHAR_SPRITE_STEPS = ['initialize', 'initMembers', 'setCharacter', 'update', 'updateBitmap', 'updateFrame',
    'updatePosition', 'updateAnimation', 'updateBalloon', 'updateOther', 'updateVisibility'];
function blankCharSpriteShowsNothing(steps, srcLet) {
    var CALL = '.call(this);';
    var blank = {
        initialize: ['function(character){Sprite_Base.prototype.initialize.call(this);this.initMembers();this.setCharacter(character);}',
                     'function(character){Sprite.prototype.initialize.call(this);this.initMembers();this.setCharacter(character);}'],
        initMembers: ['function(){this.anchor.x=0.5;this.anchor.y=1;this._character=null;this._balloonDuration=0;this._tilesetId=0;this._upperBody=null;this._lowerBody=null;}'],
        setCharacter: ['function(character){this._character=character;}'],
        update: ['function(){Sprite_Base.prototype.update.call(this);this.updateBitmap();this.updateFrame();this.updatePosition();this.updateAnimation();this.updateBalloon();this.updateOther();}',
                 'function(){Sprite.prototype.update.call(this);this.updateBitmap();this.updateFrame();this.updatePosition();this.updateOther();this.updateVisibility();}'],
        updateBitmap: ['function(){if(this.isImageChanged()){this._tilesetId=$gameMap.tilesetId();this._tileId=this._character.tileId();this._characterName=this._character.characterName();this._characterIndex=this._character.characterIndex();if(this._tileId>0){this.setTileBitmap();}else{this.setCharacterBitmap();}}}',
                       'function(){Sprite_Character_updateBitmap.call(this);if(this.bitmap){this.bitmap.smooth=false;}}',   // GRB_NoCharSmoothingOnZoom
                       'function(){varimageChanged=this.isImageChanged();UltraMode7_Sprite_Character_prototype_updateBitmap.call(this);if($gameMap.useUltraMode7&&imageChanged&&this.bitmap){this.bitmap.smooth=!UltraMode7.CHARACTERS_PIXELATED;}}'],
        updateFrame: ['function(){if(this._tileId>0){this.updateTileFrame();}else{this.updateCharacterFrame();}}'],
        updatePosition: ['function(){this.x=this._character.screenX();this.y=this._character.screenY();this.z=this._character.screenZ();}',
                         'function(){UltraMode7_Sprite_Character_prototype_updatePosition.call(this);if(!$gameMap.useUltraMode7){return;}varscale=this._character.screenScale();this.scale.x=scale;this.scale.y=scale;this.rotation=Math.PI*$gameMap.ultraMode7Roll/180;}'],
        updateAnimation: ['function(){this.setupAnimation();if(!this.isAnimationPlaying()){this._character.endAnimation();}if(!this.isBalloonPlaying()){this._character.endBalloon();}}'],
        updateBalloon: ['function(){this.setupBalloon();if(this._balloonSprite){this._balloonSprite.x=this.x;this._balloonSprite.y=this.y-this.height;if(!this._balloonSprite.isPlaying()){this.endBalloon();}}}',
                        'function(){this.setupBalloon();if(this._balloonSprite){this._balloonSprite.x=this.x;this._balloonSprite.y=this.y-55;if(!this._balloonSprite.isPlaying()){this.endBalloon();}}}'],   // In Stars and Time
        updateOther: ['function(){this.opacity=this._character.opacity();this.blendMode=this._character.blendMode();this._bushDepth=this._character.bushDepth();}'],
        updateVisibility: ['function(){Sprite_Base.prototype.updateVisibility.call(this);if(this._character.isTransparent()){this.visible=false;}}',
                           'function(){Sprite.prototype.updateVisibility.call(this);if(this.isEmptyCharacter()||this._character.isTransparent()){this.visible=false;}}',
                           'function(){UltraMode7_Sprite_Character_prototype_updateVisibility.call(this);if(!$gameMap.useUltraMode7){return;}if(!this._character.isUltraMode7Visible()){this.visible=false;}}']
    };
    // Layers whose inner function is public, so the whole chain can be read.
    // Mini labels come from an event comment, which keeps the sprite; OMORI's
    // icons are asked for by calls that create the sprite (ensureEvSprite).
    var O = typeof Olivia === 'object' && Olivia && Olivia.HorrorEffects,
        Y = typeof Yanfly === 'object' && Yanfly && Yanfly.EML,
        T = typeof _TDS_ === 'object' && _TDS_ && _TDS_.OmoriBASE,
        L = typeof Liquid === 'object' && Liquid && Liquid.Eventcons;
    var peel = {
        initialize: [[O && O.___Sprite_Character_initialize___, 'function(character){Olivia.HorrorEffects.___Sprite_Character_initialize___.call(this,character);this._horrorFiltersSource=character;this._horrorFiltersGlitchSpecial=true;}']],
        update: [[Y && Y.Sprite_Character_update, 'function(){Yanfly.EML.Sprite_Character_update' + CALL + 'this.updateMiniLabel();this.updateMiniLabelZoom();}'],
                 [T && T.Sprite_Character_update, 'ca958bc7'], [L && L.Sprite_Character_update, '37d343a5']],
        updateAnimation: [[L && L.Sprite_Character_updateAnimation, '6150e4d5']]
    };
    function fnv(str) {
        var h = 0x811c9dc5;
        for (var i = 0; i < str.length; i++) { h ^= str.charCodeAt(i); h = Math.imul(h, 16777619) >>> 0; }
        return h.toString(16);
    }
    for (var k in blank) {
        var f = steps[k];
        if (f === undefined) continue;   // MZ has no updateAnimation/updateBalloon
        for (var depth = 0; ; depth++) {
            var s = srcLet(f);
            if (blank[k].indexOf(s) >= 0) break;
            var layer = depth < 5 && peel[k] && peel[k].filter(function(p) { return p[0] && (p[1] === s || p[1] === fnv(s)); })[0];
            if (!layer) return k;
            f = layer[0];
        }
    }
    return '';
}

function applyUniversalRuntimeFast(srcLet, sameFn, gameCharSprite) {
    // --- Batched MV Tilemap._paintAllTiles ---
    // Stock _paintTiles alternates _lowerBitmap and _upperBitmap per tile and
    // issues 500-1200 individual clearRect + bltImage calls (each binding and
    // unbinding an FBO). Batching all lower tiles+shadows into one native
    // __hrpgDrawBatch call and all upper tiles into a second __hrpgDrawBatch
    // call (with merged strip clears) produces identical pixels in 2 GXM scenes.
    if (typeof Tilemap === 'function' && Tilemap.prototype &&
        typeof Tilemap.prototype._paintAllTiles === 'function' &&
        typeof Tilemap.prototype._paintTiles === 'function' &&
        srcLet(Tilemap.prototype._paintAllTiles) ===
        'function(startX,startY){vartileCols=Math.ceil(this._width/this._tileWidth)+1;vartileRows=Math.ceil(this._height/this._tileHeight)+1;for(vary=0;y<tileRows;y++){for(varx=0;x<tileCols;x++){this._paintTiles(startX,startY,x,y);}}}') {
        var paintTilesSrc = srcLet(Tilemap.prototype._paintTiles);
        if (paintTilesSrc.indexOf('this._lowerBitmap.clearRect(') !== -1 &&
            paintTilesSrc.indexOf('this._upperBitmap.clearRect(') !== -1) {
            var mvShadowCanvas = null;
            function getMvShadowCanvas() {
                if (!mvShadowCanvas) {
                    mvShadowCanvas = document.createElement('canvas');
                    mvShadowCanvas.width = 16;
                    mvShadowCanvas.height = 16;
                    var sctx = mvShadowCanvas.getContext('2d');
                    sctx.fillStyle = 'rgba(0,0,0,0.5)';
                    sctx.fillRect(0, 0, 16, 16);
                }
                return mvShadowCanvas;
            }
            var tileRec = new Float64Array(2048 * 16);
            var tileSrcs = [];
            var tileCnt = 0;
            function pushTileDraw(img, sx, sy, sw, sh, dx, dy, dw, dh) {
                if (!img || sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0) return;
                if ((tileCnt + 1) * 16 > tileRec.length) {
                    var bigger = new Float64Array(tileRec.length * 2);
                    bigger.set(tileRec);
                    tileRec = bigger;
                }
                var o = tileCnt * 16;
                tileRec[o] = sx; tileRec[o + 1] = sy; tileRec[o + 2] = sw; tileRec[o + 3] = sh;
                tileRec[o + 4] = dx; tileRec[o + 5] = dy; tileRec[o + 6] = dw; tileRec[o + 7] = dh;
                tileRec[o + 8] = 1; tileRec[o + 9] = 0; tileRec[o + 10] = 0; tileRec[o + 11] = 1;
                tileRec[o + 12] = 0; tileRec[o + 13] = 0;
                tileRec[o + 14] = 1; tileRec[o + 15] = 0;
                tileSrcs[tileCnt] = img;
                tileCnt++;
            }
            function flushTileBatch(bmp) {
                if (tileCnt <= 0) return;
                var ctx = bmp && bmp._context;
                if (ctx && typeof ctx.__hrpgDrawBatch === 'function') {
                    ctx.__hrpgDrawBatch(tileSrcs, tileRec, tileCnt);
                    bmp._setDirty();
                } else if (ctx) {
                    for (var i = 0; i < tileCnt; i++) {
                        var o = i * 16;
                        ctx.drawImage(tileSrcs[i], tileRec[o], tileRec[o + 1], tileRec[o + 2], tileRec[o + 3],
                                      tileRec[o + 4], tileRec[o + 5], tileRec[o + 6], tileRec[o + 7]);
                    }
                    bmp._setDirty();
                }
                for (var j = 0; j < tileCnt; j++) tileSrcs[j] = null;
                tileCnt = 0;
            }
            var tileBatchTarget = {
                bltImage: function(source, sx, sy, sw, sh, dx, dy, dw, dh) {
                    if (!source) return;
                    var img = source._image || source._canvas;
                    pushTileDraw(img, sx, sy, sw, sh, dx, dy, dw === undefined ? sw : dw, dh === undefined ? sh : dh);
                },
                blt: function(source, sx, sy, sw, sh, dx, dy, dw, dh) {
                    if (!source) return;
                    var img = source._canvas || source._image;
                    pushTileDraw(img, sx, sy, sw, sh, dx, dy, dw === undefined ? sw : dw, dh === undefined ? sh : dh);
                },
                fillRect: function(dx, dy, w, h, color) {
                    if (color === 'rgba(0,0,0,0.5)') {
                        pushTileDraw(getMvShadowCanvas(), 0, 0, 16, 16, dx, dy, w, h);
                    }
                }
            };
            var tileClearRec = new Int32Array(512 * 4);
            function ensureClearCap(n) {
                if (n * 4 > tileClearRec.length) {
                    var len = tileClearRec.length;
                    while (len < n * 4) len *= 2;
                    var next = new Int32Array(len);
                    next.set(tileClearRec);
                    tileClearRec = next;
                }
            }
            function pushClearRect(cnt, x, y, w, h) {
                ensureClearCap(cnt + 1);
                var o = cnt * 4;
                tileClearRec[o] = x; tileClearRec[o + 1] = y;
                tileClearRec[o + 2] = w; tileClearRec[o + 3] = h;
                return cnt + 1;
            }
            function collectMergedClears(cells, totalCells, tw, th, lw, lh) {
                var n = cells.length;
                if (n === 0) return 0;
                if (n >= totalCells * 2) {
                    return pushClearRect(0, 0, 0, lw, lh);
                }
                var sameX = true, x0 = cells[0];
                for (var i = 2; i < n; i += 2) { if (cells[i] !== x0) { sameX = false; break; } }
                if (sameX && (n / 2) * th >= lh) {
                    return pushClearRect(0, x0, 0, tw, lh);
                }
                var sameY = true, y0 = cells[1];
                for (var j = 3; j < n; j += 2) { if (cells[j] !== y0) { sameY = false; break; } }
                if (sameY && (n / 2) * tw >= lw) {
                    return pushClearRect(0, 0, y0, lw, th);
                }
                var byY = {};
                for (var k = 0; k < n; k += 2) {
                    var cx = cells[k], cy = cells[k + 1];
                    if (!byY[cy]) byY[cy] = [cx];
                    else byY[cy].push(cx);
                }
                var cnt = 0;
                var ys = Object.keys(byY);
                for (var yi = 0; yi < ys.length; yi++) {
                    var ry = +ys[yi];
                    var xs = byY[ry];
                    if (xs.length > 1) xs.sort(function(a, b) { return a - b; });
                    var runX = xs[0], runW = tw;
                    for (var xi = 1; xi < xs.length; xi++) {
                        if (xs[xi] === runX + runW) {
                            runW += tw;
                        } else {
                            cnt = pushClearRect(cnt, runX, ry, runW, th);
                            runX = xs[xi]; runW = tw;
                        }
                    }
                    cnt = pushClearRect(cnt, runX, ry, runW, th);
                }
                return cnt;
            }
            function flushClearAndTileBatch(bmp, clearCnt) {
                var ctx = bmp && bmp._context;
                if (ctx && typeof ctx.__hrpgClearAndDrawBatch === 'function') {
                    if (clearCnt > 0 || tileCnt > 0) {
                        ctx.__hrpgClearAndDrawBatch(tileClearRec, clearCnt, tileSrcs, tileRec, tileCnt);
                        bmp._setDirty();
                    }
                } else {
                    for (var ci = 0; ci < clearCnt; ci++) {
                        var co = ci * 4;
                        bmp.clearRect(tileClearRec[co], tileClearRec[co + 1], tileClearRec[co + 2], tileClearRec[co + 3]);
                    }
                    flushTileBatch(bmp);
                    return;
                }
                for (var j = 0; j < tileCnt; j++) tileSrcs[j] = null;
                tileCnt = 0;
            }
            var tp = Tilemap.prototype;
            var nativeTmOk = typeof window.__hrpgMvPaintAllTiles === 'function' &&
                srcLet(tp._isOverpassPosition) === 'function(mx,my){returnfalse;}' &&
                srcLet(tp._isHigherTile) === 'function(tileId){returnthis.flags[tileId]&0x10;}' &&
                srcLet(tp._isTableTile) === 'function(tileId){returnTilemap.isTileA2(tileId)&&(this.flags[tileId]&0x80);}' &&
                srcLet(tp._readMapData).indexOf('this._mapData[(z*height+y)*width+x]') !== -1 &&
                srcLet(tp._drawTile).indexOf('Tilemap.isAutotile(tileId)') !== -1;
            var stOverpass = tp._isOverpassPosition, stHigher = tp._isHigherTile,
                stTable = tp._isTableTile, stReadMap = tp._readMapData,
                stDrawTile = tp._drawTile, stDrawAuto = tp._drawAutotile,
                stDrawNorm = tp._drawNormalTile, stDrawTable = tp._drawTableEdge,
                stDrawShadow = tp._drawShadow;

            // Direct GPU Tilemap: when _createLayers and _updateLayerPositions are
            // stock, skip allocating _lowerBitmap/_upperBitmap (~5-10 MB VRAM) and
            // render visible tiles straight to the main canvas via C++ batched quads.
            var stockCreateLayersDirect = 'function(){varwidth=this._width;varheight=this._height;varmargin=this._margin;vartileCols=Math.ceil(width/this._tileWidth)+1;vartileRows=Math.ceil(height/this._tileHeight)+1;varlayerWidth=tileCols*this._tileWidth;varlayerHeight=tileRows*this._tileHeight;this._lowerBitmap=newBitmap(layerWidth,layerHeight);this._upperBitmap=newBitmap(layerWidth,layerHeight);this._layerWidth=layerWidth;this._layerHeight=layerHeight;this._lowerLayer=newSprite();this._lowerLayer.move(-margin,-margin,width,height);this._lowerLayer.z=0;this._upperLayer=newSprite();this._upperLayer.move(-margin,-margin,width,height);this._upperLayer.z=4;for(vari=0;i<4;i++){this._lowerLayer.addChild(newSprite(this._lowerBitmap));this._upperLayer.addChild(newSprite(this._upperBitmap));}this.addChild(this._lowerLayer);this.addChild(this._upperLayer);}';
            var createLayersNorm = srcLet(tp._createLayers)
                .replace(/this\._lowerLayer\.name=['"]LowerLayer['"];?/g, '')
                .replace(/this\._upperLayer\.name=['"]UpperLayer['"];?/g, '');
            var stockUpdateLayerPos = srcLet(tp._updateLayerPositions);
            var directTmOk = nativeTmOk && !window.__hrpgNoDirectTilemap && !window.__hrpgNoNativeTilemap &&
                typeof window.__hrpgMvDrawTileLayerDirect === 'function' &&
                createLayersNorm === stockCreateLayersDirect &&
                stockUpdateLayerPos.indexOf('this._lowerLayer.children') !== -1 &&
                stockUpdateLayerPos.indexOf('this._upperLayer.children') !== -1 &&
                stockUpdateLayerPos.indexOf('setFrame(') !== -1;
            var directTmNextId = 1;
            if (directTmOk) {
                var origCreateLayersDirect = tp._createLayers;
                var origUpdateLayerPosDirect = tp._updateLayerPositions;
                var directTmLoggedDraw = false;
                function canDirectTm(tm) {
                    return !window.__hrpgNoDirectTilemap && !window.__hrpgNoNativeTilemap &&
                        sameFn(tm._isOverpassPosition, stOverpass) &&
                        sameFn(tm._isHigherTile, stHigher) &&
                        sameFn(tm._isTableTile, stTable) &&
                        sameFn(tm._readMapData, stReadMap) &&
                        sameFn(tm._drawTile, stDrawTile) &&
                        sameFn(tm._drawAutotile, stDrawAuto) &&
                        sameFn(tm._drawNormalTile, stDrawNorm) &&
                        sameFn(tm._drawTableEdge, stDrawTable) &&
                        sameFn(tm._drawShadow, stDrawShadow);
                }
                function makeDirectLayerRender(tm, layerIdx) {
                    return function(renderer) {
                        if (!tm._hrpgDirectTm) return;
                        if (window.__hrpgDrawFlush) window.__hrpgDrawFlush();
                        var real = renderer && renderer.context;
                        var dstCanvas = real && (real.canvas || real.__canvasOwner);
                        if (!dstCanvas) return;
                        var md = tm._mapData;
                        if (!md) return;
                        if (tm._hrpgMdSrc !== md) {
                            tm._hrpgMdSrc = md;
                            tm._hrpgMdI32 = (md instanceof Int32Array) ? md : new Int32Array(md);
                            tm._hrpgDirectDirty = true;
                        }
                        var tw = tm._tileWidth, th = tm._tileHeight;
                        if (!(tw > 0 && th > 0)) return;
                        var m = tm._margin;
                        var ox = Math.floor(tm.origin.x);
                        var oy = Math.floor(tm.origin.y);
                        var startX = Math.floor((ox - m) / tw);
                        var startY = Math.floor((oy - m) / th);
                        var offX = startX * tw - ox + m;
                        var offY = startY * th - oy + m;
                        var wt = (this.transform && this.transform.worldTransform) || this.worldTransform;
                        if (!wt) return;
                        var rRes = renderer.resolution || 1;
                        var ma = wt.a * rRes, mb = wt.b * rRes, mc = wt.c * rRes, mdm = wt.d * rRes;
                        var mtx = (wt.a * offX + wt.c * offY + wt.tx) * rRes;
                        var mty = (wt.b * offX + wt.d * offY + wt.ty) * rRes;
                        if (renderer.roundPixels) {
                            mtx = Math.floor(mtx);
                            mty = Math.floor(mty);
                        }
                        var ok = window.__hrpgMvDrawTileLayerDirect(
                            tm, tm._hrpgTmId, layerIdx, dstCanvas, getMvShadowCanvas(),
                            tm._hrpgMdI32 || md, startX, startY, !!tm._hrpgDirectDirty,
                            ma, mb, mc, mdm, mtx, mty, this.worldAlpha);
                        if (ok) {
                            tm._hrpgDirectDirty = false;
                            if (!directTmLoggedDraw) {
                                directTmLoggedDraw = true;
                                console.log('[direct-tm] first GPU draw active (layer=' + layerIdx + ' start=' + startX + ',' + startY + ')');
                            }
                        }
                    };
                }
                tp._createLayers = function() {
                    if (!canDirectTm(this)) {
                        this._hrpgDirectTm = false;
                        return origCreateLayersDirect.call(this);
                    }
                    var old = [this._lowerLayer, this._upperLayer];
                    for (var i = 0; i < 2; i++) {
                        if (old[i] && old[i].parent === this) this.removeChild(old[i]);
                    }
                    var width = this._width;
                    var height = this._height;
                    var margin = this._margin;
                    var tileCols = Math.ceil(width / this._tileWidth) + 1;
                    var tileRows = Math.ceil(height / this._tileHeight) + 1;
                    this._layerWidth = tileCols * this._tileWidth;
                    this._layerHeight = tileRows * this._tileHeight;
                    this._lowerBitmap = null;
                    this._upperBitmap = null;
                    if (!this._hrpgTmId) this._hrpgTmId = directTmNextId++;
                    this._hrpgDirectTm = true;
                    this._hrpgDirectDirty = true;

                    this._lowerLayer = new Sprite();
                    this._lowerLayer.name = 'Lower Layer';
                    this._lowerLayer.move(-margin, -margin, width, height);
                    this._lowerLayer.z = 0;
                    this._lowerLayer._renderCanvas = makeDirectLayerRender(this, 0);

                    this._upperLayer = new Sprite();
                    this._upperLayer.name = 'Upper Layer';
                    this._upperLayer.move(-margin, -margin, width, height);
                    this._upperLayer.z = 4;
                    this._upperLayer._renderCanvas = makeDirectLayerRender(this, 1);

                    this.addChild(this._lowerLayer);
                    this.addChild(this._upperLayer);
                };
                tp._updateLayerPositions = function(startX, startY) {
                    if (this._hrpgDirectTm) return;
                    return origUpdateLayerPosDirect.call(this, startX, startY);
                };
                console.log('[logic-fast] direct GPU MV tilemap on');
            }

            Tilemap.prototype._paintAllTiles = function(startX, startY) {
                if (this._hrpgDirectTm) {
                    this._hrpgDirectDirty = true;
                    return;
                }
                if (nativeTmOk && !window.__hrpgNoNativeTilemap &&
                    sameFn(this._isOverpassPosition, stOverpass) &&
                    sameFn(this._isHigherTile, stHigher) &&
                    sameFn(this._isTableTile, stTable) &&
                    sameFn(this._readMapData, stReadMap) &&
                    sameFn(this._drawTile, stDrawTile) &&
                    sameFn(this._drawAutotile, stDrawAuto) &&
                    sameFn(this._drawNormalTile, stDrawNorm) &&
                    sameFn(this._drawTableEdge, stDrawTable) &&
                    sameFn(this._drawShadow, stDrawShadow) &&
                    this._lowerBitmap && this._upperBitmap &&
                    this._lowerBitmap._canvas && this._upperBitmap._canvas) {
                    var resetLast = !this._lastTiles || this._lastTiles.length === 0;
                    var md = this._mapData;
                    if (md && this._hrpgMdSrc !== md) {
                        this._hrpgMdSrc = md;
                        this._hrpgMdI32 = (md instanceof Int32Array) ? md : new Int32Array(md);
                    }
                    var mask = window.__hrpgMvPaintAllTiles(
                        this, startX, startY,
                        this._lowerBitmap._canvas, this._upperBitmap._canvas,
                        getMvShadowCanvas(), resetLast, this._hrpgMdI32 || md);
                    if (mask >= 0) {
                        if (resetLast) {
                            if (!this._lastTiles) this._lastTiles = [1];
                            else this._lastTiles[0] = 1;
                        }
                        if (mask & 1) this._lowerBitmap._setDirty();
                        if (mask & 2) this._upperBitmap._setDirty();
                        return;
                    }
                }
                var tileCols = Math.ceil(this._width / this._tileWidth) + 1;
                var tileRows = Math.ceil(this._height / this._tileHeight) + 1;
                var totalCells = tileCols * tileRows;
                var tw = this._tileWidth, th = this._tileHeight;
                var lw = this._layerWidth, lh = this._layerHeight;
                var tableEdgeVirtualId = 10000;
                var lowerBmp = this._lowerBitmap;
                var upperBmp = this._upperBitmap;
                var frameUpd = this._frameUpdated;
                var lowerClear = [];
                var lowerWork = [];
                var upperClear = [];
                var upperWork = [];
                for (var y = 0; y < tileRows; y++) {
                    for (var x = 0; x < tileCols; x++) {
                        var mx = startX + x;
                        var my = startY + y;
                        var dx = (mx * tw).mod(lw);
                        var dy = (my * th).mod(lh);
                        var lx = dx / tw;
                        var ly = dy / th;
                        var tileId0 = this._readMapData(mx, my, 0);
                        var tileId1 = this._readMapData(mx, my, 1);
                        var tileId2 = this._readMapData(mx, my, 2);
                        var tileId3 = this._readMapData(mx, my, 3);
                        var shadowBits = this._readMapData(mx, my, 4);
                        var upperTileId1 = this._readMapData(mx, my - 1, 1);
                        var lowerTiles = [];
                        var upperTiles = [];
                        if (this._isHigherTile(tileId0)) upperTiles.push(tileId0); else lowerTiles.push(tileId0);
                        if (this._isHigherTile(tileId1)) upperTiles.push(tileId1); else lowerTiles.push(tileId1);
                        lowerTiles.push(-shadowBits);
                        if (this._isTableTile(upperTileId1) && !this._isTableTile(tileId1)) {
                            if (!Tilemap.isShadowingTile(tileId0)) lowerTiles.push(tableEdgeVirtualId + upperTileId1);
                        }
                        if (this._isOverpassPosition(mx, my)) {
                            upperTiles.push(tileId2);
                            upperTiles.push(tileId3);
                        } else {
                            if (this._isHigherTile(tileId2)) upperTiles.push(tileId2); else lowerTiles.push(tileId2);
                            if (this._isHigherTile(tileId3)) upperTiles.push(tileId3); else lowerTiles.push(tileId3);
                        }
                        var lastLower = this._readLastTiles(0, lx, ly);
                        if (!lowerTiles.equals(lastLower) || (Tilemap.isTileA1(tileId0) && frameUpd)) {
                            lowerClear.push(dx, dy);
                            lowerWork.push(dx, dy, shadowBits, upperTileId1, lowerTiles);
                            this._writeLastTiles(0, lx, ly, lowerTiles);
                        }
                        var lastUpper = this._readLastTiles(1, lx, ly);
                        if (!upperTiles.equals(lastUpper)) {
                            upperClear.push(dx, dy);
                            upperWork.push(dx, dy, upperTiles);
                            this._writeLastTiles(1, lx, ly, upperTiles);
                        }
                    }
                }
                if (lowerWork.length > 0) {
                    var lowerClearCnt = collectMergedClears(lowerClear, totalCells, tw, th, lw, lh);
                    tileCnt = 0;
                    for (var li = 0; li < lowerWork.length; li += 5) {
                        var ldx = lowerWork[li], ldy = lowerWork[li + 1];
                        var lsh = lowerWork[li + 2], lup = lowerWork[li + 3];
                        var lTiles = lowerWork[li + 4];
                        for (var i = 0; i < lTiles.length; i++) {
                            var lid = lTiles[i];
                            if (lid < 0) this._drawShadow(tileBatchTarget, lsh, ldx, ldy);
                            else if (lid >= tableEdgeVirtualId) this._drawTableEdge(tileBatchTarget, lup, ldx, ldy);
                            else this._drawTile(tileBatchTarget, lid, ldx, ldy);
                        }
                    }
                    flushClearAndTileBatch(lowerBmp, lowerClearCnt);
                }
                if (upperWork.length > 0) {
                    var upperClearCnt = collectMergedClears(upperClear, totalCells, tw, th, lw, lh);
                    tileCnt = 0;
                    for (var ui = 0; ui < upperWork.length; ui += 3) {
                        var udx = upperWork[ui], udy = upperWork[ui + 1];
                        var uTiles = upperWork[ui + 2];
                        for (var j = 0; j < uTiles.length; j++) {
                            this._drawTile(tileBatchTarget, uTiles[j], udx, udy);
                        }
                    }
                    flushClearAndTileBatch(upperBmp, upperClearCnt);
                }
            };
            console.log('[logic-fast] single-pass batched Tilemap._paintAllTiles on' + (nativeTmOk ? ' (native V8)' : ''));
        }
    }

    // --- Fast MV Sprite._executeTint ---
    // Stock _executeTint runs 8 full-canvas software passes (including saturation,
    // lighter, difference x2, lighter, source-atop, and a second full drawImage
    // destination-in) even when tone=[0,0,0,0] (battle flashes like Guard Tackle).
    if (typeof Sprite === 'function' && Sprite.prototype &&
        typeof Sprite.prototype._executeTint === 'function') {
        var origTint = Sprite.prototype._executeTint;
        if (srcLet(origTint).indexOf("context.globalCompositeOperation='copy';context.drawImage(this._bitmap.canvas") !== -1) {
            Sprite.prototype._executeTint = function(x, y, w, h) {
                var context = this._context;
                var tone = this._colorTone;
                var color = this._blendColor;
                // Avoid accessing this._bitmap._canvas getter (which calls
                // Bitmap._createCanvas() and forces a 16 ms GPU readback!).
                var srcCanvas = this._bitmap.__canvas || this._bitmap._image || this._bitmap.canvas;
                if (typeof context.__hrpgTintBlit === 'function' && srcCanvas) {
                    context.__hrpgTintBlit(
                        srcCanvas, x | 0, y | 0, w | 0, h | 0,
                        (color[0] || 0) | 0, (color[1] || 0) | 0, (color[2] || 0) | 0, (color[3] || 0) | 0,
                        (tone[0] || 0) | 0, (tone[1] || 0) | 0, (tone[2] || 0) | 0, (tone[3] || 0) | 0
                    );
                    return;
                }
                context.globalAlpha = 1;
                context.globalCompositeOperation = 'copy';
                context.drawImage(srcCanvas, x, y, w, h, 0, 0, w, h);
                var t0 = tone[0] || 0, t1 = tone[1] || 0, t2 = tone[2] || 0, t3 = tone[3] || 0;
                var anyTone = false;
                if (t3 > 0 && Graphics.canUseSaturationBlend()) {
                    context.globalCompositeOperation = 'saturation';
                    context.fillStyle = 'rgba(255,255,255,' + t3 / 255 + ')';
                    context.fillRect(0, 0, w, h);
                    anyTone = true;
                }
                if (t0 > 0 || t1 > 0 || t2 > 0) {
                    context.globalCompositeOperation = 'lighter';
                    context.fillStyle = Utils.rgbToCssColor(Math.max(0, t0), Math.max(0, t1), Math.max(0, t2));
                    context.fillRect(0, 0, w, h);
                    anyTone = true;
                }
                if ((t0 < 0 || t1 < 0 || t2 < 0) && Graphics.canUseDifferenceBlend()) {
                    context.globalCompositeOperation = 'difference';
                    context.fillStyle = 'white';
                    context.fillRect(0, 0, w, h);
                    context.globalCompositeOperation = 'lighter';
                    context.fillStyle = Utils.rgbToCssColor(Math.max(0, -t0), Math.max(0, -t1), Math.max(0, -t2));
                    context.fillRect(0, 0, w, h);
                    context.globalCompositeOperation = 'difference';
                    context.fillStyle = 'white';
                    context.fillRect(0, 0, w, h);
                    anyTone = true;
                }
                var a3 = Math.max(0, color[3] || 0);
                if (a3 > 0) {
                    context.globalCompositeOperation = 'source-atop';
                    context.fillStyle = Utils.rgbToCssColor(Math.max(0, color[0] || 0), Math.max(0, color[1] || 0), Math.max(0, color[2] || 0));
                    context.globalAlpha = a3 / 255;
                    context.fillRect(0, 0, w, h);
                }
                // source-atop preserves exact source alpha, so destination-in is only
                // needed if tone passes filled transparent pixels.
                if (anyTone) {
                    context.globalCompositeOperation = 'destination-in';
                    context.globalAlpha = 1;
                    context.drawImage(srcCanvas, x, y, w, h, 0, 0, w, h);
                } else {
                    context.globalAlpha = 1;
                }
            };
            console.log('[logic-fast] fast Sprite._executeTint on');
        }
        // Fast 4-element equality short-circuit on Sprite.prototype.setColorTone
        // (avoids Array.prototype.equals overhead when plugins like EventEffects
        // call setColorTone(character.tone()) on every sprite every frame).
        if (typeof Sprite.prototype.setColorTone === 'function' &&
            srcLet(Sprite.prototype.setColorTone) === "function(tone){if(!(toneinstanceofArray)){thrownewError('Argumentmustbeanarray');}if(!this._colorTone.equals(tone)){this._colorTone=tone.clone();this._refresh();}}") {
            Sprite.prototype.setColorTone = function(tone) {
                if (!(tone instanceof Array)) throw new Error('Argument must be an array');
                var ct = this._colorTone;
                if (ct && ct.length === tone.length &&
                    ct[0] === tone[0] && ct[1] === tone[1] &&
                    ct[2] === tone[2] && ct[3] === tone[3]) return;
                this._colorTone = [tone[0], tone[1], tone[2], tone[3]];
                this._refresh();
            };
        }
        // Reuse tinter canvas when unchanged and pad medium/large sprites
        // (>= 32k px, e.g. battle enemies) to >= 512x512 so native tintBlit
        // stays 100% on the GPU (zero PNG readbacks, zero per-frame uploads)
        // while texture.frame still crops to exact (0, 0, w, h).
        if (typeof Sprite.prototype._createTinter === 'function') {
            var origCreateTinter = Sprite.prototype._createTinter;
            if (srcLet(origCreateTinter).indexOf('this._canvas.width=w;this._canvas.height=h;') !== -1) {
                Sprite.prototype._createTinter = function(w, h) {
                    if (!this._canvas) {
                        this._canvas = document.createElement('canvas');
                        this._context = this._canvas.getContext('2d');
                    }
                    var useGpuPad = (w * h >= 32768) && this._context &&
                        typeof this._context.__hrpgTintBlit === 'function';
                    var cw = useGpuPad ? (w < 512 ? 512 : w) : w;
                    var ch = useGpuPad ? (h < 512 ? 512 : h) : h;
                    if (this._canvas.width !== cw || this._canvas.height !== ch) {
                        this._canvas.width = cw;
                        this._canvas.height = ch;
                    }
                    if (!this._tintTexture) {
                        this._tintTexture = new PIXI.BaseTexture(this._canvas);
                    }
                    this._tintTexture.width = cw;
                    this._tintTexture.height = ch;
                    this._tintTexture.scaleMode = this._bitmap.baseTexture.scaleMode;
                };
                console.log('[logic-fast] reuse Sprite._createTinter canvas on (gpuPad>=32k)');
            }
        }
    }

    // --- MV DataManager.loadGlobalInfo cache ---
    // Stock Window_SavefileList calls loadGlobalInfo() 40 times in one frame
    // (20 slots x isThisGameFile + loadSavefileInfo), each doing a full disk
    // read + LZString decompress + JSON.parse + 20 StorageManager.exists stats.
    if (typeof DataManager !== 'undefined' &&
        typeof DataManager.loadGlobalInfo === 'function' &&
        typeof DataManager.saveGlobalInfo === 'function' &&
        !(typeof Utils !== 'undefined' && Utils.RPGMAKER_NAME === 'MZ') &&
        !DataManager.__vitaGlobalInfoCache) {
        DataManager.__vitaGlobalInfoCache = true;
        var origLoadGlobalInfo = DataManager.loadGlobalInfo;
        var origSaveGlobalInfo = DataManager.saveGlobalInfo;
        var cachedGlobalInfo = null;
        var cachedGlobalInfoValid = false;
        function invalidateGlobalInfoCache() {
            cachedGlobalInfo = null;
            cachedGlobalInfoValid = false;
        }
        DataManager.loadGlobalInfo = function() {
            if (!cachedGlobalInfoValid) {
                cachedGlobalInfo = origLoadGlobalInfo.call(this);
                cachedGlobalInfoValid = true;
            }
            if (!Array.isArray(cachedGlobalInfo)) return cachedGlobalInfo;
            return cachedGlobalInfo.slice();
        };
        DataManager.saveGlobalInfo = function(info) {
            invalidateGlobalInfoCache();
            var r = origSaveGlobalInfo.apply(this, arguments);
            invalidateGlobalInfoCache();
            return r;
        };
        if (typeof StorageManager !== 'undefined') {
            if (typeof StorageManager.save === 'function') {
                var origSmSave = StorageManager.save;
                StorageManager.save = function() {
                    invalidateGlobalInfoCache();
                    return origSmSave.apply(this, arguments);
                };
            }
            if (typeof StorageManager.remove === 'function') {
                var origSmRemove = StorageManager.remove;
                StorageManager.remove = function() {
                    invalidateGlobalInfoCache();
                    return origSmRemove.apply(this, arguments);
                };
            }
        }
        console.log('[logic-fast] MV DataManager.loadGlobalInfo cache on');
    }

    // --- MV DataManager.loadMapData 4-map LRU cache (rpg_update_helpers.js) ---
    if (window.__hrpgInstallMapCache && window.__hrpgInstallMapCache(4))
        console.log('[logic-fast] MV DataManager.loadMapData 4-map LRU cache on');

    // --- MV WebAudio SE URL cache (48-entry LRU) ---
    if (typeof WebAudio === 'function' && WebAudio.prototype &&
        typeof WebAudio.prototype._load === 'function' &&
        typeof WebAudio.prototype._onLoad === 'function' &&
        !WebAudio.__vitaSeCache) {
        WebAudio.__vitaSeCache = true;
        var origWaLoad = WebAudio.prototype._load;
        var origWaOnLoad = WebAudio.prototype._onLoad;
        var mvSeCache = new Map();
        WebAudio.prototype._load = function(url) {
            if (typeof url === 'string' && /^audio\/se\//i.test(url)) {
                var cached = mvSeCache.get(url);
                if (cached && cached.buffer) {
                    mvSeCache.delete(url);
                    mvSeCache.set(url, cached);
                    this._buffer = cached.buffer;
                    this._totalTime = cached.totalTime;
                    this._loopStart = cached.loopStart;
                    this._loopLength = cached.loopLength;
                    this._sampleRate = cached.sampleRate;
                    // A browser never finishes a load inside the constructor.
                    // Reporting it at once ran before the game could call
                    // addLoadListener(), so a preloader waiting for that
                    // listener waited forever (#119).
                    var self = this;
                    Promise.resolve().then(function() {
                        if (self._url === url && self._buffer === cached.buffer) origWaOnLoad.call(self);
                    });
                    return;
                }
            }
            return origWaLoad.apply(this, arguments);
        };
        WebAudio.prototype._onLoad = function() {
            var url = this._url;
            if (typeof url === 'string' && /^audio\/se\//i.test(url) &&
                this._buffer && this._totalTime > 0 && this._totalTime <= 8) {
                if (mvSeCache.has(url)) mvSeCache.delete(url);
                mvSeCache.set(url, {
                    buffer: this._buffer,
                    totalTime: this._totalTime,
                    loopStart: this._loopStart || 0,
                    loopLength: this._loopLength || this._totalTime,
                    sampleRate: this._sampleRate || 0
                });
                while (mvSeCache.size > 48) mvSeCache.delete(mvSeCache.keys().next().value);
            }
            return origWaOnLoad.apply(this, arguments);
        };
        console.log('[logic-fast] MV WebAudio SE URL cache on');
    }

    // --- Fast MV Sprite_Animation.updateFrame & update (zero per-frame closures/objects) ---
    if (typeof Sprite_Animation === 'function' && Sprite_Animation.prototype) {
        var sap = Sprite_Animation.prototype;
        if (typeof sap.updateFrame === 'function' &&
            srcLet(sap.updateFrame) === 'function(){if(this._duration>0){varframeIndex=this.currentFrameIndex();this.updateAllCellSprites(this._animation.frames[frameIndex]);this._animation.timings.forEach(function(timing){if(timing.frame===frameIndex){this.processTimingData(timing);}},this);}}') {
            sap.updateFrame = function() {
                if (this._duration > 0) {
                    var frameIndex = this.currentFrameIndex();
                    this.updateAllCellSprites(this._animation.frames[frameIndex]);
                    var timings = this._animation.timings;
                    for (var i = 0, n = timings.length; i < n; i++) {
                        if (timings[i].frame === frameIndex) this.processTimingData(timings[i]);
                    }
                }
            };
        }
        if (typeof sap.update === 'function' &&
            srcLet(sap.update) === 'function(){Sprite.prototype.update.call(this);this.updateMain();this.updateFlash();this.updateScreenFlash();this.updateHiding();Sprite_Animation._checker1={};Sprite_Animation._checker2={};}') {
            var stockSpriteUpdRef = Sprite.prototype.update;
            sap.update = function() {
                if (this._screenFlashSprite && this._screenFlashSprite.update &&
                    this._screenFlashSprite.update !== stockSpriteUpdRef) {
                    this._screenFlashSprite.update();
                }
                var ch = this.children;
                if (ch.length > (this._cellSprites ? this._cellSprites.length + (this._screenFlashSprite ? 1 : 0) : 0)) {
                    Sprite.prototype.update.call(this);
                }
                this.updateMain();
                this.updateFlash();
                this.updateScreenFlash();
                this.updateHiding();
                var c1 = Sprite_Animation._checker1, c2 = Sprite_Animation._checker2;
                if (c1) { for (var k1 in c1) { Sprite_Animation._checker1 = {}; break; } } else Sprite_Animation._checker1 = {};
                if (c2) { for (var k2 in c2) { Sprite_Animation._checker2 = {}; break; } } else Sprite_Animation._checker2 = {};
            };
            console.log('[logic-fast] Sprite_Animation zero-alloc update on');
        }
    }

    // --- O(1) spatial-grid MV & MZ Game_Map event queries & collision ---
    // Stock eventsXy / eventsXyNt allocate a full events() copy + closure +
    // filtered array on every step of every moving event and player, and linear
    // scans over 600-922 events turn A* pathfinding into multi-second stalls.
    // Maintain a per-map flat tile grid keyed by (y * width + x), updated in
    // O(1) on character movement and lazily reconciled at most once per frame.
    if (typeof Game_Map === 'function' && Game_Map.prototype &&
        Game_Map.prototype.events && Game_Map.prototype.events.__hrpgEventsFast) {
        var gmP = Game_Map.prototype;
        var cbP0 = typeof Game_CharacterBase === 'function' ? Game_CharacterBase.prototype : null;
        var posStockPlain = cbP0 && srcLet(cbP0.pos) === 'function(x,y){returnthis._x===x&&this._y===y;}';
        var posYepHitbox = cbP0 && !posStockPlain &&
            typeof Yanfly === 'object' && Yanfly && Yanfly.EvHbRs &&
            typeof Yanfly.EvHbRs.Game_CharacterBase_pos === 'function' &&
            srcLet(Yanfly.EvHbRs.Game_CharacterBase_pos) === 'function(x,y){returnthis._x===x&&this._y===y;}' &&
            srcLet(cbP0.pos) === 'function(x,y){if(this._addedHitboxUp!==undefined){returnthis.isWithinHitboxes(x,y);}else{returnYanfly.EvHbRs.Game_CharacterBase_pos.call(this,x,y);}}';
        var posStock = posStockPlain || posYepHitbox;
        var posNtStock = cbP0 && srcLet(cbP0.posNt) === 'function(x,y){returnthis.pos(x,y)&&!this.isThrough();}' &&
            srcLet(cbP0.isThrough) === 'function(){returnthis._through;}';
        var normPrioStock = cbP0 && srcLet(cbP0.isNormalPriority) === 'function(){returnthis._priorityType===1;}';
        var stPosFn = posStock ? cbP0.pos : null;
        var stPosNtFn = posNtStock ? cbP0.posNt : null;
        var stNormPrioFn = normPrioStock ? cbP0.isNormalPriority : null;
        var geProto0 = typeof Game_Event === 'function' ? Game_Event.prototype : null;
        var gePosInline = posStock && (!geProto0 || geProto0.pos === stPosFn);
        var gePosNtInline = posStock && posNtStock && (!geProto0 || (geProto0.posNt === stPosNtFn && geProto0.pos === stPosFn && geProto0.isThrough === cbP0.isThrough));
        var geNormInline = normPrioStock && (!geProto0 || geProto0.isNormalPriority === stNormPrioFn);

        // Store spatial-grid metadata in WeakMaps so JsonEx.stringify never
        // serializes the sparse grid or circular map refs into save files, and
        // saves created by earlier builds with _hrpgGrid baked in are ignored.
        var gridByMap = new WeakMap();
        var evGridByEv = new WeakMap();

        var hasHitboxResize = typeof posYepHitbox !== 'undefined' && posYepHitbox;
        function isBigHitbox(ev) {
            return hasHitboxResize && !!(ev._addedHitboxUp || ev._addedHitboxLeft || ev._addedHitboxRight || ev._addedHitboxDown);
        }
        function gridAdd(gs, ev, k) {
            if (k === -2) {
                gs.big.push(ev);
                return;
            }
            if (k < 0) {
                gs.oob.push(ev);
                return;
            }
            var g = gs.g, cur = g[k];
            if (cur === undefined || cur === null) {
                g[k] = ev;
            } else if (Array.isArray(cur)) {
                cur.push(ev);
            } else {
                g[k] = [cur, ev];
            }
        }
        function gridRemove(gs, ev, k) {
            if (k === -2) {
                var big = gs.big;
                var bi = big.indexOf(ev);
                if (bi >= 0) { big[bi] = big[big.length - 1]; big.pop(); }
                return;
            }
            if (k < 0) {
                var oob = gs.oob;
                var oi = oob.indexOf(ev);
                if (oi >= 0) { oob[oi] = oob[oob.length - 1]; oob.pop(); }
                return;
            }
            var g = gs.g, cur = g[k];
            if (cur === ev) {
                g[k] = undefined;
            } else if (Array.isArray(cur)) {
                var idx = cur.indexOf(ev);
                if (idx >= 0) {
                    if (cur.length === 2) {
                        g[k] = cur[idx === 0 ? 1 : 0];
                    } else {
                        cur[idx] = cur[cur.length - 1];
                        cur.pop();
                    }
                }
            }
        }
        function gridKey(ev, w, h) {
            if (isBigHitbox(ev)) return -2;
            var x = ev._x, y = ev._y;
            if (x === (x | 0) && y === (y | 0) && x >= 0 && y >= 0 && x < w && y < h) return y * w + x;
            return -1;
        }
        function gridSyncEv(ev) {
            var es = evGridByEv.get(ev);
            if (!es) return;
            var gs = gridByMap.get(es.gm);
            if (!gs || gs.gen !== es.gen) return;
            var k = gridKey(ev, gs.w, gs.h);
            es.x = ev._x;
            es.y = ev._y;
            var oldK = es.k;
            if (k === oldK) return;
            gridRemove(gs, ev, oldK);
            gridAdd(gs, ev, k);
            es.k = k;
        }
        var gridGenSeq = 1;
        function ensureGrid(gm) {
            var all = gm._events;
            if (!all) return null;
            var dm = typeof $dataMap === 'object' ? $dataMap : null;
            var w = dm ? (dm.width | 0) : (typeof gm.width === 'function' ? (gm.width() | 0) : 0);
            var h = dm ? (dm.height | 0) : (typeof gm.height === 'function' ? (gm.height() | 0) : 0);
            if (!(w > 0 && h > 0) || w * h > 262144) return null;
            var fc = typeof Graphics !== 'undefined' ? (Graphics.frameCount | 0) : -1;
            var n = all.length;
            var gs = gridByMap.get(gm);
            if (gs && gs.w === w && gs.h === h && gs.evs === all) {
                if (gs.tick === fc && gs.len === n) return gs;
                gs.tick = fc;
                gs.len = n;
                // Event indices are normally stable. Read the known record
                // directly to avoid hundreds of WeakMap probes per movement
                // tick. Still detect scripts moving events by writing _x/_y.
                var gen0 = gs.gen, entries = gs.entries;
                if (entries.length !== n) entries.length = n;
                for (var i = 0; i < n; i++) {
                    var ev = all[i];
                    if (!ev) { entries[i] = null; continue; }
                    var es = entries[i];
                    if (es && es.ev === ev && es.x === ev._x && es.y === ev._y && (!hasHitboxResize || (es.k === -2) === isBigHitbox(ev))) continue;
                    es = evGridByEv.get(ev);
                    var k = gridKey(ev, w, h);
                    if (es && es.gm === gm && es.gen === gen0) {
                        es.x = ev._x;
                        es.y = ev._y;
                        if (es.k !== k) {
                            gridRemove(gs, ev, es.k);
                            gridAdd(gs, ev, k);
                            es.k = k;
                        }
                    } else {
                        es = { gm: gm, gen: gen0, k: k, ev: ev, x: ev._x, y: ev._y };
                        evGridByEv.set(ev, es);
                        gridAdd(gs, ev, k);
                    }
                    entries[i] = es;
                }
                return gs;
            }
            var g = new Array(w * h);
            var gen = ++gridGenSeq;
            gs = { g: g, oob: [], big: [], entries: new Array(n), w: w, h: h, evs: all, len: n, tick: fc, gen: gen };
            gridByMap.set(gm, gs);
            for (var j = 0; j < n; j++) {
                var ev2 = all[j];
                if (!ev2) continue;
                var k2 = gridKey(ev2, w, h);
                gs.entries[j] = { gm: gm, gen: gen, k: k2, ev: ev2, x: ev2._x, y: ev2._y };
                evGridByEv.set(ev2, gs.entries[j]);
                gridAdd(gs, ev2, k2);
            }
            return gs;
        }
        if (cbP0) {
            ['setPosition', 'locate', 'moveStraight', 'moveDiagonally', 'jump', 'copyPosition'].forEach(function(m) {
                if (typeof cbP0[m] === 'function') {
                    var orig = cbP0[m];
                    cbP0[m] = function() {
                        var r = orig.apply(this, arguments);
                        if (evGridByEv.has(this)) gridSyncEv(this);
                        return r;
                    };
                }
            });
            if (geProto0 && typeof geProto0.locate === 'function' && geProto0.locate !== cbP0.locate) {
                var origGeLoc = geProto0.locate;
                geProto0.locate = function() {
                    var r = origGeLoc.apply(this, arguments);
                    if (evGridByEv.has(this)) gridSyncEv(this);
                    return r;
                };
            }
            if (hasHitboxResize && geProto0 && typeof geProto0.setupPage === 'function') {
                var origGeSp = geProto0.setupPage;
                geProto0.setupPage = function() {
                    var r = origGeSp.apply(this, arguments);
                    if (evGridByEv.has(this)) gridSyncEv(this);
                    return r;
                };
            }
        }
        var evXySrc = srcLet(gmP.eventsXy);
        if (evXySrc === 'function(x,y){returnthis.events().filter(function(event){returnevent.pos(x,y);});}' ||
            evXySrc === 'function(x,y){returnthis.events().filter(event=>event.pos(x,y));}' ||
            evXySrc === 'function(x,y){returnthis._events.filter(event=>{return!!event&&event.pos(x,y)})}') {
            gmP.eventsXy = function(x, y) {
                var out = [];
                if (gePosInline) {
                    var gs = ensureGrid(this);
                    if (gs && x === (x | 0) && y === (y | 0) && x >= 0 && y >= 0 && x < gs.w && y < gs.h) {
                        var b = gs.g[y * gs.w + x];
                        if (b) {
                            if (Array.isArray(b)) {
                                for (var i = 0; i < b.length; i++) {
                                    var e = b[i];
                                    if (e && (e.constructor === Game_Event ? (e._x === x && e._y === y) : e.pos(x, y))) out.push(e);
                                }
                            } else if (b.constructor === Game_Event ? (b._x === x && b._y === y) : b.pos(x, y)) {
                                out.push(b);
                            }
                        }
                        if (gs.big.length > 0) {
                            var big = gs.big;
                            for (var bi = 0; bi < big.length; bi++) {
                                if (big[bi] && big[bi].pos(x, y)) out.push(big[bi]);
                            }
                        }
                        return out;
                    }
                    if (gs) {
                        var oob = gs.oob;
                        for (var oi = 0; oi < oob.length; oi++) {
                            if (oob[oi] && oob[oi].pos(x, y)) out.push(oob[oi]);
                        }
                        if (gs.big.length > 0) {
                            var big2 = gs.big;
                            for (var bi2 = 0; bi2 < big2.length; bi2++) {
                                if (big2[bi2] && big2[bi2].pos(x, y)) out.push(big2[bi2]);
                            }
                        }
                        return out;
                    }
                }
                var all = this._events;
                for (var j = 0, n = all.length; j < n; j++) {
                    var ev = all[j];
                    if (ev && ev.pos(x, y)) out.push(ev);
                }
                return out;
            };
        }
        var evXyNtSrc = srcLet(gmP.eventsXyNt);
        var evXyNtFast = false;
        if (evXyNtSrc === 'function(x,y){returnthis.events().filter(function(event){returnevent.posNt(x,y);});}' ||
            evXyNtSrc === 'function(x,y){returnthis.events().filter(event=>event.posNt(x,y));}' ||
            evXyNtSrc === 'function(x,y){returnthis._events.filter(event=>{return!!event&&event.posNt(x,y)})}') {
            evXyNtFast = true;
            gmP.eventsXyNt = function(x, y) {
                var out = [];
                if (gePosInline) {
                    var gs = ensureGrid(this);
                    if (gs && x === (x | 0) && y === (y | 0) && x >= 0 && y >= 0 && x < gs.w && y < gs.h) {
                        var b = gs.g[y * gs.w + x];
                        if (b) {
                            if (Array.isArray(b)) {
                                for (var i = 0; i < b.length; i++) {
                                    var e = b[i];
                                    if (e && ((gePosNtInline && e.constructor === Game_Event) ? (e._x === x && e._y === y && !e._through) : e.posNt(x, y))) out.push(e);
                                }
                            } else if ((gePosNtInline && b.constructor === Game_Event) ? (b._x === x && b._y === y && !b._through) : b.posNt(x, y)) {
                                out.push(b);
                            }
                        }
                        if (gs.big.length > 0) {
                            var big = gs.big;
                            for (var bi = 0; bi < big.length; bi++) {
                                if (big[bi] && big[bi].posNt(x, y)) out.push(big[bi]);
                            }
                        }
                        return out;
                    }
                    if (gs) {
                        var oob = gs.oob;
                        for (var oi = 0; oi < oob.length; oi++) {
                            if (oob[oi] && oob[oi].posNt(x, y)) out.push(oob[oi]);
                        }
                        if (gs.big.length > 0) {
                            var big2 = gs.big;
                            for (var bi2 = 0; bi2 < big2.length; bi2++) {
                                if (big2[bi2] && big2[bi2].posNt(x, y)) out.push(big2[bi2]);
                            }
                        }
                        return out;
                    }
                }
                var all = this._events;
                for (var j = 0, n = all.length; j < n; j++) {
                    var ev = all[j];
                    if (ev && ev.posNt(x, y)) out.push(ev);
                }
                return out;
            };
        }
        var tileEvSrc = srcLet(gmP.tileEventsXy);
        if (tileEvSrc === 'function(x,y){returnthis.tileEvents.filter(function(event){returnevent.posNt(x,y);});}') {
            gmP.tileEventsXy = function(x, y) {
                var all = this.tileEvents, out = [];
                for (var i = 0, n = all.length; i < n; i++) {
                    var ev = all[i];
                    if (ev && ev.posNt(x, y)) out.push(ev);
                }
                return out;
            };
        } else if (tileEvSrc === 'function(x,y){returnthis._tileEvents.filter(event=>event.posNt(x,y));}') {
            gmP.tileEventsXy = function(x, y) {
                var all = this._tileEvents, out = [];
                for (var i = 0, n = all.length; i < n; i++) {
                    var ev = all[i];
                    if (ev && ev.posNt(x, y)) out.push(ev);
                }
                return out;
            };
        }
        if (evXyNtFast && cbP0) {
            var colSrc = srcLet(cbP0.isCollidedWithEvents);
            if (colSrc === 'function(x,y){varevents=$gameMap.eventsXyNt(x,y);returnevents.some(function(event){returnevent.isNormalPriority();});}' ||
                colSrc === 'function(x,y){varevents=$gameMap.eventsXyNt(x,y);returnevents.some(event=>event.isNormalPriority());}') {
                var fastEventsXyNtFn = gmP.eventsXyNt;
                cbP0.isCollidedWithEvents = function(x, y) {
                    var gm = $gameMap;
                    if (gm.eventsXyNt !== fastEventsXyNtFn) {
                        var evs = gm.eventsXyNt(x, y);
                        for (var k = 0; k < evs.length; k++) if (evs[k].isNormalPriority()) return true;
                        return false;
                    }
                    if (gePosInline) {
                        var gs = ensureGrid(gm);
                        if (gs && x === (x | 0) && y === (y | 0) && x >= 0 && y >= 0 && x < gs.w && y < gs.h) {
                            var b = gs.g[y * gs.w + x];
                            if (b) {
                                if (Array.isArray(b)) {
                                    for (var i = 0; i < b.length; i++) {
                                        var e = b[i];
                                        if (e && ((gePosNtInline && geNormInline && e.constructor === Game_Event)
                                            ? (e._x === x && e._y === y && !e._through && e._priorityType === 1)
                                            : (e.posNt(x, y) && e.isNormalPriority()))) return true;
                                    }
                                } else if ((gePosNtInline && geNormInline && b.constructor === Game_Event)
                                    ? (b._x === x && b._y === y && !b._through && b._priorityType === 1)
                                    : (b.posNt(x, y) && b.isNormalPriority())) {
                                    return true;
                                }
                            }
                            if (gs.big.length > 0) {
                                var big = gs.big;
                                for (var bi = 0; bi < big.length; bi++) {
                                    var be = big[bi];
                                    if (be && be.posNt(x, y) && be.isNormalPriority()) return true;
                                }
                            }
                            return false;
                        }
                        if (gs) {
                            var oob = gs.oob;
                            for (var oi = 0; oi < oob.length; oi++) {
                                var oe = oob[oi];
                                if (oe && oe.posNt(x, y) && oe.isNormalPriority()) return true;
                            }
                            if (gs.big.length > 0) {
                                var big2 = gs.big;
                                for (var bi2 = 0; bi2 < big2.length; bi2++) {
                                    var be2 = big2[bi2];
                                    if (be2 && be2.posNt(x, y) && be2.isNormalPriority()) return true;
                                }
                            }
                            return false;
                        }
                    }
                    var all = gm._events;
                    for (var j = 0, n = all.length; j < n; j++) {
                        var ev = all[j];
                        if (ev && ev.posNt(x, y) && ev.isNormalPriority()) return true;
                    }
                    return false;
                };
            }
        }
        // An event asks for every tile whether another event stands there: answered without a list.
        var geCol = typeof Game_Event === 'function' && Game_Event.prototype.isCollidedWithEvents;
        // Off: ux0:/data/runtime_no_event_look.flag
        if (!(window.__hrpgFlags && window.__hrpgFlags.noEventLook) && evXyNtFast && geCol && gePosInline && Object.prototype.hasOwnProperty.call(Game_Event.prototype, 'isCollidedWithEvents') &&
            /^function\(x,y\)\{(?:var)events=\$gameMap\.eventsXyNt\(x,y\);returnevents\.length>0;\}$/.test(srcLet(geCol))) {
            var listXyNt = gmP.eventsXyNt;
            Game_Event.prototype.isCollidedWithEvents = function(x, y) {
                var gm = $gameMap, gs = gm.eventsXyNt === listXyNt ? ensureGrid(gm) : null;
                if (!gs || x !== (x | 0) || y !== (y | 0) || x < 0 || y < 0 || x >= gs.w || y >= gs.h)
                    return geCol.call(this, x, y);
                var b = gs.g[y * gs.w + x], i;
                if (b) {
                    if (Array.isArray(b)) {
                        for (i = 0; i < b.length; i++) if (b[i] && b[i].posNt(x, y)) return true;
                    } else if (b.posNt(x, y)) return true;
                }
                for (i = 0; i < gs.big.length; i++) if (gs.big[i] && gs.big[i].posNt(x, y)) return true;
                return false;
            };
            Game_Event.prototype.isCollidedWithEvents.__hrpgOrig = geCol;
        }
        console.log('[logic-fast] O(1) spatial-grid Game_Map eventsXy/collision on (grid=' + gePosInline + ')');
    }

    // --- O(N log N) zero-alloc typed-array A* Game_Character.findDirectionTo ---
    // Replaces O(N^2) linear nodeList/openList/closedList scans and per-node
    // object allocations in both stock MV/MZ (4-dir) and VE_DiagonalMovement
    // (8-dir) pathfinding while preserving exact tie-breaking and directions.
    if (typeof Game_Character === 'function' && Game_Character.prototype &&
        typeof Game_Character.prototype.findDirectionTo === 'function') {
        var gcP = Game_Character.prototype;
        var fdtSrc = srcLet(gcP.findDirectionTo);
        var fdtIsStock = fdtSrc.indexOf('function(goalX,goalY){varsearchLimit=this.searchLimit();varmapWidth=$gameMap.width();varnodeList=[];varopenList=[];varclosedList=[];') === 0 &&
            fdtSrc.indexOf('for(varj=0;j<4;j++){vardirection=2+j*2;') > 0 &&
            fdtSrc.indexOf('if(!this.canPass(x1,y1,direction)){continue;}') > 0;
        var fdtIsVeDiag = !fdtIsStock &&
            fdtSrc.indexOf('function(goalX,goalY){varsearchLimit=this.searchLimit();varmapWidth=$gameMap.width();varnodeList=[];varopenList=[];varclosedList=[];') === 0 &&
            fdtSrc.indexOf('varlist=[2,4,6,8,1,3,7,9,];') > 0 &&
            fdtSrc.indexOf('if(!this.canPassFindDirection(x1,y1,direction))continue;') > 0;
        if (fdtIsStock || fdtIsVeDiag) {
            var astarCap = 0, astarStamp = 0;
            var aClosed = null, aOpen = null, aG = null, aF = null, aParent = null, aSeq = null;
            var aHeapPos = null, aHeapCap = 0;
            var DIRS8 = [2, 4, 6, 8, 1, 3, 7, 9];
            var origFdt = gcP.findDirectionTo;
            var cpBase = typeof Game_CharacterBase === 'function' && Game_CharacterBase.prototype ? Game_CharacterBase.prototype.canPass : null;
            var cpSrc = cpBase ? srcLet(cpBase) : '';
            var cpStockStr = 'function(x,y,d){varx2=$gameMap.roundXWithDirection(x,d);vary2=$gameMap.roundYWithDirection(y,d);if(!$gameMap.isValid(x2,y2)){returnfalse;}if(this.isThrough()||this.isDebugThrough()){returntrue;}if(!this.isMapPassable(x,y,d)){returnfalse;}if(this.isCollidedWithCharacters(x2,y2)){returnfalse;}returntrue;}';
            var cpThroughValid = !fdtIsVeDiag && (
                cpSrc === cpStockStr ||
                (cpSrc === 'function(x,y,d){if(this._addedHitboxUp||this._addedHitboxLeft||this._addedHitboxRight||this._addedHitboxDown)returnthis.isThrough();returnYanfly.EvHbRs.Game_CharacterBase_canPass.call(this,x,y,d);}' &&
                 typeof Yanfly === 'object' && Yanfly && Yanfly.EvHbRs &&
                 srcLet(Yanfly.EvHbRs.Game_CharacterBase_canPass) === cpStockStr)
            );
            var gmDistRef = typeof Game_Map === 'function' && Game_Map.prototype ? Game_Map.prototype.distance : null;
            var gmDistManhattan = !fdtIsVeDiag && !!gmDistRef &&
                srcLet(gmDistRef) === 'function(x1,y1,x2,y2){returnMath.abs(this.deltaX(x1,x2))+Math.abs(this.deltaY(y1,y2));}';
            function astarEnsure(sz) {
                if (sz > astarCap) {
                    astarCap = sz;
                    aClosed = new Int32Array(sz);
                    aOpen = new Int32Array(sz);
                    aG = new Float64Array(sz);
                    aF = new Float64Array(sz);
                    aParent = new Int32Array(sz);
                    aSeq = new Int32Array(sz);
                    astarStamp = 0;
                }
                if (++astarStamp >= 0x7FFFFFF0) {
                    aClosed.fill(0);
                    aOpen.fill(0);
                    astarStamp = 1;
                }
                if (aHeapCap < 256) {
                    aHeapCap = 1024;
                    aHeapPos = new Int32Array(aHeapCap);
                }
            }
            function heapBetter(p1, p2) {
                var f1 = aF[p1], f2 = aF[p2];
                return f1 < f2 || (f1 === f2 && aSeq[p1] < aSeq[p2]);
            }
            gcP.findDirectionTo = function(goalX, goalY) {
                if (this.x === goalX && this.y === goalY) return 0;
                var gm = $gameMap;
                var mapWidth = gm.width() | 0, mapHeight = gm.height() | 0;
                var sz = mapWidth * mapHeight;
                if (!(mapWidth > 0 && mapHeight > 0) || sz > 262144) return origFdt.call(this, goalX, goalY);
                var searchLimit = this.searchLimit();
                var startX = this.x | 0, startY = this.y | 0;
                var startPos = startY * mapWidth + startX;
                if (startPos < 0 || startPos >= sz) return origFdt.call(this, goalX, goalY);
                var startH = gm.distance(startX, startY, goalX, goalY);
                var isManhattan = gmDistManhattan && gm.distance === gmDistRef;
                if (cpThroughValid && isManhattan && searchLimit > 0 && this.canPass === cpBase &&
                    (this.isThrough() || this.isDebugThrough())) {
                    for (var td = 2; td <= 8; td += 2) {
                        var tx = gm.roundXWithDirection(startX, td);
                        var ty = gm.roundYWithDirection(startY, td);
                        if (!gm.isValid(tx, ty)) continue;
                        if (gm.distance(tx, ty, goalX, goalY) < startH) return td;
                    }
                }
                astarEnsure(sz);
                var stamp = astarStamp;
                var seq = 1;
                aOpen[startPos] = stamp;
                aG[startPos] = 0;
                aF[startPos] = startH;
                aParent[startPos] = -1;
                aSeq[startPos] = seq++;
                var bestPos = startPos, bestH = startH;
                var canEarlyStop = isManhattan && startH > searchLimit;
                var earlyStopH = startH - searchLimit;
                var heapLen = 1;
                aHeapPos[0] = startPos;
                var dirCount = fdtIsVeDiag ? 8 : 4;
                var foundOpt = false;
                while (heapLen > 0) {
                    var pos1 = aHeapPos[0];
                    heapLen--;
                    if (heapLen > 0) {
                        var last = aHeapPos[heapLen];
                        var hi = 0;
                        while (true) {
                            var l = (hi << 1) + 1;
                            if (l >= heapLen) break;
                            var r = l + 1;
                            var sm = (r < heapLen && heapBetter(aHeapPos[r], aHeapPos[l])) ? r : l;
                            if (!heapBetter(aHeapPos[sm], last)) break;
                            aHeapPos[hi] = aHeapPos[sm];
                            hi = sm;
                        }
                        aHeapPos[hi] = last;
                    }
                    if (aClosed[pos1] === stamp) continue;
                    aClosed[pos1] = stamp;
                    var x1 = pos1 % mapWidth;
                    var y1 = (pos1 - x1) / mapWidth;
                    if (x1 === goalX && y1 === goalY) {
                        bestPos = pos1;
                        break;
                    }
                    var g1 = aG[pos1];
                    if (g1 >= searchLimit) continue;
                    for (var di = 0; di < dirCount; di++) {
                        var direction = fdtIsVeDiag ? DIRS8[di] : (2 + di * 2);
                        var x2, y2;
                        if (direction % 2 === 0) {
                            x2 = gm.roundXWithDirection(x1, direction);
                            y2 = gm.roundYWithDirection(y1, direction);
                        } else {
                            var horz = (direction === 1 || direction === 7) ? 4 : 6;
                            var vert = (direction === 1 || direction === 3) ? 2 : 8;
                            x2 = gm.roundXWithDirection(x1, horz);
                            y2 = gm.roundYWithDirection(y1, vert);
                        }
                        var pos2 = y2 * mapWidth + x2;
                        if (pos2 < 0 || pos2 >= sz) continue;
                        if (aClosed[pos2] === stamp) continue;
                        if (fdtIsVeDiag ? !this.canPassFindDirection(x1, y1, direction) : !this.canPass(x1, y1, direction)) continue;
                        var g2 = g1 + ((direction % 2 === 0) ? 1 : 1.4);
                        if (aOpen[pos2] !== stamp || g2 < aG[pos2]) {
                            var h2 = gm.distance(x2, y2, goalX, goalY);
                            var f2 = g2 + h2;
                            if (aOpen[pos2] !== stamp) {
                                aOpen[pos2] = stamp;
                                aSeq[pos2] = seq++;
                            }
                            aParent[pos2] = pos1;
                            aG[pos2] = g2;
                            aF[pos2] = f2;
                            var bh = f2 - g2;
                            if (bh < bestH) {
                                bestH = bh;
                                bestPos = pos2;
                                if (canEarlyStop && bestH <= earlyStopH) {
                                    foundOpt = true;
                                    break;
                                }
                            }
                            if (heapLen >= aHeapCap) {
                                aHeapCap *= 2;
                                var bigger = new Int32Array(aHeapCap);
                                bigger.set(aHeapPos);
                                aHeapPos = bigger;
                            }
                            var ci = heapLen++;
                            while (ci > 0) {
                                var pi = (ci - 1) >> 1;
                                if (!heapBetter(pos2, aHeapPos[pi])) break;
                                aHeapPos[ci] = aHeapPos[pi];
                                ci = pi;
                            }
                            aHeapPos[ci] = pos2;
                        }
                    }
                    if (foundOpt) break;
                }
                var nodePos = bestPos;
                while (aParent[nodePos] >= 0 && aParent[nodePos] !== startPos) {
                    nodePos = aParent[nodePos];
                }
                var nx = nodePos % mapWidth;
                var ny = (nodePos - nx) / mapWidth;
                var deltaX1 = gm.deltaX(nx, startX);
                var deltaY1 = gm.deltaY(ny, startY);
                if (fdtIsVeDiag && deltaX1 !== 0 && deltaY1 !== 0) {
                    if (deltaX1 < 0 && deltaY1 > 0) return 1;
                    if (deltaX1 > 0 && deltaY1 > 0) return 3;
                    if (deltaX1 < 0 && deltaY1 < 0) return 7;
                    if (deltaX1 > 0 && deltaY1 < 0) return 9;
                }
                if (deltaY1 > 0) return 2;
                if (deltaX1 < 0) return 4;
                if (deltaX1 > 0) return 6;
                if (deltaY1 < 0) return 8;
                var deltaX2 = this.deltaXFrom(goalX);
                var deltaY2 = this.deltaYFrom(goalY);
                if (Math.abs(deltaX2) > Math.abs(deltaY2)) return deltaX2 > 0 ? 4 : 6;
                if (deltaY2 !== 0) return deltaY2 > 0 ? 8 : 2;
                return 0;
            };
            console.log('[logic-fast] fast A* Game_Character.findDirectionTo on (' + (fdtIsVeDiag ? 'VE_Diagonal' : 'stock') + ')');
        }
    }

    // --- Stock-guarded lazy Sprite_Character creation for permanently graphicless events (MV & MZ) ---
    if (typeof Spriteset_Map === 'function' && Spriteset_Map.prototype &&
        typeof Spriteset_Map.prototype.createCharacters === 'function' &&
        typeof Sprite_Character === 'function' &&
        typeof Game_CharacterBase === 'function' && Game_CharacterBase.prototype &&
        !window.__hrpgNoLazyCharSprites) {
        var ccSrc = srcLet(Spriteset_Map.prototype.createCharacters);
        var ccStockMv = 'function(){this._characterSprites=[];$gameMap.events().forEach(function(event){this._characterSprites.push(newSprite_Character(event));},this);$gameMap.vehicles().forEach(function(vehicle){this._characterSprites.push(newSprite_Character(vehicle));},this);$gamePlayer.followers().reverseEach(function(follower){this._characterSprites.push(newSprite_Character(follower));},this);this._characterSprites.push(newSprite_Character($gamePlayer));for(vari=0;i<this._characterSprites.length;i++){this._tilemap.addChild(this._characterSprites[i]);}}';
        var ccStockMz = 'function(){this._characterSprites=[];for(vareventof$gameMap.events()){this._characterSprites.push(newSprite_Character(event));}for(varvehicleof$gameMap.vehicles()){this._characterSprites.push(newSprite_Character(vehicle));}for(varfollowerof$gamePlayer.followers().reverseData()){this._characterSprites.push(newSprite_Character(follower));}this._characterSprites.push(newSprite_Character($gamePlayer));for(varspriteofthis._characterSprites){this._tilemap.addChild(sprite);}}';
        var ccIsMv = (ccSrc === ccStockMv);
        var ccIsMz = (ccSrc === ccStockMz);
        var ccIsSafeWrap = !ccIsMv && !ccIsMz &&
            ccSrc.indexOf('createCharacters.call(this)') !== -1 &&
            (ccSrc.indexOf('createDoodads()') !== -1 ||
             ccSrc.indexOf('createGroundLayer()') !== -1 ||
             ccSrc.indexOf('createMapObjs()') !== -1);
        var ccSeen = blankCharSpriteShowsNothing(gameCharSprite || {}, srcLet);
        if (ccSeen) {
            console.log('[logic-fast] lazy graphicless event Sprite_Character off (plugin changes ' + ccSeen + ')');
        } else if (ccIsMv || ccIsMz || ccIsSafeWrap) {
            var skippedEvSprites = new WeakSet();
            var activeCharSpriteset = null;
            var listNoComments = window.__hrpgListNoComments;   // saves reading the list from the file
            var eventNeedsSprite = function(ev) {
                if (!ev) return false;
                if (ev._characterName || ev._tileId > 0 || ev._animationId > 0 || ev._balloonId > 0) return true;
                var data = typeof ev.event === 'function' ? ev.event() : null;
                if (!data || !Array.isArray(data.pages)) return true;
                // Plugin tags (labels, indicators) live in the note or a comment.
                if (data.note) return true;
                var pages = data.pages;
                for (var p = 0; p < pages.length; p++) {
                    var pg = pages[p];
                    if (!pg) continue;
                    if (pg.image && (pg.image.characterName || pg.image.tileId > 0)) return true;
                    if (listNoComments && listNoComments(pg)) continue;
                    var list = pg.list || [];
                    for (var li = 0; li < list.length; li++) if (list[li] && list[li].code === 108) return true;
                }
                return false;
            };
            var ensureEvSprite = function(ev) {
                if (!ev || !skippedEvSprites.has(ev)) return;
                skippedEvSprites.delete(ev);
                var ss = (typeof SceneManager !== 'undefined' && SceneManager._scene && SceneManager._scene._spriteset) || activeCharSpriteset;
                if (ss && !ss._destroyed && ss._characterSprites && ss._tilemap &&
                    typeof $gameMap === 'object' && $gameMap && Array.isArray($gameMap._events) &&
                    $gameMap._events[ev._eventId] === ev) {
                    var spr = new Sprite_Character(ev);
                    ss._characterSprites.push(spr);
                    ss._tilemap.addChild(spr);
                }
            };
            if (ccIsSafeWrap) {
                var origCreateChars = Spriteset_Map.prototype.createCharacters;
                Spriteset_Map.prototype.createCharacters = function() {
                    activeCharSpriteset = this;
                    var gm = (typeof $gameMap === 'object') ? $gameMap : null;
                    if (!gm || typeof gm.events !== 'function') return origCreateChars.call(this);
                    var allEvs = gm.events();
                    var visEvs = [];
                    for (var i = 0; i < allEvs.length; i++) {
                        var ev = allEvs[i];
                        if (eventNeedsSprite(ev)) visEvs.push(ev);
                        else skippedEvSprites.add(ev);
                    }
                    var hadOwn = Object.prototype.hasOwnProperty.call(gm, 'events');
                    var prevOwn = hadOwn ? gm.events : undefined;
                    gm.events = function() { return visEvs; };
                    try {
                        return origCreateChars.call(this);
                    } finally {
                        if (hadOwn) gm.events = prevOwn;
                        else delete gm.events;
                    }
                };
            } else {
                Spriteset_Map.prototype.createCharacters = function() {
                    activeCharSpriteset = this;
                    this._characterSprites = [];
                    var evs = $gameMap.events();
                    for (var i = 0; i < evs.length; i++) {
                        var ev = evs[i];
                        if (eventNeedsSprite(ev)) {
                            this._characterSprites.push(new Sprite_Character(ev));
                        } else {
                            skippedEvSprites.add(ev);
                        }
                    }
                    var vehs = $gameMap.vehicles();
                    for (var vi = 0; vi < vehs.length; vi++) {
                        this._characterSprites.push(new Sprite_Character(vehs[vi]));
                    }
                    if (ccIsMz) {
                        var fols = $gamePlayer.followers().reverseData();
                        for (var fi = 0; fi < fols.length; fi++) {
                            this._characterSprites.push(new Sprite_Character(fols[fi]));
                        }
                    } else {
                        $gamePlayer.followers().reverseEach(function(follower) {
                            this._characterSprites.push(new Sprite_Character(follower));
                        }, this);
                    }
                    this._characterSprites.push(new Sprite_Character($gamePlayer));
                    for (var si = 0; si < this._characterSprites.length; si++) {
                        this._tilemap.addChild(this._characterSprites[si]);
                    }
                };
            }
            var cbP = Game_CharacterBase.prototype;
            ['setImage', 'setTileImage', 'requestAnimation', 'requestBalloon',
             'setBobble', 'setupInputIcon', 'setupShadow', 'setupEventcon', 'startEventcon'].forEach(function(m) {
                if (typeof cbP[m] === 'function') {
                    var origM = cbP[m];
                    cbP[m] = function() {
                        var r = origM.apply(this, arguments);
                        if (skippedEvSprites.has(this)) ensureEvSprite(this);
                        return r;
                    };
                }
            });
            if (typeof Game_Temp === 'function' && Game_Temp.prototype) {
                if (typeof Game_Temp.prototype.requestAnimation === 'function') {
                    var origGtAnim = Game_Temp.prototype.requestAnimation;
                    Game_Temp.prototype.requestAnimation = function(targets) {
                        if (Array.isArray(targets)) {
                            for (var ti = 0; ti < targets.length; ti++) {
                                if (skippedEvSprites.has(targets[ti])) ensureEvSprite(targets[ti]);
                            }
                        }
                        return origGtAnim.apply(this, arguments);
                    };
                }
                if (typeof Game_Temp.prototype.requestBalloon === 'function') {
                    var origGtBal = Game_Temp.prototype.requestBalloon;
                    Game_Temp.prototype.requestBalloon = function(target) {
                        if (skippedEvSprites.has(target)) ensureEvSprite(target);
                        return origGtBal.apply(this, arguments);
                    };
                }
            }
            console.log('[logic-fast] lazy graphicless event Sprite_Character on (' + (ccIsMz ? 'MZ' : (ccIsSafeWrap ? 'MV-wrap' : 'MV')) + ')');
        }
    }

    // --- Lazy YEP_EventMiniLabel: skip Window_EventMiniLabel for non-events & events without <MINI LABEL>/<MINI WINDOW> tags ---
    if (typeof Sprite_Character === 'function' && Sprite_Character.prototype &&
        typeof Sprite_Character.prototype.setupMiniLabel === 'function' &&
        typeof Window_EventMiniLabel === 'function' &&
        !window.__hrpgNoLazyMiniLabel) {
        var origSetupMiniLabel = Sprite_Character.prototype.setupMiniLabel;
        var origUpdateMiniLabel = Sprite_Character.prototype.updateMiniLabel;
        var origUpdateMiniLabelZoom = Sprite_Character.prototype.updateMiniLabelZoom;
        var miniLabelTagRe = /<(?:MINI WINDOW|MINI LABEL):/i;
        function charCanHaveMiniLabel(ch) {
            if (!ch || !ch._eventId || typeof ch.event !== 'function') return false;
            var ev = ch.event();
            if (!ev || !ev.pages) return true;
            if (ev.__hrpgHasMiniLabel !== undefined) return ev.__hrpgHasMiniLabel;
            var has = false;
            for (var pi = 0; pi < ev.pages.length && !has; pi++) {
                var list = ev.pages[pi] && ev.pages[pi].list;
                if (!list) continue;
                for (var ci = 0; ci < list.length; ci++) {
                    var cmd = list[ci];
                    if (cmd && (cmd.code === 108 || cmd.code === 408) &&
                        cmd.parameters && typeof cmd.parameters[0] === 'string' &&
                        miniLabelTagRe.test(cmd.parameters[0])) {
                        has = true;
                        break;
                    }
                }
            }
            ev.__hrpgHasMiniLabel = has;
            return has;
        }
        // A sprite that already has a label runs the plugin's setup every
        // frame as before: it adds the label once its text is not empty.
        Sprite_Character.prototype.setupMiniLabel = function() {
            if (this._miniLabel) return origSetupMiniLabel.call(this);
            if (!charCanHaveMiniLabel(this._character)) {
                this._hrpgNoMiniLabel = true;
                return;
            }
            return origSetupMiniLabel.call(this);
        };
        Sprite_Character.prototype.setupMiniLabel.__hrpgLazyOrig = origSetupMiniLabel;
        if (typeof origUpdateMiniLabel === 'function') {
            Sprite_Character.prototype.updateMiniLabel = function() {
                if (this._hrpgNoMiniLabel) return;
                return origUpdateMiniLabel.call(this);
            };
            Sprite_Character.prototype.updateMiniLabel.__hrpgLazyOrig = origUpdateMiniLabel;
        }
        if (typeof origUpdateMiniLabelZoom === 'function') {
            Sprite_Character.prototype.updateMiniLabelZoom = function() {
                if (this._hrpgNoMiniLabel || !this._miniLabel) return;
                return origUpdateMiniLabelZoom.call(this);
            };
            Sprite_Character.prototype.updateMiniLabelZoom.__hrpgLazyOrig = origUpdateMiniLabelZoom;
        }
        console.log('[logic-fast] lazy YEP_EventMiniLabel on');
    }

    // --- Stationary Sprite_Character update cache (MV / EventEffects / YEP_EventMiniLabel / TMAnimeLight / TMCharacterEx) ---
    // When a character sprite's bitmap is loaded, it has no active children/animations/
    // balloons/mini-label/effects, and every visual input on the character and map
    // matches the previous tick, skip redundant per-frame update work (~45 calls/sprite).
    if (typeof Sprite_Character === 'function' && Sprite_Character.prototype &&
        !window.__hrpgNoScStationaryCache) {
        var scP = Sprite_Character.prototype;
        var scUpdSrc = srcLet(scP.update);
        var scKnownUpd =
            scUpdSrc === 'function(){Sprite_Base.prototype.update.call(this);this.updateBitmap();this.updateFrame();this.updatePosition();this.updateAnimation();this.updateBalloon();this.updateOther();}' ||
            scUpdSrc === 'function(){_Sprite_Character_update.call(this);this.updateTone();this.updateAngle();this.updateCrossFade();}' ||
            scUpdSrc === 'function(){Yanfly.EML.Sprite_Character_update.call(this);this.updateMiniLabel();this.updateMiniLabelZoom();}' ||
            scUpdSrc === 'function(){_Sprite_Character_update.call(this);this.updateAnimeLight();}';
        var scKnownUb = srcLet(scP.updateBitmap) ===
            'function(){if(this.isImageChanged()){this._tilesetId=$gameMap.tilesetId();this._tileId=this._character.tileId();this._characterName=this._character.characterName();this._characterIndex=this._character.characterIndex();if(this._tileId>0){this.setTileBitmap();}else{this.setCharacterBitmap();}}}';
        var scKnownIic = srcLet(scP.isImageChanged) ===
            'function(){return(this._tilesetId!==$gameMap.tilesetId()||this._tileId!==this._character.tileId()||this._characterName!==this._character.characterName()||this._characterIndex!==this._character.characterIndex());}';
        var scKnownUf = srcLet(scP.updateFrame) ===
            'function(){if(this._tileId>0){this.updateTileFrame();}else{this.updateCharacterFrame();}}';
        if (scKnownUpd && scKnownUb && scKnownIic && scKnownUf) {
            var origScStationaryUpd = scP.update;
            scP.update = function() {
                var ch = this._character;
                var st = this._hrpgScSnap;
                if (st && ch && this.constructor === Sprite_Character &&
                    this.children.length === 0 &&
                    (!this._animationSprites || this._animationSprites.length === 0) &&
                    !this._balloonSprite && !this._upperBody && !this._hiding &&
                    !this._miniLabel && this._tileId === 0 &&
                    !ch._animationId && !ch._balloonId &&
                    this.visible === !ch._transparent &&
                    !ch._requestAnimeLight && this._animeLight === ch._animeLight &&
                    !(ch._IgDuration > 0) && !(ch._toneDuration > 0) && !ch._offsets2) {
                    var gm = $gameMap, dm = $dataMap, bm = this._bitmap;
                    if (st.ch === ch && st.gm === gm && st.dm === dm && st.bm === bm &&
                        bm && (bm._loadingState === 'loaded' || bm._loadingState === 'none') &&
                        gm && st.dx === gm._displayX && st.dy === gm._displayY && st.ts === gm._tilesetId &&
                        st.rx === ch._realX && st.ry === ch._realY && st.jc === ch._jumpCount &&
                        st.pat === ch._pattern && st.dir === ch._direction &&
                        st.cn === ch._characterName && st.ci === ch._characterIndex && st.tid === ch._tileId &&
                        st.op === ch._opacity && st.bl === ch._blendMode && st.bd === ch._bushDepth &&
                        st.tr === ch._transparent && st.pt === ch._priorityType &&
                        st.ox === ch._offsetX && st.oy === ch._offsetY &&
                        st.ang === ch._angle && st.usd === ch._upSideDown &&
                        st.sx === ch._shiftTMExX && st.sy === ch._shiftTMExY &&
                        st.atx === ch._angleTMEx && st.scx === ch._scaleTMExX && st.scy === ch._scaleTMExY &&
                        st.ax === ch._anchorTMExX && st.ay === ch._anchorTMExY) {
                        var ct = ch._tone;
                        if (!ct || (st.t0 === ct[0] && st.t1 === ct[1] && st.t2 === ct[2] && st.t3 === ct[3])) {
                            return;
                        }
                    }
                }
                origScStationaryUpd.call(this);
                if (ch && this.constructor === Sprite_Character &&
                    this.children.length === 0 &&
                    (!this._animationSprites || this._animationSprites.length === 0) &&
                    !this._balloonSprite && !this._upperBody && !this._hiding &&
                    !this._miniLabel && this._tileId === 0 &&
                    !ch._animationId && !ch._balloonId &&
                    !ch._requestAnimeLight && this._animeLight === ch._animeLight &&
                    !(ch._IgDuration > 0) && !(ch._toneDuration > 0) && !ch._offsets2) {
                    var bm2 = this._bitmap;
                    if (bm2 && (bm2._loadingState === 'loaded' || bm2._loadingState === 'none')) {
                        var gm2 = $gameMap;
                        var ct2 = ch._tone;
                        if (!st) {
                            st = this._hrpgScSnap = {
                                ch: null, gm: null, dm: null, bm: null,
                                dx: 0, dy: 0, ts: 0, rx: 0, ry: 0, jc: 0,
                                pat: -1, dir: -1, cn: '', ci: -1, tid: -1,
                                op: -1, bl: -1, bd: -1, tr: false, pt: -1,
                                ox: undefined, oy: undefined, ang: undefined, usd: undefined,
                                sx: undefined, sy: undefined, atx: undefined,
                                scx: undefined, scy: undefined, ax: undefined, ay: undefined,
                                t0: 0, t1: 0, t2: 0, t3: 0
                            };
                        }
                        st.ch = ch; st.gm = gm2; st.dm = $dataMap; st.bm = bm2;
                        st.dx = gm2 ? gm2._displayX : 0; st.dy = gm2 ? gm2._displayY : 0; st.ts = gm2 ? gm2._tilesetId : 0;
                        st.rx = ch._realX; st.ry = ch._realY; st.jc = ch._jumpCount;
                        st.pat = ch._pattern; st.dir = ch._direction;
                        st.cn = ch._characterName; st.ci = ch._characterIndex; st.tid = ch._tileId;
                        st.op = ch._opacity; st.bl = ch._blendMode; st.bd = ch._bushDepth;
                        st.tr = ch._transparent; st.pt = ch._priorityType;
                        st.ox = ch._offsetX; st.oy = ch._offsetY;
                        st.ang = ch._angle; st.usd = ch._upSideDown;
                        st.sx = ch._shiftTMExX; st.sy = ch._shiftTMExY;
                        st.atx = ch._angleTMEx; st.scx = ch._scaleTMExX; st.scy = ch._scaleTMExY;
                        st.ax = ch._anchorTMExX; st.ay = ch._anchorTMExY;
                        if (ct2) { st.t0 = ct2[0]; st.t1 = ct2[1]; st.t2 = ct2[2]; st.t3 = ct2[3]; }
                        else { st.t0 = 0; st.t1 = 0; st.t2 = 0; st.t3 = 0; }
                    }
                } else if (st) {
                    st.ch = null;
                }
            };
            console.log('[logic-fast] stationary Sprite_Character update cache on');
        }
    }

    // --- Zero-alloc MV & MZ Game_BattlerBase trait aggregators ---
    // Stock traitsPi/traitsSum/traitsSumAll chain traitObjects().reduce(concat)
    // .filter().filter().reduce(), allocating ~15 arrays + 5 closures per call.
    if (typeof Game_BattlerBase === 'function' && Game_BattlerBase.prototype) {
        var bbP = Game_BattlerBase.prototype;
        var allTrSrc = srcLet(bbP.allTraits);
        var trSrc = srcLet(bbP.traits);
        var trIdSrc = srcLet(bbP.traitsWithId);
        var trPiSrc = srcLet(bbP.traitsPi);
        var trSumSrc = srcLet(bbP.traitsSum);
        var trSumAllSrc = srcLet(bbP.traitsSumAll);
        var baseTraitsStock =
            (allTrSrc === 'function(){returnthis.traitObjects().reduce(function(r,obj){returnr.concat(obj.traits);},[]);}' ||
             allTrSrc === 'function(){returnthis.traitObjects().reduce((r,obj)=>r.concat(obj.traits),[]);}') &&
            (trSrc === 'function(code){returnthis.allTraits().filter(function(trait){returntrait.code===code;});}' ||
             trSrc === 'function(code){returnthis.allTraits().filter(trait=>trait.code===code);}') &&
            (trIdSrc === 'function(code,id){returnthis.allTraits().filter(function(trait){returntrait.code===code&&trait.dataId===id;});}' ||
             trIdSrc === 'function(code,id){returnthis.allTraits().filter(trait=>trait.code===code&&trait.dataId===id);}');
        if (baseTraitsStock) {
            var stockAllTr = bbP.allTraits, stockTr = bbP.traits, stockTrId = bbP.traitsWithId;
            var stBbTo = bbP.traitObjects;
            var stActTo = typeof Game_Actor === 'function' ? Game_Actor.prototype.traitObjects : null;
            var stEnTo = typeof Game_Enemy === 'function' ? Game_Enemy.prototype.traitObjects : null;
            var stockStatesSrc1 = 'function(){returnthis._states.map(function(id){return$dataStates[id];});}';
            var stockStatesSrc2 = 'function(){returnthis._states.map(id=>$dataStates[id]);}';
            var statesSrc = srcLet(bbP.states);
            var statesIsStock = (statesSrc === stockStatesSrc1 || statesSrc === stockStatesSrc2);
            var statesIsAps = !statesIsStock &&
                typeof Yanfly === 'object' && Yanfly && Yanfly.APS &&
                typeof Yanfly.APS.Game_BattlerBase_states === 'function' &&
                (srcLet(Yanfly.APS.Game_BattlerBase_states) === stockStatesSrc1 ||
                 srcLet(Yanfly.APS.Game_BattlerBase_states) === stockStatesSrc2) &&
                statesSrc === 'function(){vararray=Yanfly.APS.Game_BattlerBase_states.call(this);array=array.concat(this.passiveStates());this.sortPassiveStates(array);returnarray;}' &&
                srcLet(bbP.passiveStates) === 'function(){vararray=[];varraw=this.passiveStatesRaw();for(vari=0;i<raw.length;++i){varstate=$dataStates[raw[i]];if(state&&array.contains(state))continue;array.push(state);}returnarray;}';
            var stockEquipsSrc1 = 'function(){returnthis._equips.map(function(item){returnitem.object();});}';
            var stockEquipsSrc2 = 'function(){returnthis._equips.map(item=>item.object());}';
            var equipsSrc = typeof Game_Actor === 'function' ? srcLet(Game_Actor.prototype.equips) : '';
            var equipsIsStock = (equipsSrc === stockEquipsSrc1 || equipsSrc === stockEquipsSrc2);
            var equipsIsYepCore = !equipsIsStock &&
                typeof Yanfly === 'object' && Yanfly && Yanfly.Equip &&
                typeof Yanfly.Equip.Game_Actor_equips === 'function' &&
                (srcLet(Yanfly.Equip.Game_Actor_equips) === stockEquipsSrc1 ||
                 srcLet(Yanfly.Equip.Game_Actor_equips) === stockEquipsSrc2) &&
                equipsSrc === 'function(){for(vari=0;i<this.currentClass().equipSlots.length;++i){if(this._equips[i]===undefined||this._equips[i]===null){this._equips[i]=newGame_Item();}}returnYanfly.Equip.Game_Actor_equips.call(this);}';
            var actorDirectOk = typeof Game_Actor === 'function' && stActTo &&
                (srcLet(stActTo) === 'function(){varobjects=Game_Battler.prototype.traitObjects.call(this);objects=objects.concat([this.actor(),this.currentClass()]);varequips=this.equips();for(vari=0;i<equips.length;i++){varitem=equips[i];if(item){objects.push(item);}}returnobjects;}' ||
                 srcLet(stActTo) === 'function(){varobjects=Game_Battler.prototype.traitObjects.call(this);objects.push(this.actor(),this.currentClass());for(varitemofthis.equips()){if(item){objects.push(item);}}returnobjects;}') &&
                Game_Battler.prototype.traitObjects === stBbTo &&
                srcLet(stBbTo) === 'function(){returnthis.states();}' &&
                (statesIsStock || statesIsAps) &&
                (equipsIsStock || equipsIsYepCore) &&
                srcLet(Game_Actor.prototype.actor) === 'function(){return$dataActors[this._actorId];}' &&
                srcLet(Game_Actor.prototype.currentClass) === 'function(){return$dataClasses[this._classId];}';
            var enemyDirectOk = typeof Game_Enemy === 'function' && stEnTo &&
                srcLet(stEnTo) === 'function(){returnGame_Battler.prototype.traitObjects.call(this).concat(this.enemy());}' &&
                Game_Battler.prototype.traitObjects === stBbTo &&
                srcLet(stBbTo) === 'function(){returnthis.states();}' &&
                (statesIsStock || statesIsAps) &&
                srcLet(Game_Enemy.prototype.enemy) === 'function(){return$dataEnemies[this._enemyId];}';
            var stStatesFn = bbP.states;
            var stPassiveStatesFn = statesIsAps ? bbP.passiveStates : null;
            var stEquipsFn = typeof Game_Actor === 'function' ? Game_Actor.prototype.equips : null;
            var stActorFn = typeof Game_Actor === 'function' ? Game_Actor.prototype.actor : null;
            var stClassFn = typeof Game_Actor === 'function' ? Game_Actor.prototype.currentClass : null;
            var stEnemyFn = typeof Game_Enemy === 'function' ? Game_Enemy.prototype.enemy : null;
            function ensureYepEquips(actor) {
                var cls = $dataClasses[actor._classId];
                var slots = cls && cls.equipSlots;
                var eq = actor._equips;
                if (slots) {
                    for (var i = 0, n = slots.length; i < n; i++) {
                        if (eq[i] === undefined || eq[i] === null) eq[i] = new Game_Item();
                    }
                }
                return eq;
            }
            // A plugin that replaces traitObjects often builds its result by
            // pushing onto the array equips() returned (TMPassiveSkill pushes
            // every skill into it). Stock equips() makes a fresh array each
            // call, so that is harmless; a shared cached array would be left
            // polluted and the next caller would walk slots that do not exist
            // (Ricoche, issue 69). Only share it while traitObjects is stock.
            var actorToStock = typeof Game_Actor === 'function' && stActTo &&
                (srcLet(stActTo) === 'function(){varobjects=Game_Battler.prototype.traitObjects.call(this);objects=objects.concat([this.actor(),this.currentClass()]);varequips=this.equips();for(vari=0;i<equips.length;i++){varitem=equips[i];if(item){objects.push(item);}}returnobjects;}' ||
                 srcLet(stActTo) === 'function(){varobjects=Game_Battler.prototype.traitObjects.call(this);objects.push(this.actor(),this.currentClass());for(varitemofthis.equips()){if(item){objects.push(item);}}returnobjects;}');
            if ((equipsIsStock || equipsIsYepCore) && actorToStock && !window.__hrpgNoEquipsMemo) {
                var origEquipsFn = Game_Actor.prototype.equips;
                var eqCacheByActor = new WeakMap();
                Game_Actor.prototype.equips = function() {
                    var eq = equipsIsYepCore ? ensureYepEquips(this) : this._equips;
                    if (!eq) return origEquipsFn.call(this);
                    var n = eq.length;
                    var c = eqCacheByActor.get(this);
                    if (c && c.src === eq && c.len === n && c.res.length === n &&
                        c.wTab === $dataWeapons && c.aTab === $dataArmors) {
                        var hit = true, ids = c.ids, cls = c.cls;
                        for (var i = 0; i < n; i++) {
                            var s = eq[i];
                            if (!s) {
                                if (ids[i] !== -1) { hit = false; break; }
                            } else if (s._itemId !== ids[i] || s._dataClass !== cls[i]) {
                                hit = false; break;
                            }
                        }
                        if (hit) return c.res;
                    }
                    var res = new Array(n), nIds = new Array(n), nCls = new Array(n);
                    for (var j = 0; j < n; j++) {
                        var sj = eq[j];
                        if (!sj) {
                            res[j] = null; nIds[j] = -1; nCls[j] = '';
                        } else {
                            nIds[j] = sj._itemId; nCls[j] = sj._dataClass;
                            res[j] = sj.object();
                        }
                    }
                    eqCacheByActor.set(this, { src: eq, len: n, wTab: $dataWeapons, aTab: $dataArmors, ids: nIds, cls: nCls, res: res });
                    return res;
                };
                stEquipsFn = Game_Actor.prototype.equips;
                console.log('[logic-fast] zero-alloc Game_Actor.equips memo on (yep=' + equipsIsYepCore + ')');
            }
            function accTraitsPi(obj, code, id, acc) {
                if (!obj) return acc;
                var tr = obj.traits;
                for (var k = 0, m = tr.length; k < m; k++) {
                    var t = tr[k];
                    if (t.code === code && t.dataId === id) acc *= t.value;
                }
                return acc;
            }
            function accTraitsSum(obj, code, id, acc) {
                if (!obj) return acc;
                var tr = obj.traits;
                for (var k = 0, m = tr.length; k < m; k++) {
                    var t = tr[k];
                    if (t.code === code && t.dataId === id) acc += t.value;
                }
                return acc;
            }
            function accTraitsSumAll(obj, code, acc) {
                if (!obj) return acc;
                var tr = obj.traits;
                for (var k = 0, m = tr.length; k < m; k++) {
                    var t = tr[k];
                    if (t.code === code) acc += t.value;
                }
                return acc;
            }
            function accTraitsSet(obj, code, out) {
                if (!obj) return;
                var tr = obj.traits;
                for (var k = 0, m = tr.length; k < m; k++) {
                    var t = tr[k];
                    if (t.code === code) out.push(t.dataId);
                }
            }
            var trSetSrc = srcLet(bbP.traitsSet);
            var traitsSetOn = false;
            if (trSetSrc === 'function(code){returnthis.traits(code).reduce(function(r,trait){returnr.concat(trait.dataId);},[]);}' ||
                trSetSrc === 'function(code){returnthis.traits(code).reduce((r,trait)=>r.concat(trait.dataId),[]);}') {
                var origTraitsSet = bbP.traitsSet;
                var accStatesTraitsSet = function(battler, code, out) {
                    var st = battler._states, i, n;
                    if (!statesIsAps) {
                        for (i = 0, n = st.length; i < n; i++) accTraitsSet($dataStates[st[i]], code, out);
                        return;
                    }
                    // Under YEP_AutoPassiveStates, states() merges passive states and
                    // sorts by priority descending. Keep the zero-alloc walk when at
                    // most one state carries this trait code; if 2+ states match,
                    // delegate to this.states() to preserve exact sorted order.
                    var matchedStates = 0, before;
                    for (i = 0, n = st.length; i < n; i++) {
                        before = out.length;
                        accTraitsSet($dataStates[st[i]], code, out);
                        if (out.length > before) matchedStates++;
                    }
                    var raw = battler._passiveStatesRaw !== undefined ? battler._passiveStatesRaw : battler.passiveStatesRaw();
                    for (i = 0, n = raw.length; i < n; i++) {
                        before = out.length;
                        accTraitsSet($dataStates[raw[i]], code, out);
                        if (out.length > before) matchedStates++;
                    }
                    if (matchedStates > 1) {
                        out.length = 0;
                        var sorted = battler.states();
                        for (i = 0, n = sorted.length; i < n; i++) accTraitsSet(sorted[i], code, out);
                    }
                };
                bbP.traitsSet = function(code) {
                    if (this.allTraits !== stockAllTr || this.traits !== stockTr) return origTraitsSet.call(this, code);
                    var out = [], i, n;
                    if (actorDirectOk && this.traitObjects === stActTo && this.states === stStatesFn &&
                        (!statesIsAps || this.passiveStates === stPassiveStatesFn) &&
                        this.equips === stEquipsFn && this.actor === stActorFn && this.currentClass === stClassFn) {
                        accStatesTraitsSet(this, code, out);
                        accTraitsSet($dataActors[this._actorId], code, out);
                        accTraitsSet($dataClasses[this._classId], code, out);
                        var eq = equipsIsYepCore ? ensureYepEquips(this) : this._equips;
                        for (i = 0, n = eq.length; i < n; i++) if (eq[i]) accTraitsSet(eq[i].object(), code, out);
                        return out;
                    }
                    if (enemyDirectOk && this.traitObjects === stEnTo && this.states === stStatesFn &&
                        (!statesIsAps || this.passiveStates === stPassiveStatesFn) && this.enemy === stEnemyFn) {
                        accStatesTraitsSet(this, code, out);
                        accTraitsSet($dataEnemies[this._enemyId], code, out);
                        return out;
                    }
                    var objs = this.traitObjects();
                    for (i = 0, n = objs.length; i < n; i++) accTraitsSet(objs[i], code, out);
                    return out;
                };
                traitsSetOn = true;
            }
            if (trPiSrc === 'function(code,id){returnthis.traitsWithId(code,id).reduce(function(r,trait){returnr*trait.value;},1);}' ||
                trPiSrc === 'function(code,id){returnthis.traitsWithId(code,id).reduce((r,trait)=>r*trait.value,1);}') {
                var origTraitsPi = bbP.traitsPi;
                bbP.traitsPi = function(code, id) {
                    if (this.allTraits !== stockAllTr || this.traitsWithId !== stockTrId) return origTraitsPi.call(this, code, id);
                    var r = 1, i, n, raw;
                    if (actorDirectOk && this.traitObjects === stActTo && this.states === stStatesFn &&
                        (!statesIsAps || this.passiveStates === stPassiveStatesFn) &&
                        this.equips === stEquipsFn && this.actor === stActorFn && this.currentClass === stClassFn) {
                        var st = this._states;
                        for (i = 0, n = st.length; i < n; i++) r = accTraitsPi($dataStates[st[i]], code, id, r);
                        if (statesIsAps) {
                            raw = this._passiveStatesRaw !== undefined ? this._passiveStatesRaw : this.passiveStatesRaw();
                            for (i = 0, n = raw.length; i < n; i++) r = accTraitsPi($dataStates[raw[i]], code, id, r);
                        }
                        r = accTraitsPi($dataActors[this._actorId], code, id, r);
                        r = accTraitsPi($dataClasses[this._classId], code, id, r);
                        var eq = equipsIsYepCore ? ensureYepEquips(this) : this._equips;
                        for (i = 0, n = eq.length; i < n; i++) if (eq[i]) r = accTraitsPi(eq[i].object(), code, id, r);
                        return r;
                    }
                    if (enemyDirectOk && this.traitObjects === stEnTo && this.states === stStatesFn &&
                        (!statesIsAps || this.passiveStates === stPassiveStatesFn) && this.enemy === stEnemyFn) {
                        var est = this._states;
                        for (i = 0, n = est.length; i < n; i++) r = accTraitsPi($dataStates[est[i]], code, id, r);
                        if (statesIsAps) {
                            raw = this._passiveStatesRaw !== undefined ? this._passiveStatesRaw : this.passiveStatesRaw();
                            for (i = 0, n = raw.length; i < n; i++) r = accTraitsPi($dataStates[raw[i]], code, id, r);
                        }
                        return accTraitsPi($dataEnemies[this._enemyId], code, id, r);
                    }
                    var objs = this.traitObjects();
                    for (i = 0, n = objs.length; i < n; i++) r = accTraitsPi(objs[i], code, id, r);
                    return r;
                };
            }
            if (trSumSrc === 'function(code,id){returnthis.traitsWithId(code,id).reduce(function(r,trait){returnr+trait.value;},0);}' ||
                trSumSrc === 'function(code,id){returnthis.traitsWithId(code,id).reduce((r,trait)=>r+trait.value,0);}') {
                var origTraitsSum = bbP.traitsSum;
                bbP.traitsSum = function(code, id) {
                    if (this.allTraits !== stockAllTr || this.traitsWithId !== stockTrId) return origTraitsSum.call(this, code, id);
                    var r = 0, i, n, raw;
                    if (actorDirectOk && this.traitObjects === stActTo && this.states === stStatesFn &&
                        (!statesIsAps || this.passiveStates === stPassiveStatesFn) &&
                        this.equips === stEquipsFn && this.actor === stActorFn && this.currentClass === stClassFn) {
                        var st = this._states;
                        for (i = 0, n = st.length; i < n; i++) r = accTraitsSum($dataStates[st[i]], code, id, r);
                        if (statesIsAps) {
                            raw = this._passiveStatesRaw !== undefined ? this._passiveStatesRaw : this.passiveStatesRaw();
                            for (i = 0, n = raw.length; i < n; i++) r = accTraitsSum($dataStates[raw[i]], code, id, r);
                        }
                        r = accTraitsSum($dataActors[this._actorId], code, id, r);
                        r = accTraitsSum($dataClasses[this._classId], code, id, r);
                        var eq = equipsIsYepCore ? ensureYepEquips(this) : this._equips;
                        for (i = 0, n = eq.length; i < n; i++) if (eq[i]) r = accTraitsSum(eq[i].object(), code, id, r);
                        return r;
                    }
                    if (enemyDirectOk && this.traitObjects === stEnTo && this.states === stStatesFn &&
                        (!statesIsAps || this.passiveStates === stPassiveStatesFn) && this.enemy === stEnemyFn) {
                        var est = this._states;
                        for (i = 0, n = est.length; i < n; i++) r = accTraitsSum($dataStates[est[i]], code, id, r);
                        if (statesIsAps) {
                            raw = this._passiveStatesRaw !== undefined ? this._passiveStatesRaw : this.passiveStatesRaw();
                            for (i = 0, n = raw.length; i < n; i++) r = accTraitsSum($dataStates[raw[i]], code, id, r);
                        }
                        return accTraitsSum($dataEnemies[this._enemyId], code, id, r);
                    }
                    var objs = this.traitObjects();
                    for (i = 0, n = objs.length; i < n; i++) r = accTraitsSum(objs[i], code, id, r);
                    return r;
                };
            }
            if (trSumAllSrc === 'function(code){returnthis.traits(code).reduce(function(r,trait){returnr+trait.value;},0);}' ||
                trSumAllSrc === 'function(code){returnthis.traits(code).reduce((r,trait)=>r+trait.value,0);}') {
                var origTraitsSumAll = bbP.traitsSumAll;
                bbP.traitsSumAll = function(code) {
                    if (this.allTraits !== stockAllTr || this.traits !== stockTr) return origTraitsSumAll.call(this, code);
                    var r = 0, i, n, raw;
                    if (actorDirectOk && this.traitObjects === stActTo && this.states === stStatesFn &&
                        (!statesIsAps || this.passiveStates === stPassiveStatesFn) &&
                        this.equips === stEquipsFn && this.actor === stActorFn && this.currentClass === stClassFn) {
                        var st = this._states;
                        for (i = 0, n = st.length; i < n; i++) r = accTraitsSumAll($dataStates[st[i]], code, r);
                        if (statesIsAps) {
                            raw = this._passiveStatesRaw !== undefined ? this._passiveStatesRaw : this.passiveStatesRaw();
                            for (i = 0, n = raw.length; i < n; i++) r = accTraitsSumAll($dataStates[raw[i]], code, r);
                        }
                        r = accTraitsSumAll($dataActors[this._actorId], code, r);
                        r = accTraitsSumAll($dataClasses[this._classId], code, r);
                        var eq = equipsIsYepCore ? ensureYepEquips(this) : this._equips;
                        for (i = 0, n = eq.length; i < n; i++) if (eq[i]) r = accTraitsSumAll(eq[i].object(), code, r);
                        return r;
                    }
                    if (enemyDirectOk && this.traitObjects === stEnTo && this.states === stStatesFn &&
                        (!statesIsAps || this.passiveStates === stPassiveStatesFn) && this.enemy === stEnemyFn) {
                        var est = this._states;
                        for (i = 0, n = est.length; i < n; i++) r = accTraitsSumAll($dataStates[est[i]], code, r);
                        if (statesIsAps) {
                            raw = this._passiveStatesRaw !== undefined ? this._passiveStatesRaw : this.passiveStatesRaw();
                            for (i = 0, n = raw.length; i < n; i++) r = accTraitsSumAll($dataStates[raw[i]], code, r);
                        }
                        return accTraitsSumAll($dataEnemies[this._enemyId], code, r);
                    }
                    var objs = this.traitObjects();
                    for (i = 0, n = objs.length; i < n; i++) r = accTraitsSumAll(objs[i], code, r);
                    return r;
                };
            }
            console.log('[logic-fast] zero-alloc Game_BattlerBase traitsPi/Sum on (actor=' + actorDirectOk + ' enemy=' + enemyDirectOk +
                (statesIsAps ? ' aps=true' : '') + (equipsIsYepCore ? ' yepEquip=true' : '') +
                (traitsSetOn ? ' set=true' : '') + ')');

            // Zero-alloc YEP_AutoPassiveStates passiveStatesRaw (avoids 100+
            // empty [] and concat/filter allocations per actor refresh).
            if (statesIsAps && typeof Yanfly === 'object' && Yanfly && Yanfly.Util &&
                srcLet(Yanfly.Util.onlyUnique) === 'function(value,index,self){returnself.indexOf(value)===index;}' &&
                srcLet(bbP.passiveStatesRaw) === 'function(){vararray=[];returnarray.filter(Yanfly.Util.onlyUnique);}' &&
                srcLet(bbP.getPassiveStateData) === 'function(obj){if(!obj)return[];if(!obj.passiveStates)return[];vararray=[];for(vari=0;i<obj.passiveStates.length;++i){varstateId=obj.passiveStates[i];if(!this.meetPassiveStateCondition(stateId))continue;array.push(stateId);}varadded=this.addEquipBattleTestSkillPassives(obj);if(added.length>0){for(vari=0;i<added.length;++i){varstateId=added[i];if(!this.meetPassiveStateCondition(stateId))continue;array.push(stateId);}}returnarray;}' &&
                srcLet(bbP.addEquipBattleTestSkillPassives) === 'function(obj){if(!Imported.YEP_EquipBattleSkills)return[];if(!DataManager.isBattleTest())return[];if(!DataManager.isSkill(obj))return[];returnobj.equipStates;}') {
                var stGetPsd = bbP.getPassiveStateData;
                var stAddBt = bbP.addEquipBattleTestSkillPassives;
                var stBbPsr = bbP.passiveStatesRaw;
                var pushPassiveObj = function(battler, obj, out) {
                    if (!obj) return;
                    var ps = obj.passiveStates;
                    if (!ps || ps.length === 0) return;
                    for (var k = 0, m = ps.length; k < m; k++) {
                        var sid = ps[k];
                        if (!battler.meetPassiveStateCondition(sid)) continue;
                        if (out.indexOf(sid) === -1) out.push(sid);
                    }
                };
                var apsActorOn = false, apsEnemyOn = false;
                if (typeof Game_Actor === 'function' && Game_Actor.prototype &&
                    srcLet(Game_Actor.prototype.passiveStatesRaw) === 'function(){if(this._passiveStatesRaw!==undefined)returnthis._passiveStatesRaw;vararray=Game_BattlerBase.prototype.passiveStatesRaw.call(this);array=array.concat(this.getPassiveStateData(this.actor()));array=array.concat(this.getPassiveStateData(this.currentClass()));for(vari=0;i<this.equips().length;++i){varequip=this.equips()[i];array=array.concat(this.getPassiveStateData(equip));}for(vari=0;i<this._skills.length;++i){varskill=$dataSkills[this._skills[i]];array=array.concat(this.getPassiveStateData(skill));}this._passiveStatesRaw=array.filter(Yanfly.Util.onlyUnique)returnthis._passiveStatesRaw;}') {
                    var origActorPsr = Game_Actor.prototype.passiveStatesRaw;
                    Game_Actor.prototype.passiveStatesRaw = function() {
                        if (this._passiveStatesRaw !== undefined) return this._passiveStatesRaw;
                        if (this.getPassiveStateData !== stGetPsd || this.addEquipBattleTestSkillPassives !== stAddBt ||
                            Game_BattlerBase.prototype.passiveStatesRaw !== stBbPsr ||
                            this.actor !== stActorFn || this.currentClass !== stClassFn || this.equips !== stEquipsFn ||
                            (typeof DataManager !== 'undefined' && typeof DataManager.isBattleTest === 'function' && DataManager.isBattleTest())) {
                            return origActorPsr.call(this);
                        }
                        var out = [];
                        pushPassiveObj(this, $dataActors[this._actorId], out);
                        pushPassiveObj(this, $dataClasses[this._classId], out);
                        var eq = equipsIsYepCore ? ensureYepEquips(this) : this._equips;
                        if (eq) {
                            for (var i = 0, n = eq.length; i < n; i++) {
                                if (eq[i]) pushPassiveObj(this, eq[i].object(), out);
                            }
                        }
                        var sk = this._skills;
                        if (sk) {
                            for (var j = 0, m = sk.length; j < m; j++) {
                                pushPassiveObj(this, $dataSkills[sk[j]], out);
                            }
                        }
                        this._passiveStatesRaw = out;
                        return out;
                    };
                    apsActorOn = true;
                }
                if (typeof Game_Enemy === 'function' && Game_Enemy.prototype &&
                    srcLet(Game_Enemy.prototype.passiveStatesRaw) === 'function(){if(this._passiveStatesRaw!==undefined)returnthis._passiveStatesRaw;vararray=Game_BattlerBase.prototype.passiveStatesRaw.call(this);array=array.concat(this.getPassiveStateData(this.enemy()));for(vari=0;i<this.skills().length;++i){varskill=this.skills()[i];array=array.concat(this.getPassiveStateData(skill));}this._passiveStatesRaw=array.filter(Yanfly.Util.onlyUnique)returnthis._passiveStatesRaw;}') {
                    var origEnemyPsr = Game_Enemy.prototype.passiveStatesRaw;
                    Game_Enemy.prototype.passiveStatesRaw = function() {
                        if (this._passiveStatesRaw !== undefined) return this._passiveStatesRaw;
                        if (this.getPassiveStateData !== stGetPsd || this.addEquipBattleTestSkillPassives !== stAddBt ||
                            Game_BattlerBase.prototype.passiveStatesRaw !== stBbPsr ||
                            this.enemy !== stEnemyFn ||
                            (typeof DataManager !== 'undefined' && typeof DataManager.isBattleTest === 'function' && DataManager.isBattleTest())) {
                            return origEnemyPsr.call(this);
                        }
                        var out = [];
                        pushPassiveObj(this, $dataEnemies[this._enemyId], out);
                        var skills = this.skills();
                        for (var i = 0, n = skills.length; i < n; i++) {
                            pushPassiveObj(this, skills[i], out);
                        }
                        this._passiveStatesRaw = out;
                        return out;
                    };
                    apsEnemyOn = true;
                }
                if (apsActorOn || apsEnemyOn) {
                    console.log('[logic-fast] zero-alloc YEP_AutoPassiveStates passiveStatesRaw on (actor=' + apsActorOn + ' enemy=' + apsEnemyOn + ')');
                }
            }

            // Zero-alloc YEP_BaseParamControl state loops on Game_Battler:
            // stock plugin calls this.states() on every loop iteration (O(N^2)
            // array allocations and sorts per param() query under YEP_APS).
            if (typeof Game_Battler === 'function' && Game_Battler.prototype && (statesIsStock || statesIsAps)) {
                var gbP = Game_Battler.prototype;
                var bpcStateCount = 0;
                var bpcPlusSrc = 'function(paramId){varvalue=Game_BattlerBase.prototype.paramPlus.call(this,paramId);varlength=this.states().length;for(vari=0;i<length;++i){varobj=this.states()[i];if(obj&&obj.plusParams)value+=obj.plusParams[paramId];}returnvalue;}';
                var bpcRateSrc = 'function(paramId){varrate=Game_BattlerBase.prototype.paramRate.call(this,paramId);varlength=this.states().length;for(vari=0;i<length;++i){varobj=this.states()[i];if(obj&&obj.rateParams)rate*=obj.rateParams[paramId];}returnrate;}';
                var bpcFlatSrc = 'function(paramId){varvalue=0;varlength=this.states().length;for(vari=0;i<length;++i){varobj=this.states()[i];if(obj&&obj.flatParams)value+=obj.flatParams[paramId];}returnvalue;}';
                var bpcMaxSrc = 'function(paramId){varvalue=Game_BattlerBase.prototype.customParamMax.call(this,paramId);varlength=this.states().length;for(vari=0;i<length;++i){varobj=this.states()[i];if(obj&&obj.maxParams&&obj.maxParams[paramId]){value=Math.max(value,obj.maxParams[paramId]);}}returnvalue;}';
                var bpcMinSrc = 'function(paramId){varvalue=Game_BattlerBase.prototype.customParamMin.call(this,paramId);varlength=this.states().length;for(vari=0;i<length;++i){varobj=this.states()[i];if(obj&&obj.minParams&&obj.minParams[paramId]){value=Math.max(value,obj.minParams[paramId]);}}returnvalue;}';
                var directStatesOk = function(b) {
                    return b.states === stStatesFn && (!statesIsAps || b.passiveStates === stPassiveStatesFn);
                };
                // PLUS, RATE, FLAT add or multiply; MAX and MIN keep the largest (the
                // plugin uses Math.max for both).
                var BPC_PLUS = 0, BPC_RATE = 1, BPC_FLAT = 2, BPC_MAX = 3, BPC_MIN = 4;
                var bpcValue = function(state, kind, paramId) {
                    var p = !state ? null :
                        kind === BPC_PLUS ? state.plusParams :
                        kind === BPC_RATE ? state.rateParams :
                        kind === BPC_FLAT ? state.flatParams :
                        kind === BPC_MAX ? state.maxParams : state.minParams;
                    return p ? p[paramId] : kind === BPC_RATE ? 1 : 0;
                };
                var bpcStates = function(battler, kind, paramId, value) {
                    var start = value, i, n, v, hits = 0;
                    if (directStatesOk(battler)) {
                        var ids = battler._states;
                        for (var pass = 0; pass < 2; pass++) {
                            for (i = 0, n = ids.length; i < n; ++i) {
                                v = bpcValue($dataStates[ids[i]], kind, paramId);
                                if (kind >= BPC_MAX) { if (v) value = Math.max(value, v); }
                                else if (kind === BPC_RATE) { if (v !== 1) { value *= v; hits++; } }
                                else if (v !== 0) { value += v; hits++; }
                            }
                            if (!statesIsAps) return value;   // states() keeps the order of _states
                            if (pass === 0) ids = battler._passiveStatesRaw !== undefined ? battler._passiveStatesRaw : battler.passiveStatesRaw();
                        }
                        // YEP_AutoPassiveStates sorts states() by priority, and the last
                        // digits of a sum or product of fractions follow the order.
                        if (hits < 2) return value;
                        value = start;
                    }
                    var states = battler.states();
                    for (i = 0, n = states.length; i < n; ++i) {
                        v = bpcValue(states[i], kind, paramId);
                        if (kind >= BPC_MAX) { if (v) value = Math.max(value, v); }
                        else if (kind === BPC_RATE) value *= v;
                        else value += v;
                    }
                    return value;
                };
                if (srcLet(gbP.paramPlus) === bpcPlusSrc) {
                    gbP.paramPlus = function(paramId) {
                        return bpcStates(this, BPC_PLUS, paramId, Game_BattlerBase.prototype.paramPlus.call(this, paramId));
                    };
                    bpcStateCount++;
                }
                if (srcLet(gbP.paramRate) === bpcRateSrc) {
                    gbP.paramRate = function(paramId) {
                        return bpcStates(this, BPC_RATE, paramId, Game_BattlerBase.prototype.paramRate.call(this, paramId));
                    };
                    bpcStateCount++;
                }
                if (srcLet(gbP.paramFlat) === bpcFlatSrc) {
                    gbP.paramFlat = function(paramId) { return bpcStates(this, BPC_FLAT, paramId, 0); };
                    bpcStateCount++;
                }
                if (srcLet(gbP.customParamMax) === bpcMaxSrc) {
                    gbP.customParamMax = function(paramId) {
                        return bpcStates(this, BPC_MAX, paramId, Game_BattlerBase.prototype.customParamMax.call(this, paramId));
                    };
                    bpcStateCount++;
                }
                if (srcLet(gbP.customParamMin) === bpcMinSrc) {
                    gbP.customParamMin = function(paramId) {
                        return bpcStates(this, BPC_MIN, paramId, Game_BattlerBase.prototype.customParamMin.call(this, paramId));
                    };
                    bpcStateCount++;
                }
                if (bpcStateCount > 0) {
                    console.log('[logic-fast] zero-alloc YEP_BaseParamControl state loops on (' + bpcStateCount + ')');
                }
            }
        }
    }

    // --- Zero-closure MV & MZ scene/window/sprite child update loops ---
    // Stock MV uses children.forEach(function(child){...}) (allocating a new
    // closure on every window/sprite every frame); stock MZ uses for..of
    // (allocating an iterator). Plain index loops are allocation-free.
    var loopFastCount = 0;
    // A childless sprite whose update is the plain loop below has nothing to
    // do, so the loops do not call it.
    var plainLeafUpd = null;
    if (typeof Sprite === 'function' && Sprite.prototype) {
        var spUpdSrc = srcLet(Sprite.prototype.update);
        var stockSp1 = 'function(){this.children.forEach(function(child){if(child.update){child.update();}});}';
        var stockSp2 = 'function(){for(varchildofthis.children){if(child.update){child.update();}}}';
        if (spUpdSrc === stockSp1 || spUpdSrc === stockSp2 ||
            spUpdSrc === 'function(){varlength=this.children.length;for(vari=0;i<length;++i){varchild=this.children[i];if(!child){continue;}if(child&&child.update)child.update();};}') {
            var plainFastUpd = Sprite.prototype.update = function() {
                var ch = this.children, n = ch.length;
                if (n === 0) return;
                for (var i = 0; i < n; i++) {
                    var c = ch[i];
                    if (!c) continue;
                    var u = c.update;
                    if (u && (u !== plainLeafUpd || c.children.length)) c.update();
                }
            };
            if (!window.__hrpgNoBattleFast) plainLeafUpd = plainFastUpd;
            window.__hrpgSpriteUpdateLeafNoop = function() { return Sprite.prototype.update === plainFastUpd; };
            window.__hrpgLeafNoopInfo = { upd: plainFastUpd, ol: false };
            loopFastCount++;
        } else if (typeof Olivia === 'object' && Olivia && Olivia.HorrorEffects &&
                   typeof Olivia.HorrorEffects.___Sprite_update___ === 'function' &&
                   spUpdSrc === 'function(){this.synchronizeHorrorFiltersWithSource();Olivia.HorrorEffects.___Sprite_update___.call(this);this.updateHorrorEffects();}') {
            var olBaseSrc = srcLet(Olivia.HorrorEffects.___Sprite_update___);
            var gtpSp = 'function(){varlength=this.children.length;for(vari=0;i<length;++i){varchild=this.children[i];if(!child){continue;}if(child&&child.update)child.update();};}';
            // GTP_OmoriFixes (OMORI) sets the inner loop to for..of with !!child.update.
            var gtpOfSp = 'function(){for(varchildofthis.children){if(!!child.update){child.update();}}}';
            if (olBaseSrc === stockSp1 || olBaseSrc === stockSp2 || olBaseSrc === gtpSp || olBaseSrc === gtpOfSp) {
                var fastSpLoop = function() {
                    var ch = this.children, n = ch.length;
                    if (n === 0) return;
                    for (var i = 0; i < n; i++) {
                        var c = ch[i];
                        if (!c) continue;
                        var u = c.update;
                        if (u && (u !== plainLeafUpd || c.children.length)) c.update();
                    }
                };
                Olivia.HorrorEffects.___Sprite_update___ = fastSpLoop;
                var origOlSpUpd = Sprite.prototype.update;
                var olSyncFn = Sprite.prototype.synchronizeHorrorFiltersWithSource;
                var olUpdFxFn = Sprite.prototype.updateHorrorEffects;
                // Olivia gives every character sprite its character as the
                // filter source. With Olivia's own sync (checked) and no
                // filter on either side, the sync does nothing.
                var olSyncKnown = (function(str) {
                    var h = 0x811c9dc5;
                    for (var i = 0; i < str.length; i++) { h ^= str.charCodeAt(i); h = Math.imul(h, 16777619) >>> 0; }
                    return h.toString(16);
                })(srcLet(olSyncFn)) === '831ec7fe';
                var olNoHorror = function(sp) {
                    var fx = sp._horrorFilters;
                    if (fx && (fx.noiseFilter || fx.glitchFilter || fx.tvFilter)) return false;
                    if (sp.synchronizeHorrorFiltersWithSource !== olSyncFn || sp.updateHorrorEffects !== olUpdFxFn) return false;
                    var src = sp._horrorFiltersSource;
                    if (!src) return true;
                    if (!olSyncKnown || src !== sp._character) return false;
                    var sf = src._horrorFilters;
                    return !sf || (!sf.noiseFilter && !sf.glitchFilter && !sf.tvFilter);
                };
                var olFastUpd = Sprite.prototype.update = function() {
                    if (olNoHorror(this)) {
                        var ch = this.children, n = ch.length;
                        if (n === 0) return;
                        for (var i = 0; i < n; i++) {
                            var c = ch[i];
                            if (!c) continue;
                            var u = c.update;
                            if (u && (u !== plainLeafUpd || c.children.length)) c.update();
                        }
                        return;
                    }
                    return origOlSpUpd.call(this);
                };
                // For a childless sprite with no horror source or filter this
                // update does nothing (idle tilemap sprites are skipped).
                window.__hrpgSpriteUpdateLeafNoop = function(c) {
                    return Sprite.prototype.update === olFastUpd && c.children.length === 0 && olNoHorror(c);
                };
                window.__hrpgLeafNoopInfo = { upd: olFastUpd, ol: true, sync: olSyncFn, fx: olUpdFxFn, syncKnown: olSyncKnown };
                loopFastCount++;
            }
        }
    }
    if (typeof Window === 'function' && Window.prototype) {
        var winUpdSrc = srcLet(Window.prototype.update);
        // Some games count with the length of the frame instead of whole frames.
        var winUpdDelta = !window.__hrpgNoBattleFast && winUpdSrc === 'function(){if(this.active){this._animationCount+=60*SceneManager._deltaTime;}this.children.forEach(function(child){if(child.update){child.update();}});}';
        if (winUpdDelta || winUpdSrc === 'function(){if(this.active){this._animationCount++;}this.children.forEach(function(child){if(child.update){child.update();}});}' ||
            winUpdSrc === 'function(){if(this.active){this._animationCount++;}for(varchildofthis.children){if(child.update){child.update();}}}') {
            Window.prototype.update = function() {
                if (this.active) this._animationCount += winUpdDelta ? 60 * SceneManager._deltaTime : 1;
                var ch = this.children, n = ch.length;
                for (var i = 0; i < n; i++) {
                    var c = ch[i];
                    if (!c) continue;
                    var u = c.update;
                    if (u && (u !== plainLeafUpd || c.children.length)) c.update();
                }
            };
            // Olivia's window decorations can have an empty filter object.
            // A childless sprite with no source or active filter does no work.
            if (origOlSpUpd) {
                var leafUpdate = Sprite.prototype.update;
                Window.prototype.update = function() {
                    if (this.active) this._animationCount += winUpdDelta ? 60 * SceneManager._deltaTime : 1;
                    var ch = this.children, n = ch.length;
                    for (var i = 0; i < n; i++) {
                        var c = ch[i];
                        if (!c || !c.update) continue;
                        if (c.update === leafUpdate && !c.children.length && !c._horrorFiltersSource) {
                            var fx = c._horrorFilters;
                            if ((!fx || (!fx.noiseFilter && !fx.glitchFilter && !fx.tvFilter)) &&
                                c.synchronizeHorrorFiltersWithSource === olSyncFn && c.updateHorrorEffects === olUpdFxFn) continue;
                        }
                        c.update();
                    }
                };
            }
            loopFastCount++;
        }
    }
    if (typeof WindowLayer === 'function' && WindowLayer.prototype) {
        var wlUpdSrc = srcLet(WindowLayer.prototype.update);
        if (wlUpdSrc === 'function(){this.children.forEach(function(child){if(child.update){child.update();}});}' ||
            wlUpdSrc === 'function(){for(varchildofthis.children){if(child.update){child.update();}}}') {
            WindowLayer.prototype.update = function() {
                var ch = this.children, n = ch.length;
                for (var i = 0; i < n; i++) {
                    var c = ch[i];
                    if (!c) continue;
                    var u = c.update;
                    if (u && (u !== plainLeafUpd || c.children.length)) c.update();
                }
            };
            loopFastCount++;
        }
    }
    if (typeof Scene_Base === 'function' && Scene_Base.prototype) {
        var sbUpdSrc = srcLet(Scene_Base.prototype.updateChildren);
        if (sbUpdSrc === 'function(){this.children.forEach(function(child){if(child.update){child.update();}});}' ||
            sbUpdSrc === 'function(){for(varchildofthis.children){if(child.update){child.update();}}}') {
            Scene_Base.prototype.updateChildren = function() {
                var ch = this.children, n = ch.length;
                for (var i = 0; i < n; i++) {
                    var c = ch[i];
                    if (!c) continue;
                    var u = c.update;
                    if (u && (u !== plainLeafUpd || c.children.length)) c.update();
                }
            };
            loopFastCount++;
        }
    }
    if (typeof Window_Base === 'function' && Window_Base.prototype &&
        typeof Window === 'function' && Window.prototype) {
        var wbUpdSrc = srcLet(Window_Base.prototype.update);
        var isStockWb = wbUpdSrc === 'function(){Window.prototype.update.call(this);this.updateTone();this.updateOpen();this.updateClose();this.updateBackgroundDimmer();}';
        var isPsgWb = wbUpdSrc === 'function(){windowBaseUpdate.call(this);if(this._gauges)for(varbarinthis._gauges)this._gauges[bar].update();}';
        if (isStockWb || isPsgWb) {
            var stockWbTone = Window_Base.prototype.updateTone;
            var stockWbOpen = Window_Base.prototype.updateOpen;
            var stockWbClose = Window_Base.prototype.updateClose;
            var stockWbDim = Window_Base.prototype.updateBackgroundDimmer;
            var stockWinUpdFn = Window.prototype.update;
            var origWbUpd = Window_Base.prototype.update;
            // An open window that is neither opening, closing nor changing its
            // tone only needs the window update itself; the other four methods
            // do nothing then.
            var winP = Window.prototype, stockSetTone = winP.setTone;
            var stockGetTone = typeof Game_System === 'function' && Game_System.prototype.windowTone;
            var restNoop = isStockWb && !window.__hrpgNoBattleFast && !window.__hrpgNoWindowRest &&
                srcLet(stockWbTone) === 'function(){vartone=$gameSystem.windowTone();this.setTone(tone[0],tone[1],tone[2]);}' &&
                srcLet(stockGetTone) === 'function(){returnthis._windowTone||$dataSystem.windowTone;}' &&
                srcLet(stockSetTone) === 'function(r,g,b){vartone=this._colorTone;if(r!==tone[0]||g!==tone[1]||b!==tone[2]){this._colorTone=[r,g,b];this._refreshBack();}}' &&
                (srcLet(stockWbOpen) === 'function(){if(this._opening){this.openness+=32;if(this.isOpen()){this._opening=false;}}}' ||
                 srcLet(stockWbOpen) === 'function(){if(this._opening){vardelta=32*60*SceneManager._deltaTime;this.openness+=delta;if(this.isOpen()){this._opening=false;}}}') &&
                (srcLet(stockWbClose) === 'function(){if(this._closing){this.openness-=32;if(this.isClosed()){this._closing=false;}}}' ||
                 srcLet(stockWbClose) === 'function(){if(this._closing){vardelta=32*60*SceneManager._deltaTime;this.openness-=delta;if(this.isClosed()){this._closing=false;}}}') &&
                srcLet(stockWbDim) === 'function(){if(this._dimmerSprite){this._dimmerSprite.opacity=this.openness;}}';
            if (restNoop) console.log('[logic-fast] windows at rest skip tone and opening steps on');
            Window_Base.prototype.update = function() {
                if (this._openness <= 0 && !this._opening && !this._closing &&
                    !this.active && !this._dimmerSprite &&
                    (!isPsgWb || !this._gauges) &&
                    this.updateTone === stockWbTone &&
                    this.updateOpen === stockWbOpen &&
                    this.updateClose === stockWbClose &&
                    this.updateBackgroundDimmer === stockWbDim) {
                    if (this._windowSpriteContainer && this.children.length === 6) return;
                    stockWinUpdFn.call(this);
                    return;
                }
                if (restNoop && this.updateTone === stockWbTone && this.updateOpen === stockWbOpen &&
                    this.updateClose === stockWbClose && this.updateBackgroundDimmer === stockWbDim &&
                    this.setTone === stockSetTone && $gameSystem.windowTone === stockGetTone) {
                    winP.update.call(this);
                    var tone = $gameSystem._windowTone || $dataSystem.windowTone, has = this._colorTone;
                    if (tone[0] !== has[0] || tone[1] !== has[1] || tone[2] !== has[2]) this.updateTone();
                    if (this._opening) this.updateOpen();
                    if (this._closing) this.updateClose();
                    if (this._dimmerSprite) this.updateBackgroundDimmer();
                    return;
                }
                return origWbUpd.call(this);
            };
            loopFastCount++;
        }
    }
    if (typeof Spriteset_Battle === 'function' && Spriteset_Battle.prototype) {
        var sbp = Spriteset_Battle.prototype;
        var bsSrc = srcLet(sbp.battlerSprites);
        var bsStock = bsSrc === 'function(){returnthis._enemySprites.concat(this._actorSprites);}';
        var bsBec = !bsStock && typeof Yanfly === 'object' && Yanfly && Yanfly.BEC &&
            typeof Yanfly.BEC.Spriteset_Battle_battlerSprites === 'function' &&
            srcLet(Yanfly.BEC.Spriteset_Battle_battlerSprites) === 'function(){returnthis._enemySprites.concat(this._actorSprites);}' &&
            bsSrc === 'function(){varsprites=Yanfly.BEC.Spriteset_Battle_battlerSprites.call(this);varlength=sprites.length;varresult=[];for(vari=0;i<length;++i){varsprite=sprites[i];if(!sprite)continue;if(!sprite._battler)continue;result.push(sprite);}returnresult;}';
        if (bsStock || bsBec) {
            var stockBsFn = sbp.battlerSprites;
            var effSrc = srcLet(sbp.isEffecting);
            if (effSrc === 'function(){returnthis.battlerSprites().some(function(sprite){returnsprite.isEffecting();});}' ||
                effSrc === 'function(){returnthis.battlerSprites().some(sprite=>sprite.isEffecting());}') {
                var origEff = sbp.isEffecting;
                sbp.isEffecting = function() {
                    if (this.battlerSprites !== stockBsFn) return origEff.call(this);
                    var a = this._enemySprites, i, n, sp;
                    for (i = 0, n = a.length; i < n; i++) {
                        sp = a[i];
                        if ((!bsBec || (sp && sp._battler)) && sp.isEffecting()) return true;
                    }
                    a = this._actorSprites;
                    for (i = 0, n = a.length; i < n; i++) {
                        sp = a[i];
                        if ((!bsBec || (sp && sp._battler)) && sp.isEffecting()) return true;
                    }
                    return false;
                };
                loopFastCount++;
            }
            var movSrc = srcLet(sbp.isAnyoneMoving);
            if (movSrc === 'function(){returnthis.battlerSprites().some(function(sprite){returnsprite.isMoving();});}' ||
                movSrc === 'function(){returnthis.battlerSprites().some(sprite=>sprite.isMoving());}') {
                var origMov = sbp.isAnyoneMoving;
                sbp.isAnyoneMoving = function() {
                    if (this.battlerSprites !== stockBsFn) return origMov.call(this);
                    var a = this._enemySprites, i, n, sp;
                    for (i = 0, n = a.length; i < n; i++) {
                        sp = a[i];
                        if ((!bsBec || (sp && sp._battler)) && sp.isMoving()) return true;
                    }
                    a = this._actorSprites;
                    for (i = 0, n = a.length; i < n; i++) {
                        sp = a[i];
                        if ((!bsBec || (sp && sp._battler)) && sp.isMoving()) return true;
                    }
                    return false;
                };
                loopFastCount++;
            }
        }
        // Zero-mutation fast path for YEP_BattleEngineCore / Olivia_OctoBattle
        // Spriteset_Battle.updateZCoordinates: avoid 4x removeChild/addChildAt
        // PIXI scene-graph mutations on _back1Sprite/_back2Sprite every frame
        // when battleback order and battler Z order are already valid.
        if (typeof sbp.updateZCoordinates === 'function') {
            var uzSrc = srcLet(sbp.updateZCoordinates);
            var isOliviaUz = typeof BattleManager !== 'undefined' &&
                typeof BattleManager.getSpritePriority === 'function' &&
                uzSrc === 'function(){if(Imported.YEP_ImprovedBattlebacks){this.updateBattlebackGroupRemove();}else{this._battleField.removeChild(this._back1Sprite);this._battleField.removeChild(this._back2Sprite);}if(BattleManager.getSpritePriority()!==0){this._battleField.children.sort(this.battleFieldDepthCompare);}if(Imported.YEP_ImprovedBattlebacks){this.updateBattlebackGroupAdd();}else{this._battleField.addChildAt(this._back2Sprite,0);this._battleField.addChildAt(this._back1Sprite,0);}}';
            var isBecImprovedUz = uzSrc === 'function(){if(Imported.YEP_ImprovedBattlebacks){this.updateBattlebackGroupRemove();}else{this._battleField.removeChild(this._back1Sprite);this._battleField.removeChild(this._back2Sprite);}this._battleField.children.sort(this.battleFieldDepthCompare);if(Imported.YEP_ImprovedBattlebacks){this.updateBattlebackGroupAdd();}else{this._battleField.addChildAt(this._back2Sprite,0);this._battleField.addChildAt(this._back1Sprite,0);}}';
            var isBecUz = uzSrc === 'function(){this._battleField.children.sort(this.battleFieldDepthCompare);this._battleField.removeChild(this._back1Sprite);this._battleField.removeChild(this._back2Sprite);this._battleField.addChildAt(this._back2Sprite,0);this._battleField.addChildAt(this._back1Sprite,0);}';
            if (isOliviaUz || isBecImprovedUz || isBecUz) {
                var origUz = sbp.updateZCoordinates;
                sbp.updateZCoordinates = function() {
                    var imp = window.Imported;
                    if ((isOliviaUz || isBecImprovedUz) && imp && imp.YEP_ImprovedBattlebacks) {
                        return origUz.call(this);
                    }
                    var bf = this._battleField;
                    var ch = bf && bf.children;
                    if (!ch || ch.length < 2 || ch[0] !== this._back1Sprite || ch[1] !== this._back2Sprite) {
                        return origUz.call(this);
                    }
                    if (isOliviaUz && BattleManager.getSpritePriority() === 0) return;
                    var cmp = this.battleFieldDepthCompare;
                    if (typeof cmp !== 'function') return origUz.call(this);
                    var sorted = true;
                    for (var i = 3, n = ch.length; i < n; i++) {
                        if (cmp(ch[i - 1], ch[i]) > 0) { sorted = false; break; }
                    }
                    if (sorted) return;
                    return origUz.call(this);
                };
                loopFastCount++;
            }
        }
        // Zero-alloc insertion sort for VE_BasicModule Spriteset_Battle.sortBattleSprites.
        if (typeof sbp.sortBattleSprites === 'function' && typeof sbp.compareBattleSprites === 'function') {
            var sbsSrc = srcLet(sbp.sortBattleSprites);
            var cbsSrc = srcLet(sbp.compareBattleSprites);
            if (sbsSrc === 'function(){if(this._sortChildrenFrame!==Graphics.frameCount){this._battleField.children.sort(this.compareBattleSprites.bind(this));this._sortChildrenFrame=Graphics.frameCount;}}' &&
                cbsSrc === 'function(a,b){if((a.z||0)!==(b.z||0)){return(a.z||0)-(b.z||0);}elseif((a.h||0)!==(b.h||0)){return(a.h||0)-(b.h||0);}elseif((a.y||0)!==(b.y||0)){return(a.y||0)-(b.y||0);}else{returna.spriteId-b.spriteId;}}') {
                var stockCbsFn = sbp.compareBattleSprites;
                sbp.sortBattleSprites = function() {
                    if (this._sortChildrenFrame === Graphics.frameCount) return;
                    this._sortChildrenFrame = Graphics.frameCount;
                    var ch = this._battleField && this._battleField.children;
                    if (!ch || ch.length <= 1) return;
                    if (this.compareBattleSprites !== stockCbsFn) {
                        ch.sort(this.compareBattleSprites.bind(this));
                        return;
                    }
                    for (var i = 1, n = ch.length; i < n; i++) {
                        var cur = ch[i], cz = cur.z || 0, cH = cur.h || 0, cy = cur.y || 0, cs = cur.spriteId;
                        var prev = ch[i - 1], pz = prev.z || 0, pH = prev.h || 0, py = prev.y || 0;
                        if (!(pz > cz || (pz === cz && (pH > cH || (pH === cH && (py > cy || (py === cy && prev.spriteId > cs))))))) continue;
                        var j = i - 1;
                        while (j >= 0) {
                            var p = ch[j], jz = p.z || 0, jH = p.h || 0, jy = p.y || 0;
                            if (!(jz > cz || (jz === cz && (jH > cH || (jH === cH && (jy > cy || (jy === cy && p.spriteId > cs))))))) break;
                            ch[j + 1] = p;
                            j--;
                        }
                        ch[j + 1] = cur;
                    }
                };
                loopFastCount++;
            }
        }
    }
    // Zero-alloc empty-map short-circuit for FilterController.js Scene_Battle.updateTKMfilters.
    if (typeof Scene_Battle === 'function' && Scene_Battle.prototype &&
        typeof Scene_Battle.prototype.updateTKMfilters === 'function') {
        var tkmSrc = srcLet(Scene_Battle.prototype.updateTKMfilters);
        if (tkmSrc.indexOf('$gameMap._filterConArr.forEach(') === 11) {
            var origTkmBattle = Scene_Battle.prototype.updateTKMfilters;
            Scene_Battle.prototype.updateTKMfilters = function() {
                if (!$gameMap || !$gameMap._filterConArr || $gameMap._filterConArr.size === 0) return;
                return origTkmBattle.call(this);
            };
            loopFastCount++;
        }
    }
    // YEP Battle Engine Core asks for two fresh battle member arrays per
    // actor, plus one to end the loop, even when no HUD redraw is due.
    // Only answer the all-clean case. Run the original loop from the start
    // for dirty actors so redraw callbacks can still change the party.
    if (typeof Window_BattleStatus === 'function' && typeof Game_Party === 'function' &&
        typeof Game_Actors === 'function' && typeof Game_Actor === 'function' &&
        typeof BattleManager !== 'undefined') {
        var statusWindow = Window_BattleStatus.prototype;
        var statusRequests = statusWindow.updateStatusRequests;
        var statusParty = Game_Party.prototype;
        var statusMembers = statusParty.battleMembers, statusAll = statusParty.allMembers;
        var statusLimit = statusParty.maxBattleMembers, statusActor = Game_Actors.prototype.actor;
        var statusAppeared = Game_Actor.prototype.isAppeared, statusHidden = Game_Actor.prototype.isHidden;
        var statusRequested = Game_Actor.prototype.isStatusRefreshRequested;
        if (srcLet(statusRequests) === 'function(){if(BattleManager._victoryPhase)return;for(vari=0;i<$gameParty.battleMembers().length;++i){varactor=$gameParty.battleMembers()[i];if(!actor)continue;if(actor.isStatusRefreshRequested())this.processStatusRefresh(i);}}' &&
            srcLet(statusMembers) === 'function(){returnthis.allMembers().slice(0,this.maxBattleMembers()).filter(function(actor){returnactor.isAppeared();});}' &&
            srcLet(statusAll) === 'function(){returnthis._actors.map(function(id){return$gameActors.actor(id);});}' &&
            srcLet(statusLimit) === 'function(){return4;}' &&
            srcLet(statusActor) === 'function(actorId){if($dataActors[actorId]){if(!this._data[actorId]){this._data[actorId]=newGame_Actor(actorId);}returnthis._data[actorId];}returnnull;}' &&
            srcLet(statusAppeared) === 'function(){return!this.isHidden();}' &&
            srcLet(statusHidden) === 'function(){returnthis._hidden;}' &&
            srcLet(statusRequested) === 'function(){returnthis._statusRefreshRequested;}') {
            function visibleStatusMembers(checkRefresh) {
                var party = $gameParty, ids = party._actors, actors = $gameActors;
                if (party.battleMembers !== statusMembers || party.allMembers !== statusAll ||
                    party.maxBattleMembers !== statusLimit || actors.actor !== statusActor ||
                    !Array.isArray(ids) || ids.constructor !== Array || ids.length > 4 ||
                    ids.map !== Array.prototype.map || !Array.isArray(actors._data))
                    return -1;
                var count = 0;
                for (var i = 0; i < ids.length; i++) {
                    var id = ids[i];
                    if (typeof id !== 'number') return -1;
                    var actor = actors._data[id];
                    if (!actor || !$dataActors[id] || actor.isAppeared !== statusAppeared ||
                        actor.isHidden !== statusHidden) return -1;
                    if (actor._hidden) continue;
                    if (checkRefresh && (actor.isStatusRefreshRequested !== statusRequested ||
                        actor._statusRefreshRequested)) return -1;
                    count++;
                }
                return count;
            }
            statusWindow.updateStatusRequests = function() {
                if (!BattleManager._victoryPhase && visibleStatusMembers(true) < 0)
                    return statusRequests.call(this);
            };
            // Arrow layout also asks for the party length every update.
            var statusSize = statusWindow.maxItems;
            if (srcLet(statusSize) === 'function(){return$gameParty.battleMembers().length;}') {
                statusWindow.maxItems = function() {
                    var n = visibleStatusMembers(false);
                    return n < 0 ? statusSize.call(this) : n;
                };
            }
            console.log('[logic-fast] YEP clean battle status check on');
        }
    }

    // MV Window_Selectable closed inactive fast path.
    if (typeof Window_Selectable === 'function' && Window_Selectable.prototype &&
        typeof Window_Base === 'function' && Window_Base.prototype) {
        var wselSrc = srcLet(Window_Selectable.prototype.update);
        var wselHead = 'function(){Window_Base.prototype.update.call(this);this.updateArrows();this.processCursorMove();this.processHandling();this.processWheel();this.processTouch();this._stayCount';
        var wselDelta = !window.__hrpgNoBattleFast && wselSrc === wselHead + '+=60*SceneManager._deltaTime;}';
        if (wselDelta || wselSrc === wselHead + '++;}') {
            var wselP = Window_Selectable.prototype;
            var stockMvSelArrows = wselP.updateArrows;
            var stockMvSelCursor = wselP.processCursorMove;
            var stockMvSelHandle = wselP.processHandling;
            var stockMvSelWheel = wselP.processWheel;
            var stockMvSelTouch = wselP.processTouch;
            var stockMvSelMovable = wselP.isCursorMovable;
            var stockMvSelOpenAct = wselP.isOpenAndActive;
            // In a window without the focus the stock input checks only end
            // a touch.
            var selKnown = [
                [stockMvSelCursor, 1931577140], [stockMvSelHandle, 231821058],
                [stockMvSelWheel, 3642490822], [stockMvSelTouch, 1204866799],
                [stockMvSelMovable, 1096097362], [stockMvSelOpenAct, 330576306]
            ].map(function(x) { return __hrpgSrcHash(srcLet(x[0])) === x[1]; });
            // YEP_BattleEngineCore asks for its input lock first.
            if (!selKnown[4] && !window.__hrpgNoWindowRest && window.Yanfly && Yanfly.BEC &&
                srcLet(stockMvSelMovable) === 'function(){if(this._inputLock)returnfalse;returnYanfly.BEC.Window_Selectable_isCursorMovable.call(this);}')
                selKnown[4] = __hrpgSrcHash(srcLet(Yanfly.BEC.Window_Selectable_isCursorMovable)) === 1096097362;
            // A plugin may have extended the touch check (scroll bars, touch
            // controls): that one is still called, the other three do nothing.
            var selOthersIdle = !window.__hrpgNoBattleFast && selKnown[0] && selKnown[1] && selKnown[2] && selKnown[4] && selKnown[5];
            var selTouchIdle = selOthersIdle && selKnown[3];
            if (window.__hrpgNoWindowRest && !selTouchIdle) selOthersIdle = false;
            Window_Selectable.prototype.update = function() {
                var stockOthers = this.processCursorMove === stockMvSelCursor &&
                    this.processHandling === stockMvSelHandle &&
                    this.processWheel === stockMvSelWheel;
                var stockTouch = this.processTouch === stockMvSelTouch, stockInput = stockOthers && stockTouch;
                var closed = stockInput && !this.active && this._openness <= 0 && !this._opening && !this._closing &&
                    !this._touching && this.updateArrows === stockMvSelArrows;
                Window_Base.prototype.update.call(this);
                if (!closed) {
                    this.updateArrows();
                    if (selOthersIdle && stockOthers && !this.active &&
                        this.isCursorMovable === stockMvSelMovable && this.isOpenAndActive === stockMvSelOpenAct) {
                        if (selTouchIdle && stockTouch) this._touching = false;
                        else this.processTouch();
                    } else {
                        this.processCursorMove();
                        this.processHandling();
                        this.processWheel();
                        this.processTouch();
                    }
                }
                this._stayCount += wselDelta ? 60 * SceneManager._deltaTime : 1;
            };
            if (selOthersIdle) console.log('[logic-fast] windows without focus skip input checks on');
            loopFastCount++;
        }
    }
    // Steady-state fast path for YEP_X_ActSeqPack2 Sprite_Battler.update:
    // skip redundant anchor/stateSprite/weapon/opacity recalculation on frames
    // where a battler is neither floating, jumping, nor changing opacity and
    // its anchorY / spriteHeight / scale.y are unchanged.
    if (typeof Sprite_Battler === 'function' && Sprite_Battler.prototype &&
        window.Yanfly && Yanfly.ASP2 && typeof Yanfly.ASP2.Sprite_Battler_update === 'function') {
        var sbAspSrc = srcLet(Sprite_Battler.prototype.update);
        if (sbAspSrc === 'function(){Yanfly.ASP2.Sprite_Battler_update.call(this);if(this._battler){this.updateFloat();this.updateStateSprites();this.updateWeapon();this.updateOpacity();}}') {
            var origAspBase = Yanfly.ASP2.Sprite_Battler_update;
            var stockAspFloat = Sprite_Battler.prototype.updateFloat;
            var stockAspState = Sprite_Battler.prototype.updateStateSprites;
            var stockAspWeap = Sprite_Battler.prototype.updateWeapon;
            var stockAspOpac = Sprite_Battler.prototype.updateOpacity;
            var stockAspAntiOp = Sprite_Battler.prototype.antiOpacityChange;
            if (srcLet(stockAspAntiOp) === 'function(){if(!this._opacityChanging)returntrue;returnfalse;}') {
                Sprite_Battler.prototype.update = function() {
                    origAspBase.call(this);
                    var b = this._battler;
                    if (!b) return;
                    if (this._floatDur <= 0 && this._jumpDur <= 0 && !this._opacityChanging &&
                        !this._floatTarget && !this._floatHeight &&
                        this.updateFloat === stockAspFloat &&
                        this.updateStateSprites === stockAspState &&
                        this.updateWeapon === stockAspWeap &&
                        this.updateOpacity === stockAspOpac &&
                        this.antiOpacityChange === stockAspAntiOp &&
                        !(window.Imported && Imported.YEP_X_AnimatedSVEnemies && this._enemy && this._enemy.isFloating())) {
                        var baseY = b.anchorY();
                        var sh = b.spriteHeight();
                        var sy = this.scale.y;
                        var ms = this._mainSprite;
                        var hasMsBm = !!(ms && ms.bitmap);
                        var cache = this._hrpgAsp2;
                        if (cache && cache.baseY === baseY && cache.sh === sh && cache.sy === sy &&
                            cache.ms === ms && cache.hasMsBm === hasMsBm &&
                            cache.si === this._stateIconSprite && cache.ss === this._stateSprite &&
                            cache.ws === this._weaponSprite &&
                            (hasMsBm ? ms.anchor.y === baseY : this.anchor.y === baseY) &&
                            (!b.isActor() || !this._weaponSprite || this._weaponSprite.anchor.y === baseY)) {
                            return;
                        }
                        this.updateFloat();
                        this.updateStateSprites();
                        this.updateWeapon();
                        this.updateOpacity();
                        if (!cache) {
                            this._hrpgAsp2 = {
                                baseY: baseY, sh: sh, sy: sy, ms: ms, hasMsBm: hasMsBm,
                                si: this._stateIconSprite, ss: this._stateSprite, ws: this._weaponSprite
                            };
                        } else {
                            cache.baseY = baseY; cache.sh = sh; cache.sy = sy;
                            cache.ms = ms; cache.hasMsBm = hasMsBm;
                            cache.si = this._stateIconSprite; cache.ss = this._stateSprite;
                            cache.ws = this._weaponSprite;
                        }
                        return;
                    }
                    this._hrpgAsp2 = null;
                    this.updateFloat();
                    this.updateStateSprites();
                    this.updateWeapon();
                    this.updateOpacity();
                };
                loopFastCount++;
            }
        }
    }
    if (loopFastCount > 0) console.log('[logic-fast] zero-alloc child/battle update loops on (' + loopFastCount + ')');

    // Native C++ LZString Base64 codec: removes 1-3 s pure-JS stalls on
    // autosaves (Coffin performTransfer) and manual saves (F&H1/Termina).
    if (typeof LZString === 'object' && LZString && !window.__hrpgNoFastLzString &&
        typeof window.__hrpgLzCompressToBase64 === 'function' &&
        typeof window.__hrpgLzDecompressFromBase64 === 'function') {
        var origLzComp = LZString.compressToBase64;
        var origLzDecomp = LZString.decompressFromBase64;
        LZString.compressToBase64 = function(input) {
            if (input == null) return '';
            var r = window.__hrpgLzCompressToBase64(String(input));
            return (typeof r === 'string') ? r : origLzComp.call(this, input);
        };
        LZString.decompressFromBase64 = function(input) {
            if (input == null) return '';
            if (input === '') return null;
            var r = window.__hrpgLzDecompressFromBase64(String(input));
            return (typeof r === 'string') ? r : origLzDecomp.call(this, input);
        };
        console.log('[logic-fast] native C++ LZString Base64 codec on');
    }

    // Preserve logical asset URL on decrypted blob Image elements so native
    // decode-time artwork downscaling works identically for encrypted MV/MZ games.
    if (typeof Sprite_Character === 'function' && Sprite_Character.prototype &&
        typeof Sprite_Character.prototype.updateBitmap === 'function' &&
        typeof Sprite_Character.prototype.isImageChanged === 'function' &&
        typeof ImageManager !== 'undefined' && typeof ImageManager.loadCharacter === 'function' &&
        !window.__hrpgNoAsyncSwapHold && !Sprite_Character.prototype.updateBitmap.__hrpgSwapHold) {
        var origScUpdateBitmap = Sprite_Character.prototype.updateBitmap;
        // While the old sheet is held, the frame must stay on it too: stock
        // updateFrame reads the character's NEW index/pose, which cut another
        // cell out of the old sheet (another character, or the wrong pose)
        // for the frames the new sheet took to load (F&H2 sewer ladders).
        var holdFrame = function() {};
        Sprite_Character.prototype.updateBitmap = function() {
            var ch = this._character;
            if (ch && this.isImageChanged()) {
                var nextTile = ch.tileId();
                var nextName = ch.characterName();
                if (nextTile === 0 && nextName && nextName !== this._characterName &&
                    this._bitmap && typeof this._bitmap.isReady === 'function' && this._bitmap.isReady()) {
                    var pending = ImageManager.loadCharacter(nextName);
                    if (pending && !pending.isReady() &&
                        !(typeof pending.isError === 'function' && pending.isError())) {
                        this._hrpgPendingCharBmp = pending;
                        if (this.updateFrame !== holdFrame) this.updateFrame = holdFrame;
                        return;
                    }
                    this._hrpgPendingCharBmp = null;
                } else {
                    this._hrpgPendingCharBmp = null;
                }
            }
            if (this.updateFrame === holdFrame) delete this.updateFrame;
            return origScUpdateBitmap.call(this);
        };
        Sprite_Character.prototype.updateBitmap.__hrpgSwapHold = true;
        Sprite_Character.prototype.updateBitmap.__hrpgOrig = origScUpdateBitmap;
        console.log('[logic-fast] Sprite_Character async swap double-buffer on');
    }

    if (typeof Bitmap === 'function' && Bitmap.prototype &&
        typeof Bitmap.prototype._startLoading === 'function' &&
        !Bitmap.prototype._startLoading.__hrpgUrlTagged) {
        var origStartLoading = Bitmap.prototype._startLoading;
        Bitmap.prototype._startLoading = function() {
            var r = origStartLoading.apply(this, arguments);
            if (this._image && this._url && !this._image.__hrpgUrl) {
                this._image.__hrpgUrl = this._url;
            }
            return r;
        };
        Bitmap.prototype._startLoading.__hrpgUrlTagged = true;
    }
    if (typeof Decrypter === 'function' &&
        typeof Decrypter.decryptImg === 'function' &&
        !Decrypter.decryptImg.__hrpgUrlTagged) {
        var origDecryptImg = Decrypter.decryptImg;
        // The stock MV loader owns its XHR privately. After decryption has
        // sliced a distinct buffer, V8 can free the encrypted input now.
        var tryEarlyImage = (function() {
            if (typeof XMLHttpRequest !== 'function' || !XMLHttpRequest.prototype ||
                typeof ArrayBuffer !== 'function' || !ArrayBuffer.prototype) return;
            // Check the stock MV functions once. A plugin can retain or share
            // the response, so leave custom implementations untouched.
            function matches(fn, length, hash) {
                var s = srcLet(fn), h = 0;
                for (var i = 0; i < s.length; i++) h = (h * 31 + s.charCodeAt(i)) >>> 0;
                return s.length === length && h === hash;
            }
            function nativeFn(fn, name) {
                return typeof fn === 'function' &&
                    Function.prototype.toString.call(fn).replace(/\s+/g, '') === 'function' + name + '(){[nativecode]}';
            }
            var d = Decrypter, a = ArrayBuffer.prototype, xhr = XMLHttpRequest;
            var decrypt = d.decryptArrayBuffer, cut = d.cutArrayHeader, slice = a.slice;
            var extension = d.extToEncryptExt;
            var transfer = a.transfer, open = xhr.prototype.open, send = xhr.prototype.send;
            if (!matches(extension, 261, 0xfc19bde0) ||
                !matches(d.decryptImg, 669, 0xdd92f4a7) || !matches(decrypt, 698, 0x33c973f5) ||
                !matches(cut, 62, 0x496a5a8f) || !nativeFn(transfer, 'transfer') ||
                !nativeFn(xhr, 'XMLHttpRequest') || !nativeFn(open, 'open') ||
                !nativeFn(send, 'send') || !nativeFn(slice, 'slice')) return;
            console.log('[logic-fast] release stock encrypted image responses after copying');
            return function(url, bitmap) {
                if (this !== d || xhr !== XMLHttpRequest || xhr.prototype.open !== open || xhr.prototype.send !== send ||
                    d !== Decrypter || d.extToEncryptExt !== extension ||
                    d.decryptArrayBuffer !== decrypt || d.cutArrayHeader !== cut ||
                    a.slice !== slice || a.transfer !== transfer)
                    return origDecryptImg.apply(this, arguments);
                var path = this.extToEncryptExt(url);
                var request = new xhr();
                open.call(request, 'GET', path);
                request.responseType = 'arraybuffer';
                send.call(request);
                request.onload = function() {
                    if (!(this.status < Decrypter._xhrOk)) return;
                    var encrypted = request.response;
                    var own = Decrypter === d && d.decryptArrayBuffer === decrypt &&
                        d.cutArrayHeader === cut && a.slice === slice;
                    var decoded = Decrypter.decryptArrayBuffer(encrypted);
                    // A zero-length transfer detaches the old storage. Only
                    // this private request owned the encrypted data. Blob receives
                    // the independent copy made by cutArrayHeader.
                    if (own && encrypted && decoded && encrypted !== decoded &&
                        decoded.byteLength + 16 === encrypted.byteLength) {
                        try { transfer.call(encrypted, 0); } catch (_) { /* V8 will collect the buffer normally. */ }
                    }
                    bitmap._image.src = Decrypter.createBlobUrl(decoded);
                    bitmap._image.addEventListener('load', bitmap._loadListener = Bitmap.prototype._onLoad.bind(bitmap));
                    bitmap._image.addEventListener('error', bitmap._errorListener = bitmap._loader || Bitmap.prototype._onError.bind(bitmap));
                };
                request.onerror = function() {
                    if (bitmap._loader) bitmap._loader();
                    else bitmap._onError();
                };
            };
        }());
        Decrypter.decryptImg = function(url, bitmap) {
            if (bitmap && bitmap._image && url) {
                bitmap._image.__hrpgUrl = url;
            }
            return (tryEarlyImage || origDecryptImg).apply(this, arguments);
        };
        Decrypter.decryptImg.__hrpgUrlTagged = true;
    }

    // (Game_Map.prototype.events zero-alloc cache is installed above at eventsIsStock.)

    // Zero-alloc Game_Map tile flag queries (checkLayeredTilesFlags, terrainTag,
    // checkPassage): stock MV/MZ allocates layeredTiles() + allTiles() arrays
    // and closure callbacks on every movement / bush / ladder / passability test.
    if (typeof Game_Map === 'function' && Game_Map.prototype && !window.__hrpgNoTileFlagFast) {
        var GMt = Game_Map.prototype;
        var tiStock = srcLet(GMt.tileId) === 'function(x,y,z){varwidth=$dataMap.width;varheight=$dataMap.height;return$dataMap.data[(z*height+y)*width+x]||0;}';
        var ltStock = srcLet(GMt.layeredTiles) === 'function(x,y){vartiles=[];for(vari=0;i<4;i++){tiles.push(this.tileId(x,y,3-i));}returntiles;}';
        var cltfSrc = srcLet(GMt.checkLayeredTilesFlags);
        var cltfStock = cltfSrc === 'function(x,y,bit){varflags=this.tilesetFlags();returnthis.layeredTiles(x,y).some(function(tileId){return(flags[tileId]&bit)!==0;});}' ||
                        cltfSrc === 'function(x,y,bit){varflags=this.tilesetFlags();returnthis.layeredTiles(x,y).some(tileId=>(flags[tileId]&bit)!==0);}';
        var ttStock = srcLet(GMt.terrainTag) === 'function(x,y){if(this.isValid(x,y)){varflags=this.tilesetFlags();vartiles=this.layeredTiles(x,y);for(vari=0;i<tiles.length;i++){vartag=flags[tiles[i]]>>12;if(tag>0){returntag;}}}return0;}';
        var atSrc = srcLet(GMt.allTiles);
        var atStock = atSrc === 'function(x,y){vartiles=this.tileEventsXy(x,y).map(function(event){returnevent.tileId();});returntiles.concat(this.layeredTiles(x,y));}' ||
                      atSrc === 'function(x,y){vartiles=this.tileEventsXy(x,y).map(event=>event.tileId());returntiles.concat(this.layeredTiles(x,y));}';
        var cpStock = srcLet(GMt.checkPassage) === 'function(x,y,bit){varflags=this.tilesetFlags();vartiles=this.allTiles(x,y);for(vari=0;i<tiles.length;i++){varflag=flags[tiles[i]];if((flag&0x10)!==0)continue;if((flag&bit)===0)returntrue;if((flag&bit)===bit)returnfalse;}returnfalse;}';
        var tfStock = srcLet(GMt.tilesetFlags) === 'function(){vartileset=this.tileset();if(tileset){returntileset.flags;}else{return[];}}';
        var tileFastCnt = 0;
        if (tiStock && ltStock && cltfStock) {
            GMt.checkLayeredTilesFlags = function(x, y, bit) {
                var flags = tfStock ? ($dataTilesets[this._tilesetId] ? $dataTilesets[this._tilesetId].flags : null) : this.tilesetFlags();
                if (!flags) return false;
                var dm = $dataMap, w = dm.width, h = dm.height, data = dm.data, wh = w * h, base = y * w + x;
                return ((flags[data[3 * wh + base] || 0] & bit) !== 0) ||
                       ((flags[data[2 * wh + base] || 0] & bit) !== 0) ||
                       ((flags[data[1 * wh + base] || 0] & bit) !== 0) ||
                       ((flags[data[base] || 0] & bit) !== 0);
            };
            tileFastCnt++;
        }
        if (tiStock && ltStock && ttStock) {
            GMt.terrainTag = function(x, y) {
                if (this.isValid(x, y)) {
                    var flags = tfStock ? ($dataTilesets[this._tilesetId] ? $dataTilesets[this._tilesetId].flags : null) : this.tilesetFlags();
                    if (flags) {
                        var dm = $dataMap, w = dm.width, h = dm.height, data = dm.data, wh = w * h, base = y * w + x;
                        var t = flags[data[3 * wh + base] || 0] >> 12; if (t > 0) return t;
                        t = flags[data[2 * wh + base] || 0] >> 12; if (t > 0) return t;
                        t = flags[data[1 * wh + base] || 0] >> 12; if (t > 0) return t;
                        t = flags[data[base] || 0] >> 12; if (t > 0) return t;
                    }
                }
                return 0;
            };
            tileFastCnt++;
        }
        if (tiStock && ltStock && atStock && cpStock) {
            GMt.checkPassage = function(x, y, bit) {
                var flags = tfStock ? ($dataTilesets[this._tilesetId] ? $dataTilesets[this._tilesetId].flags : null) : this.tilesetFlags();
                if (!flags) return false;
                var tev = this.tileEventsXy(x, y);
                for (var i = 0, n = tev.length; i < n; i++) {
                    var tf = flags[tev[i].tileId()];
                    if ((tf & 0x10) !== 0) continue;
                    if ((tf & bit) === 0) return true;
                    if ((tf & bit) === bit) return false;
                }
                var dm = $dataMap, w = dm.width, h = dm.height, data = dm.data, wh = w * h, base = y * w + x;
                for (var z = 3; z >= 0; z--) {
                    var flag = flags[data[z * wh + base] || 0];
                    if ((flag & 0x10) !== 0) continue;
                    if ((flag & bit) === 0) return true;
                    if ((flag & bit) === bit) return false;
                }
                return false;
            };
            tileFastCnt++;
        }
        if (tileFastCnt > 0) console.log('[logic-fast] zero-alloc Game_Map tile flag queries on (' + tileFastCnt + ')');
    }

    // Zero-alloc QMovement Polygon_Collider.refreshVertices + setBounds (Felvidek):
    // reuses _edges array/objects and mutates center Point in-place instead of
    // allocating ~25,000 objects per 10 seconds while walking.
    if (typeof Polygon_Collider === 'function' && Polygon_Collider.prototype && !window.__hrpgNoQMoveFast) {
        var PCp = Polygon_Collider.prototype;
        var rvStock = srcLet(PCp.refreshVertices) === 'function(){this._edges=[];vari,j;for(i=0,j=this._vertices.length;i<j;i++){varvertex=this._vertices[i];vertex.x=this.x+this._baseVertices[i].x+this.ox;vertex.y=this.y+this._baseVertices[i].y+this.oy;if(i!==0){varprev=this._vertices[i-1];this._edges.push({x1:prev.x,x2:vertex.x,y1:prev.y,y2:vertex.y})}if(i===j-1){varfirst=this._vertices[0];this._edges.push({x1:vertex.x,x2:first.x,y1:vertex.y,y2:first.y})}}this.setBounds();}';
        var sbStock = srcLet(PCp.setBounds) === 'function(){this._xMin=null;this._xMax=null;this._yMin=null;this._yMax=null;for(vari=0;i<this._baseVertices.length;i++){varx=this._baseVertices[i].x;vary=this._baseVertices[i].y;if(this._xMin===null||this._xMin>x){this._xMin=x;}if(this._xMax===null||this._xMax<x){this._xMax=x;}if(this._yMin===null||this._yMin>y){this._yMin=y;}if(this._yMax===null||this._yMax<y){this._yMax=y;}}this.width=Math.abs(this._xMax-this._xMin);this.height=Math.abs(this._yMax-this._yMin);varx1=this._xMin+this.x+this.ox;vary1=this._yMin+this.y+this.oy;this.center=newPoint(x1+this.width/2,y1+this.height/2);}';
        if (rvStock && sbStock) {
            PCp.setBounds = function() {
                var bv = this._baseVertices, bn = bv.length;
                if (bn > 0) {
                    var xMin = bv[0].x, xMax = xMin, yMin = bv[0].y, yMax = yMin;
                    for (var i = 1; i < bn; i++) {
                        var bx = bv[i].x, by = bv[i].y;
                        if (bx < xMin) xMin = bx; else if (bx > xMax) xMax = bx;
                        if (by < yMin) yMin = by; else if (by > yMax) yMax = by;
                    }
                    this._xMin = xMin; this._xMax = xMax; this._yMin = yMin; this._yMax = yMax;
                    this.width = xMax - xMin;
                    this.height = yMax - yMin;
                } else {
                    this._xMin = null; this._xMax = null; this._yMin = null; this._yMax = null;
                    this.width = 0; this.height = 0;
                }
                var cx = (this._xMin || 0) + this.x + this.ox + this.width * 0.5;
                var cy = (this._yMin || 0) + this.y + this.oy + this.height * 0.5;
                if (this.center) { this.center.x = cx; this.center.y = cy; }
                else { this.center = new Point(cx, cy); }
            };
            PCp.refreshVertices = function() {
                var verts = this._vertices, bverts = this._baseVertices, j = verts.length;
                var ox = this.x + this.ox, oy = this.y + this.oy;
                var edges = this._edges;
                if (!edges || edges.length !== j) {
                    edges = new Array(j);
                    for (var k = 0; k < j; k++) edges[k] = { x1: 0, x2: 0, y1: 0, y2: 0 };
                    this._edges = edges;
                }
                for (var i = 0; i < j; i++) {
                    var v = verts[i], bv = bverts[i];
                    v.x = ox + bv.x;
                    v.y = oy + bv.y;
                    if (i > 0) {
                        var prev = verts[i - 1], e = edges[i - 1];
                        e.x1 = prev.x; e.x2 = v.x; e.y1 = prev.y; e.y2 = v.y;
                    }
                }
                if (j > 0) {
                    var last = verts[j - 1], first = verts[0], ef = edges[j - 1];
                    ef.x1 = last.x; ef.x2 = first.x; ef.y1 = last.y; ef.y2 = first.y;
                }
                this.setBounds();
            };
            console.log('[logic-fast] zero-alloc QMovement Polygon_Collider on');
        }
    }

    // Zero-alloc Game_BattlerBase.prototype.states() cache (stock MV allocates a
    // fresh mapped array 70+ times per frame). Validates length + state IDs in O(k)
    // so direct _states mutations by plugins can never read stale entries.
    if (typeof Game_BattlerBase === 'function' && Game_BattlerBase.prototype &&
        typeof Game_BattlerBase.prototype.states === 'function' &&
        srcLet(Game_BattlerBase.prototype.states) === 'function(){returnthis._states.map(function(id){return$dataStates[id];});}' &&
        !window.__hrpgNoStatesCache) {
        var stCacheByBattler = new WeakMap();
        Game_BattlerBase.prototype.states = function() {
            var st = this._states;
            if (!st) return [];
            var n = st.length;
            var c = stCacheByBattler.get(this);
            if (c && c.ids.length === n) {
                var same = true, ids = c.ids;
                for (var i = 0; i < n; i++) {
                    if (ids[i] !== st[i]) { same = false; break; }
                }
                if (same) return c.arr.slice();
            }
            var nIds = new Array(n);
            var nArr = new Array(n);
            for (var j = 0; j < n; j++) {
                var id = st[j];
                nIds[j] = id;
                nArr[j] = $dataStates[id];
            }
            stCacheByBattler.set(this, { ids: nIds, arr: nArr });
            return nArr.slice();
        };
        console.log('[logic-fast] zero-alloc Game_BattlerBase.states cache on');
    }

    // YEP_BuffsStatesCore Sprite_StateAnimation.update: when no state animation
    // is assigned and no flash/hiding timer is active, skip the full
    // Sprite_Animation.update chain (10x/frame in multi-part boss battles).
    if (typeof Sprite_StateAnimation === 'function' && Sprite_StateAnimation.prototype &&
        typeof Sprite_Animation === 'function' && Sprite_Animation.prototype &&
        typeof Sprite_StateAnimation.prototype.update === 'function' &&
        srcLet(Sprite_StateAnimation.prototype.update) === 'function(){Sprite_Animation.prototype.update.call(this);if(this._animation){this.updateLoop();}else{this.opacity=0;}}') {
        var origStateAnimUpd = Sprite_StateAnimation.prototype.update;
        var stockAnimUpdForState = Sprite_Animation.prototype.update;
        var stockSpUpdForState = Sprite.prototype.update;
        Sprite_StateAnimation.prototype.update = function() {
            if (!this._animation && !(this._duration > 0) &&
                !(this._flashDuration > 0) && !(this._screenFlashDuration > 0) &&
                !(this._hidingDuration > 0) &&
                Sprite_Animation.prototype.update === stockAnimUpdForState &&
                (!this._screenFlashSprite || this._screenFlashSprite.update === stockSpUpdForState) &&
                this.children.length <= (this._cellSprites ? this._cellSprites.length + (this._screenFlashSprite ? 1 : 0) : 0)) {
                this.opacity = 0;
                return;
            }
            return origStateAnimUpd.call(this);
        };
        console.log('[logic-fast] idle Sprite_StateAnimation.update skip on');
    }

    // Stock Sprite_Enemy.updateFrame: skip redundant setFrame(0, 0, w, h) calls
    // when frame dimensions are unchanged (8-12x/frame in multi-part battles).
    if (typeof Sprite_Enemy === 'function' && Sprite_Enemy.prototype &&
        typeof Sprite_Battler === 'function' && Sprite_Battler.prototype &&
        typeof Sprite === 'function' && Sprite.prototype &&
        typeof Sprite_Enemy.prototype.updateFrame === 'function' &&
        srcLet(Sprite_Enemy.prototype.updateFrame) === 'function(){Sprite_Battler.prototype.updateFrame.call(this);varframeHeight=this.bitmap.height;if(this._effectType===\'bossCollapse\'){frameHeight=this._effectDuration;}this.setFrame(0,0,this.bitmap.width,frameHeight);}' &&
        srcLet(Sprite_Battler.prototype.updateFrame) === 'function(){}') {
        var stockEnemySetFrame = Sprite.prototype.setFrame;
        Sprite_Enemy.prototype.updateFrame = function() {
            var bm = this.bitmap;
            var bw = bm.width;
            var fh = this._effectType === 'bossCollapse' ? this._effectDuration : bm.height;
            if (this.setFrame === stockEnemySetFrame) {
                var fr = this._frame;
                if (fr && fr.x === 0 && fr.y === 0 && fr.width === bw && fr.height === fh && !this._refreshFrame) {
                    return;
                }
            }
            this.setFrame(0, 0, bw, fh);
        };
        console.log('[logic-fast] Sprite_Enemy.updateFrame unchanged-rect skip on');
    }

    // YEP Base Param Control and Buffs & States Core use eval even for
    // their default arithmetic. Check the plugin bodies once, then compare
    // the live formula string at each calculation. Leave custom formulas,
    // modifiers, stat limits, refresh hooks and the plugin caches alone.
    if (typeof Game_BattlerBase === 'function' && window.Yanfly && Yanfly.Param &&
        Yanfly.Param.BPCFormula && Yanfly.Param.BPCMinimum && Yanfly.Param.BPCMaximum) {
        var bpc = Game_BattlerBase.prototype;
        var rawParam = bpc.param, rawMin = bpc.paramMin, rawMax = bpc.paramMax, rawBuff = bpc.paramBuffRate;
        var matchesBpc = function(fn, length, signature) {
            var text = srcLet(fn), h = 5381;
            if (text.length !== length) return false;
            for (var i = 0; i < length; i++) h = ((h * 33) ^ text.charCodeAt(i)) | 0;
            return (h >>> 0) === signature;
        };
        if (matchesBpc(rawParam, 778, 4184815732) && matchesBpc(rawMin, 360, 1175401785) &&
            matchesBpc(rawMax, 360, 140519993)) {
            bpc.param = function(id) {
                var cache = this._baseParamCache;
                if (cache && cache[id]) return cache[id];
                var code = Yanfly.Param.BPCFormula[id];
                if (code !== '(base + plus) * paramRate * buffRate + flat') return rawParam.call(this, id);
                if (!cache) this._baseParamCache = [];
                var base = this.paramBase(id), plus = this.paramPlus(id);
                var rate = this.paramRate(id), buff = this.paramBuffRate(id), flat = this.paramFlat(id);
                var lo = this.paramMin(id), hi = Math.max(lo, this.paramMax(id)), value;
                try { value = (base + plus) * rate * buff + flat; }
                catch (e) { value = 0; Yanfly.Util.displayError(e, code, 'CUSTOM PARAM FORMULA ERROR'); }
                this._baseParamCache[id] = Math.round(value.clamp(lo, hi));
                return this._baseParamCache[id];
            };
            bpc.paramMin = function(id) {
                var code = Yanfly.Param.BPCMinimum[id];
                if (code !== 'customMin || 1' && code !== 'customMin || 0') return rawMin.call(this, id);
                return Math.ceil(this.customParamMin(id) || (code === 'customMin || 1' ? 1 : 0));
            };
            bpc.paramMax = function(id) {
                var code = Yanfly.Param.BPCMaximum[id], a, e;
                if (code === 'customMax || (user.isActor() ? 9999 : 999999)') { a = 9999; e = 999999; }
                else if (code === 'customMax || (user.isActor() ? 9999 : 9999)') { a = e = 9999; }
                else if (code === 'customMax || (user.isActor() ? 999 : 999)') { a = e = 999; }
                else return rawMax.call(this, id);
                var value = this.customParamMax(id);
                try { value = value || (this.isActor() ? a : e); }
                catch (err) { value = 0; Yanfly.Util.displayError(err, code, 'CUSTOM PARAM MAX FORMULA ERROR'); }
                return Math.ceil(value);
            };
            var bpcBuffOn = false;
            if (matchesBpc(rawBuff, 398, 4051532555)) {
                bpc.paramBuffRate = function(id) {
                    var code = Yanfly.Param.BSCBuffFormula;
                    if (code !== 'this._buffs[paramId] * 0.25 + 1.0') return rawBuff.call(this, id);
                    if (this._cacheParamBuffRate === undefined) this._cacheParamBuffRate = {};
                    if (this._cacheParamBuffRate[id] !== undefined) return this._cacheParamBuffRate[id];
                    var rate;
                    try { rate = this._buffs[id] * 0.25 + 1.0; }
                    catch (err) { rate = 1; Yanfly.Util.displayError(err, code, 'PARAM BUFF RATE FORMULA ERROR'); }
                    this._cacheParamBuffRate[id] = rate;
                    return rate;
                };
                bpcBuffOn = true;
            }
            console.log('[logic-fast] YEP BaseParamControl eval-free default formulas on (buff=' + bpcBuffOn + ')');
        }
    }
    try {
        if (typeof __hrpgVisuMzEventsMoveFast === 'function') __hrpgVisuMzEventsMoveFast();
    } catch (visumzErr) {
        console.log('[logic-fast] visumz-eventsmove fast install error: ' + visumzErr);
    }
}

// Plugins that wrap a picture sprite's update or updateBitmap, by the hash of
// the wrapper, and what must hold on an empty picture for it to do nothing
// ('' = it only looks at the picture, which is not there). Null when any layer
// is unknown. The list of layers comes from rpg_update_helpers.js.
function __hrpgPictureLayers(src, stockPic) {
    var all = window.__hrpgLayers;
    if (!all) return null;
    var KNOWN = {
        'Sprite_Picture.update': {
            2297893853: 'frame',                       // DTextPicture
            119313129: '', 1617468587: '',             // TkoolMV_PluginCommandBook
            3639624878: 'touch', 2367493140: 'touch',  // PictureCallCommon
            2271124638: '',                            // PictureCallCommon (newer)
            1930661722: '', 826817240: '',             // PictureAnimation, PictureWipe
            292129331: '', 3814407643: 'drag'          // Olivia_AnimatedPictures, PictureDrag
        },
        'Sprite_Picture.updateBitmap': {
            4116774732: 'anim', 1133553318: '',        // PictureAnimation, MoviePicture
            1848457764: '', 2098608431: '',            // TS_Function
            2754715096: '', 1969405863: 'olivia',      // TextPicture, Olivia_HorrorEffects
            2512088422: '', 1460022979: '',            // ApngPicture
            1708117522: '', 2711120823: '',            // Saba_Tachie
            3812846143: 'face', 908985476: ''          // SupportFaceChat, DarkPlasma_ImageComposer
        },
        'Sprite.update': { 1964542190: 'olivia', 2090660748: '' }  // Olivia_HorrorEffects, ApngPicture
    };
    var P = Sprite_Picture.prototype, need = {}, names = [];
    function hash(f) { return __hrpgSrcHash(src(f)); }
    for (var key in KNOWN) {
        var list = all[key], k = key.split('.')[1];
        if (!list || !list.length) return null;
        if (key !== 'Sprite.update') {
            var first = src(list[0].f).replace(/"/g, "'");
            if (list[list.length - 1].f !== P[k] || (first !== stockPic[k] && !(k === 'update' && first === stockPic.updateMZ))) return null;
        }
        for (var i = 1; i < list.length; i++) {
            var n = KNOWN[key][hash(list[i].f)];
            if (n === undefined) return null;
            if (n) need[n] = true;
            if (names.indexOf(list[i].plugin) < 0) names.push(list[i].plugin);
        }
    }
    if (need.touch) {
        // What the touch plugin's update calls, in the versions known so far.
        var S = Game_Screen.prototype;
        var one = function(f, list) { return typeof f === 'function' && list.indexOf(hash(f)) >= 0; };
        if (!one(P.isTouchable, [3959667549, 2734435548]) || !one(P.updatePointer, [448340332]) || !one(P.updateStroke, [726692315, 3145920623]) ||
            !one(P.updateMouseMove, [4024277792, 3667761734, 4141398026]) ||
            (P.isIncludePointer && !one(P.isIncludePointer, [3216989220, 2227241221])) || (P.updateTouch && !one(P.updateTouch, [1860264476])) ||
            !one(S.getPicturePid, [193706970, 2304564748]) || !one(S.getPictureSid, [3812536025, 496327567])) return null;
    }
    need.names = names.join(', ');
    return need;
}

// VisuMZ MessageCore wraps Sprite_Picture.update and updateBitmap in obfuscated
// functions, so the source match above cannot recognise them and all 100 empty
// pictures ran the whole chain every frame (#127). The wrappers are recognised by
// what they do instead: each runs once on a stand-in empty picture that records
// every property it touches. Any access outside the known list keeps the skip off.
function __hrpgVisuMzEmptyPictureSkip(src, stockPic) {
    if (window.__hrpgNoPicSkip || (window.__hrpgFlags && window.__hrpgFlags.noEmptyPicSkip) ||
        typeof Sprite_Picture === 'undefined' || typeof Sprite_Clickable === 'undefined' ||
        typeof VisuMZ !== 'object' || !VisuMZ || !VisuMZ.MessageCore) return false;
    var MC = VisuMZ.MessageCore, P = Sprite_Picture.prototype;
    function norm(f) { return typeof f === 'function' ? src(f).replace(/"/g, "'") : ''; }

    // Runs fn on an empty picture; true when it only used `calls` and `reads`
    // and left the picture empty.
    function touchesOnly(fn, calls, reads) {
        var state = { _pictureName: '', bitmap: null, _bitmap: null, visible: false,
                      worldVisible: false, _pressed: false, _hovered: false }, ok = true;
        var self = new Proxy(state, {
            get: function(t, k) {
                if (calls.indexOf(k) >= 0) return function() { return false; };
                if (reads.indexOf(k) < 0) ok = false;
                return t[k];
            },
            set: function(t, k, v) {
                if (reads.indexOf(k) < 0 || (v || '') !== (t[k] || '')) ok = false;
                return true;
            },
            has: function() { ok = false; return false; },
            deleteProperty: function() { ok = false; return true; }
        });
        try { fn.call(self); } catch (e) { return false; }
        return ok;
    }

    var ubOk = norm(MC.Sprite_Picture_updateBitmap) === stockPic.updateBitmap ||
        touchesOnly(MC.Sprite_Picture_updateBitmap, ['picture', 'createPictureText'],
            ['_pictureName', 'bitmap', '_bitmap', 'visible', 'mzkp_text', 'mzkp_textChanged', '__vitaTpResolved']);
    var ptOk = P.processTouch === Sprite_Clickable.prototype.processTouch ||
        touchesOnly(P.processTouch, ['isClickEnabled', 'picture'], ['visible', 'worldVisible', '_pressed', '_hovered']);
    if (norm(MC.Sprite_Picture_update) !== stockPic.updateMZ ||
        !ubOk ||
        norm(Sprite_Clickable.prototype.update) !== 'function(){Sprite.prototype.update.call(this);this.processTouch();}' ||
        !ptOk) return false;
    var outerUpdate = P.update, stockUpdate = MC.Sprite_Picture_update, reached = 0, wrapperOk;
    MC.Sprite_Picture_update = function() { reached++; };
    // More plugins may wrap the update again. They may ask for the picture and for
    // these fields, which must be empty on the real sprite as well (P.update below).
    var moreFields = ['visible', '_isAnimatedPicture', '_picData'];
    try { wrapperOk = touchesOnly(outerUpdate, ['updatePictureText', 'picture'], moreFields); }
    finally { MC.Sprite_Picture_update = stockUpdate; }
    if (!wrapperOk || reached !== 1) return false;

    var okBitmap = null, okText = null, badBitmap = null, badText = null;
    function known(sp) {
        var ub = sp.updateBitmap, ut = sp.updatePictureText;
        if (ub === okBitmap && ut === okText) return true;
        if (ub === badBitmap && ut === badText) return false;
        if (touchesOnly(ub, ['picture', 'createPictureText'],
                ['_pictureName', 'bitmap', '_bitmap', 'visible', 'mzkp_text', 'mzkp_textChanged', '__vitaTpResolved']) &&
            touchesOnly(ut, [], ['visible'])) {
            okBitmap = ub; okText = ut;
            return true;
        }
        badBitmap = ub; badText = ut;
        return false;
    }
    // PictureChoices: while a choice list waits, even an empty picture may be touched.
    function choosing() {
        var s = SceneManager._scene, w = s && s._choiceListWindow;
        return !!(w && w.active && P.hasPictureChoiceBinding);
    }
    // Test aid: run the plugins all the same and report anything that changed.
    function checkSkip(sprite) {
        var state = function(o) {
            return Object.keys(o).map(function(k) {
                var v = o[k];
                return k + '=' + (v && typeof v === 'object' ? 'object' : String(v));
            }).join();
        };
        var see = function() { return state(sprite) + [sprite.x, sprite.y, sprite.scale && sprite.scale.x, sprite.alpha] + state(sprite._pictureTextSprite) + sprite.children.length; };
        var before = see();
        outerUpdate.call(sprite);
        if (before !== see()) console.log('[visumz-fast] DIFFERENT empty picture ' + before + ' -> ' + see());
    }
    P.update = function() {
        if (!(window.__hrpgFlags && window.__hrpgFlags.noEmptyPicSkip) &&
            this._pictureName === '' && !this._bitmap && this.visible === false &&
            !this._pressed && !this._hovered && !this.mzkp_text && this._pictureTextSprite &&
            !this._isAnimatedPicture && !this._picData && !choosing()) {
            var ch = this.children;
            if (ch.length === 1 && ch[0] === this._pictureTextSprite && !this.picture() && known(this)) {
                if (window.__hrpgCheckVisuMz) checkSkip(this);
                return;
            }
        }
        return outerUpdate.apply(this, arguments);
    };
    console.log('[logic-fast] empty picture skip on (VisuMZ MessageCore)');
    return true;
}

// General Proxy-verified empty picture skip for arbitrary MV/MZ plugin chains
// (e.g. TextPicture + MOG_PictureEffects + PictureSpriteSheet without VisuMZ).
// Off switch: ux0:/data/runtime_no_empty_pic_skip.flag (__hrpgFlags.noEmptyPicSkip).
function __hrpgGeneralEmptyPictureSkip(src, stockPic) {
    if (window.__hrpgNoPicSkip || (window.__hrpgFlags && window.__hrpgFlags.noEmptyPicSkip) ||
        typeof Sprite_Picture === 'undefined' || typeof Sprite === 'undefined' ||
        typeof Proxy !== 'function') return false;
    var P = Sprite_Picture.prototype, outerUpdate = P.update;
    var spProto = Sprite.prototype, origSpUpd = spProto.update;
    if (typeof outerUpdate !== 'function' || typeof origSpUpd !== 'function') return false;
    var okReads = [
        '_pictureName', 'bitmap', '_bitmap', 'visible', 'worldVisible',
        '_pressed', '_hovered', '_picData', '_isAnimatedPicture',
        'mzkp_text', 'mzkp_textChanged', '__vitaTpResolved', 'children'
    ];
    var reached = 0, ok = true;
    var state = {
        _pictureName: '', bitmap: null, _bitmap: null, visible: false,
        worldVisible: false, _pressed: false, _hovered: false,
        _picData: null, _isAnimatedPicture: false,
        mzkp_text: undefined, mzkp_textChanged: false, __vitaTpResolved: undefined,
        children: []
    };
    var self = new Proxy(state, {
        get: function(t, k) {
            if (k === 'picture') return function() { return null; };
            if (k === 'isClickEnabled') return function() { return false; };
            if (k === 'updateBitmap' || k === 'processTouch') return P[k];
            if (okReads.indexOf(k) < 0) ok = false;
            return t[k];
        },
        set: function(t, k, v) {
            if (okReads.indexOf(k) < 0 || (v || '') !== (t[k] || '')) ok = false;
            return true;
        },
        has: function() { ok = false; return false; },
        deleteProperty: function() { ok = false; return true; }
    });
    spProto.update = function() { reached++; };
    try { outerUpdate.call(self); } catch (e) { ok = false; }
    finally { spProto.update = origSpUpd; }
    if (!ok || reached !== 1) return false;
    var origUpdBmp = P.updateBitmap, origPt = P.processTouch;
    P.update = function() {
        if (!(window.__hrpgFlags && window.__hrpgFlags.noEmptyPicSkip) &&
            !window.__hrpgNoPicSkip &&
            this._pictureName === '' && !this._bitmap && this.visible === false &&
            !this._pressed && !this._hovered && !this._picData && !this._isAnimatedPicture &&
            !this.mzkp_text && this.children.length === 0 &&
            this.updateBitmap === origUpdBmp && this.processTouch === origPt &&
            Sprite.prototype.update === origSpUpd && !this.picture()) {
            return;
        }
        return outerUpdate.call(this);
    };
    console.log('[logic-fast] empty picture skip on (general proxy-verified)');
    return true;
}

// ---------------------------------------------------------------------------
// VisuMZ_1_EventsMoveCore (MZ) fast paths.
//
// That plugin re-assigns ~57 engine methods to thin wrappers that add a helper
// around the stock body, e.g.
//   function(){ this.updateScaleBase(); VisuMZ.EventsMoveCore['Game_CharacterBase_update'].call(this); this.updatePose(); }
// and its added helpers (isSpriteVS8dir, getEventIconData, isPreventSelfMovement,
// updateEventsAndMovementCore...) redo pure string/scene work every tick: a
// \[VS8\] regex per character name (190 calls on a 24-event map), a
// 'Map%1-Event%2'.format per event-icon lookup, SceneManager and settings reads
// per event. On the Vita that chain is ~58% of a map frame.
//
// These replacements keep the plugin's semantics and guards: settings are read
// once at install (they are plugin parameters), helpers whose settings make
// them no-ops are skipped, the \[VS8\] regex and the event-icon entry are
// memoized per object, and the stock bodies are inlined (the plugin's saved
// originals VisuMZ.EventsMoveCore.<name> are the reference). Anything this file
// does not shortcut falls back to the plugin's own function. The install only
// touches a method that is still the VisuMZ wrapper ('VisuMZ' / a plugin-added
// helper name in its source) and requires the plugin's saved stock originals.
// ---------------------------------------------------------------------------
function __hrpgVisuMzEventsMoveFast() {
    if (typeof VisuMZ !== 'object' || !VisuMZ || !VisuMZ.EventsMoveCore) return false;
    var V = VisuMZ.EventsMoveCore;
    if (!V.Settings || typeof V.Settings !== 'object' ||
        typeof V.Sprite_Character_update !== 'function' ||
        typeof V.Game_CharacterBase_update !== 'function') return false;
    if (window.__hrpgEmFast) return true;
    window.__hrpgEmFast = true;
    if (window.__hrpgNoVisumzEm) { console.log('[logic-fast] visumz-eventsmove fast off (flag)'); return false; }

    function srcz(f) { return typeof f === 'function' ? String(f).replace(/\s+/g, '') : ''; }
    function isVz(f) {
        if (typeof f !== 'function') return false;
        var s = String(f);
        return s.indexOf('VisuMZ') >= 0 || s.indexOf('adjustDir8MovementSpeed') >= 0 ||
            s.indexOf('updateEventsAndMovementCore') >= 0 || s.indexOf('isPreventSelfMovement') >= 0 ||
            s.indexOf('_alwaysUpdateMove') >= 0;
    }
    function hasTok(f, tok) { return srcz(f).indexOf(tok) >= 0; }
    // Every name in `want` is still the stock MZ body (whitespace-stripped).
    function allStock(proto, want) {
        for (var k in want) if (srcz(proto[k]) !== want[k]) return false;
        return true;
    }
    // No subclass prototype redefines any of `names` (the fast path reads the
    // fields those stock getters return).
    function noOwnOverride(protos, names) {
        for (var i = 0; i < protos.length; i++) {
            var pr = protos[i];
            if (!pr) continue;
            for (var j = 0; j < names.length; j++) if (Object.prototype.hasOwnProperty.call(pr, names[j])) return false;
        }
        return true;
    }

    var GCB = Game_CharacterBase.prototype;
    var GE = Game_Event.prototype;
    var GP = Game_Player.prototype;
    var SC = Sprite_Character.prototype;
    var GS = Game_System.prototype;
    var GM = Game_Map.prototype;
    var MOV = V.Settings.Movement || {};
    var stopOnEvent = !!MOV.StopAutoMoveEvents;
    var stopOnMsg = !!MOV.StopAutoMoveMessages;
    var tiltOn = !!MOV.EnableDashTilt;
    var tiltLeft = MOV.TiltLeft;
    var tiltRight = MOV.TiltRight;
    var tiltVert = MOV.TiltVert;
    var slowerSpeed = !!MOV.SlowerSpeed;
    var diagMul = MOV.DiagonalSpeedMultiplier || 0.01;
    var dashModifier = MOV.DashModifier;
    var allowLadderDash = !!Game_CharacterBase.ALLOW_LADDER_DASH;
    var mobileDevice = (typeof Utils === 'object' && Utils && typeof Utils.isMobileDevice === 'function')
        ? !!Utils.isMobileDevice() : false;
    var on = [];

    // isSpriteVS8dir: characterName().match(/\[VS8\]/i) — memoize by the name.
    if (typeof GCB.isSpriteVS8dir === 'function') {
        var origCharVS8 = GCB.isSpriteVS8dir;
        var charVS8 = new WeakMap();
        GCB.isSpriteVS8dir = function () {
            if (this.constructor === Game_Player && this.isInVehicle()) return origCharVS8.call(this);
            if (typeof Imported === 'object' && Imported && Imported.VisuMZ_2_DragonbonesUnion) {
                if (typeof this.hasDragonbones === 'function' && this.hasDragonbones()) return origCharVS8.call(this);
            }
            var nm = this.characterName();
            var e = charVS8.get(this);
            if (e !== undefined && e.nm === nm) return e.v;
            var v = nm.match(/\[VS8\]/i);
            charVS8.set(this, { nm: nm, v: v });
            return v;
        };
        on.push('vs8');
    }
    if (typeof SC.isSpriteVS8dir === 'function') {
        var sprVS8 = new WeakMap();
        SC.isSpriteVS8dir = function () {
            var nm = this._characterName;
            var e = sprVS8.get(this);
            if (e !== undefined && e.nm === nm) return e.v;
            var v = nm && nm.match(/\[VS8\]/i);
            sprVS8.set(this, { nm: nm, v: v });
            return v;
        };
    }

    // Game_System.getEventIconData: cache the resolved entry per character object.
    if (typeof GS.getEventIconData === 'function') {
        var iconCache = new WeakMap();
        GS.getEventIconData = function (ch) {
            if (this._EventIcons === undefined) this.initEventsMoveCore();
            if (!ch) return null;
            if (ch === $gamePlayer) return this._EventIcons['Player'];
            var icons = this._EventIcons;
            var e = iconCache.get(ch);
            // icons[e.key] === e.entry: setEventIconData stores a new object and
            // deleteIconsOnEventsDataKey removes the entry, so the cached one is
            // only reused while it is still the stored one.
            if (e !== undefined && e.icons === icons && e.mapId === ch._mapId && e.eventId === ch._eventId &&
                icons[e.key] === e.entry) return e.entry;
            var key = 'Map' + ch._mapId + '-Event' + ch._eventId;
            var entry = icons[key];
            if (!entry) {
                var ic = V.Settings.Icon;
                entry = icons[key] = { iconIndex: 0, bufferX: ic.BufferX, bufferY: ic.BufferY, blendMode: ic.BlendMode };
            }
            iconCache.set(ch, { icons: icons, mapId: ch._mapId, eventId: ch._eventId, key: key, entry: entry });
            return entry;
        };
        on.push('evicon');
    }
    // Game_System.isAllowEventAutoMovement: skip the two lazy-init checks per call.
    if (typeof GS.isAllowEventAutoMovement === 'function') {
        var origAllowAuto = GS.isAllowEventAutoMovement;
        GS.isAllowEventAutoMovement = function () {
            var s = this._EventsMoveCoreSettings;
            if (s === undefined || s.EventAutoMovement === undefined) return origAllowAuto.call(this);
            return s.EventAutoMovement;
        };
    }

    // Game_Map.isEventRunning (round 6): the stock isAnyEventStarting() allocates
    // a closure per call and was being scanned 66x a frame on map 1 — and the
    // core fast path never installed because the source still carries the stock
    // events().some( body. Install the allocation-free scan that reads _starting
    // directly, and memoize the result for the rest of the frame
    // (Graphics.frameCount increments once at the top of SceneManager.updateMain).
    // The memo is cleared whenever any event's start() runs (the only place
    // _starting flips true) and validated against the events array identity
    // (Game_Map.setup replaces it).
    // Only while isEventRunning/isAnyEventStarting are the stock bodies (no
    // plugin wraps them), and the memo is also dropped when clearStartingFlag
    // runs (setupPage on a page change or erase), so a flag that goes back to
    // false within the frame is seen at once, like the stock scan.
    if (typeof GM.isEventRunning === 'function' &&
        srcz(GM.isEventRunning) === 'function(){returnthis._interpreter.isRunning()||this.isAnyEventStarting();}' &&
        srcz(GM.isAnyEventStarting) === 'function(){returnthis.events().some(event=>event.isStarting());}' &&
        typeof Game_Event !== 'undefined' &&
        srcz(Game_Event.prototype.clearStartingFlag) === 'function(){this._starting=false;}') {
        var ierFrame = -1, ierArr = null, ierVal = false;
        var stFn = (typeof Game_Event !== 'undefined' && Game_Event.prototype.isStarting) || null;
        var stStock = !!(stFn && hasTok(stFn, 'returnthis._starting;'));
        GM.isAnyEventStarting = function () {
            var evs = this._events;
            for (var i = 0, n = evs.length; i < n; i++) {
                var ev = evs[i];
                if (ev && (stStock ? ev._starting : ev.isStarting())) return true;
            }
            return false;
        };
        GM.isEventRunning = function () {
            if (this._interpreter.isRunning()) return true;
            var fr = (typeof Graphics !== 'undefined') ? Graphics.frameCount : -1;
            if (fr !== -1 && fr === ierFrame && this._events === ierArr) return ierVal;
            ierVal = this.isAnyEventStarting();
            if (fr !== -1) { ierFrame = fr; ierArr = this._events; }
            return ierVal;
        };
        if (typeof Game_Event !== 'undefined' && typeof Game_Event.prototype.start === 'function') {
            var ierPrevStart = Game_Event.prototype.start;
            Game_Event.prototype.start = function () {
                ierFrame = -1;
                return ierPrevStart.apply(this, arguments);
            };
        }
        var ierPrevClear = Game_Event.prototype.clearStartingFlag;
        Game_Event.prototype.clearStartingFlag = function () {
            ierFrame = -1;
            return ierPrevClear.apply(this, arguments);
        };
        on.push('isEventRunning');
    }

    // Game_CharacterBase.update: updateScaleBase + stock + updatePose, with the
    // stock body (and updateAnimation -> updateAnimationCount -> animationWait,
    // whose callees stay polymorphic via this.updatePattern/hasStepAnime/pattern/
    // realMoveSpeed) inlined.
    // The stock body runs updateStop() and then checks jumping/moving again:
    // a move route or autonomous movement started inside updateStop (stock
    // Game_Character/Game_Event.updateStop) begins moving in the same frame.
    // Only inlined while the saved original is that stock body.
    var gcbUpdStock = hasTok(V.Game_CharacterBase_update,
        'if(this.isStopping()){this.updateStop();}if(this.isJumping()){this.updateJump();}elseif(this.isMoving()){this.updateMove();}this.updateAnimation();');
    if (typeof GCB.update === 'function' && GCB.update !== V.Game_CharacterBase_update && gcbUpdStock &&
        srcz(GCB.isStopping) === 'function(){return!this.isMoving()&&!this.isJumping();}' &&
        srcz(GCB.isMoving) === 'function(){returnthis._realX!==this._x||this._realY!==this._y;}' &&
        srcz(GCB.isJumping) === 'function(){returnthis._jumpCount>0;}' &&
        srcz(GCB.updateAnimation) === 'function(){this.updateAnimationCount();if(this._animationCount>=this.animationWait()){this.updatePattern();this._animationCount=0;}}' &&
        srcz(GCB.updateAnimationCount) === 'function(){if(this.isMoving()&&this.hasWalkAnime()){this._animationCount+=1.5;}elseif(this.hasStepAnime()||!this.isOriginalPattern()){this._animationCount++;}}' &&
        srcz(GCB.animationWait) === 'function(){return(9-this.realMoveSpeed())*3;}' &&
        srcz(GCB.hasWalkAnime) === 'function(){returnthis._walkAnime;}' &&
        srcz(GCB.isOriginalPattern) === 'function(){returnthis.pattern()===1;}') {
        GCB.update = function () {
            var sx = this._scaleBaseX;
            this._scaleX = sx == null ? 1 : sx;
            var sy = this._scaleBaseY;
            this._scaleY = sy == null ? 1 : sy;
            if (!(this._jumpCount > 0) && this._realX === this._x && this._realY === this._y) this.updateStop();
            if (this._jumpCount > 0) {
                this.updateJump();
            } else if (this._realX !== this._x || this._realY !== this._y) {
                this.updateMove();
            }
            // stock updateAnimation inlined
            if ((this._realX !== this._x || this._realY !== this._y) && this._walkAnime) this._animationCount += 1.5;
            else if (this.hasStepAnime() || this.pattern() !== 1) this._animationCount++;
            if (this._animationCount >= (9 - this.realMoveSpeed()) * 3) {
                this.updatePattern();
                this._animationCount = 0;
            }
            // VisuMZ updatePose
            var pd = this._poseDuration;
            if (pd) {
                if (pd > 0) {
                    pd--;
                    this._poseDuration = pd;
                    if (pd <= 0 && this._pose !== 'ZZZ' && typeof this.clearPose === 'function') this.clearPose();
                }
            } else {
                this._poseDuration = 0;
            }
        };
        on.push('update');
    }

    // hasStepAnime: the pose is undefined for almost every character; check it
    // first and only then the VS8 regex wrapper, then the stock _stepAnime.
    if (typeof GCB.hasStepAnime === 'function' && GCB.hasStepAnime !== V.Game_CharacterBase_hasStepAnime && hasTok(V.Game_CharacterBase_hasStepAnime, 'returnthis._stepAnime;')) {
        GCB.hasStepAnime = function () {
            var p = this._pose;
            if (p && this.isSpriteVS8dir() && String(p).toUpperCase().trim() === 'ZZZ') return true;
            return this._stepAnime;
        };
    }

    // pattern: with no pose the wrapper only decodes around the stock return.
    if (typeof GCB.pattern === 'function' && GCB.pattern !== V.Game_CharacterBase_pattern && hasTok(V.Game_CharacterBase_pattern, 'returnthis._pattern<3?this._pattern:1;')) {
        var origPattern = GCB.pattern;
        GCB.pattern = function () {
            if (!this._pose) return this._pattern < 3 ? this._pattern : 1;
            return origPattern.call(this);
        };
    }

    // updatePattern: updatePatternEventsMoveCore is a no-op unless a custom
    // _stepPattern string is set; inline the stock body for that case.
    if (typeof GCB.updatePattern === 'function' && GCB.updatePattern !== V.Game_CharacterBase_updatePattern && hasTok(V.Game_CharacterBase_updatePattern, 'this._pattern=(this._pattern+1)%this.maxPattern();')) {
        var origUpdatePattern = GCB.updatePattern;
        GCB.updatePattern = function () {
            if (this._patternLocked) return;
            if (this._stepPattern == null) {
                if (!this.hasStepAnime() && this._stopCount > 0) this.resetPattern();
                else this._pattern = (this._pattern + 1) % this.maxPattern();
                return;
            }
            return origUpdatePattern.call(this);
        };
    }

    // isDashing / realMoveSpeed: the settings are baked in at install.
    if (typeof GCB.isDashing === 'function' && GCB.isDashing !== V.Game_CharacterBase_isDashing) {
        GCB.isDashing = function () {
            if (!allowLadderDash && $gameMap.isLadder(this._x, this._y)) return false;
            if (this._forceDashing) return true;
            return false;
        };
    }
    if (typeof GP.isDashing === 'function' && GP.isDashing !== V.Game_Player_isDashing && typeof V.Game_Player_isDashing === 'function') {
        var NS_GPdash = V.Game_Player_isDashing;
        GP.isDashing = function () {
            if (!allowLadderDash && $gameMap.isLadder(this._x, this._y)) return false;
            if (this._forceDashing) return true;
            return NS_GPdash.call(this);
        };
    }
    if (typeof GCB.realMoveSpeed === 'function' && GCB.realMoveSpeed !== V.Game_CharacterBase_realMoveSpeed) {
        var NS_GCBrms = V.Game_CharacterBase_realMoveSpeed;
        GCB.realMoveSpeed = function () {
            var m = this._moveSpeed;
            if (this.isDashing()) {
                if (dashModifier !== undefined) m += dashModifier;
                else if (typeof NS_GCBrms === 'function') m += NS_GCBrms.call(this) - this._moveSpeed;
            }
            if (slowerSpeed) {
                var d = this._lastMovedDirection;
                if (d === 1 || d === 3 || d === 7 || d === 9) m *= diagMul;
            }
            return m;
        };
        // Game_Player repeats the same wrapper body.
        if (GP.hasOwnProperty('realMoveSpeed')) GP.realMoveSpeed = GCB.realMoveSpeed;
        on.push('moveSpeed');
    }
    // Game_Event.realMoveSpeed: synched-event delegation, then Game_Character's.
    if (GE.hasOwnProperty('realMoveSpeed') && typeof VisuMZ.GetMoveSynchTarget === 'function') {
        GE.realMoveSpeed = function () {
            var t = this.moveSynchTarget();
            if (t >= 0) {
                var target = VisuMZ.GetMoveSynchTarget(t);
                if (target) return target.realMoveSpeed();
            }
            return Game_Character.prototype.realMoveSpeed.call(this);
        };
    }

    // Game_Event.isPreventSelfMovement + updateSelfMovement.
    if (GE.hasOwnProperty('isPreventSelfMovement')) {
        GE.isPreventSelfMovement = function () {
            if (stopOnEvent && $gameMap.isEventRunning()) return true;
            if (stopOnMsg && $gameMessage.isBusy()) return true;
            if (!$gameSystem.isAllowEventAutoMovement()) return true;
            if (this.moveSynchTarget() >= 0) return true;
            if (!SceneManager._scene._active) return true;
            return false;
        };
        on.push('preventMove');
    }
    if (typeof GE.updateSelfMovement === 'function' && GE.updateSelfMovement !== V.Game_Event_updateSelfMovement) {
        var NS_GEusm = V.Game_Event_updateSelfMovement;
        GE.updateSelfMovement = function () {
            if (this.isPreventSelfMovement()) return;
            NS_GEusm.call(this);
            if (this.isMoving()) VisuMZ.MoveAllSynchTargets(this._eventId);
        };
    }
    // Game_Event.update: hoist Utils.isMobileDevice() and inline updateSaveEventLocation.
    if (typeof GE.update === 'function' && GE.update !== V.Game_Event_update) {
        var NS_GEupd = V.Game_Event_update;
        GE.update = function () {
            NS_GEupd.call(this);
            if (!mobileDevice && this._requestSaveEventLocation) this.processSaveEventLocation();
        };
        on.push('eventUpdate');
    }
    // Game_Event.isNearTheScreen: skip the decode dance of the wrapper.
    if (GE.hasOwnProperty('isNearTheScreen')) {
        var charNear = Game_Character.prototype.isNearTheScreen;
        GE.isNearTheScreen = function () {
            if (this._alwaysUpdateMove) return true;
            return charNear.call(this);
        };
    }

    // Sprite_Character.update: the plugin's Sprite_Character_update + the seven
    // updateEventsAndMovementCore sub-updates, with updateVisibility /
    // isEventsMoveCoreInvisible / getEventIconIndex inlined and the sub-updates
    // guarded (most have nothing to do: no _shadowSprite, no icon, no _customZ).
    // Round 7 inlines the stock MZ bodies below; install only while they
    // (and the getters it reads as fields) are still stock.
    var scStock = srcz(V.Sprite_Character_update) === 'function(){Sprite.prototype.update.call(this);this.updateBitmap();this.updateFrame();this.updatePosition();this.updateOther();this.updateVisibility();}' &&
        srcz(Sprite.prototype.update) === 'function(){for(constchildofthis.children){if(child.update){child.update();}}}' &&
        srcz(Sprite.prototype.updateVisibility) === 'function(){this.visible=!this._hidden;}' &&
        allStock(SC, {
            updateBitmap: 'function(){if(this.isImageChanged()){this._tilesetId=$gameMap.tilesetId();this._tileId=this._character.tileId();this._characterName=this._character.characterName();this._characterIndex=this._character.characterIndex();if(this._tileId>0){this.setTileBitmap();}else{this.setCharacterBitmap();}}}',
            isImageChanged: 'function(){return(this._tilesetId!==$gameMap.tilesetId()||this._tileId!==this._character.tileId()||this._characterName!==this._character.characterName()||this._characterIndex!==this._character.characterIndex());}',
            updateFrame: 'function(){if(this._tileId>0){this.updateTileFrame();}else{this.updateCharacterFrame();}}',
            updateTileFrame: 'function(){consttileId=this._tileId;constpw=this.patternWidth();constph=this.patternHeight();constsx=((Math.floor(tileId/128)%2)*8+(tileId%8))*pw;constsy=(Math.floor((tileId%256)/8)%16)*ph;this.setFrame(sx,sy,pw,ph);}',
            updateCharacterFrame: 'function(){constpw=this.patternWidth();constph=this.patternHeight();constsx=(this.characterBlockX()+this.characterPatternX())*pw;constsy=(this.characterBlockY()+this.characterPatternY())*ph;this.updateHalfBodySprites();if(this._bushDepth>0){constd=this._bushDepth;this._upperBody.setFrame(sx,sy,pw,ph-d);this._lowerBody.setFrame(sx,sy+ph-d,pw,d);this.setFrame(sx,sy,0,ph);}else{this.setFrame(sx,sy,pw,ph);}}',
            updatePosition: 'function(){this.x=this._character.screenX();this.y=this._character.screenY();this.z=this._character.screenZ();}',
            updateOther: 'function(){this.opacity=this._character.opacity();this.blendMode=this._character.blendMode();this._bushDepth=this._character.bushDepth();}',
            patternWidth: 'function(){if(this._tileId>0){return$gameMap.tileWidth();}elseif(this._isBigCharacter){returnthis.bitmap.width/3;}else{returnthis.bitmap.width/12;}}',
            patternHeight: 'function(){if(this._tileId>0){return$gameMap.tileHeight();}elseif(this._isBigCharacter){returnthis.bitmap.height/4;}else{returnthis.bitmap.height/8;}}',
            characterBlockX: 'function(){if(this._isBigCharacter){return0;}else{constindex=this._character.characterIndex();return(index%4)*3;}}',
            characterBlockY: 'function(){if(this._isBigCharacter){return0;}else{constindex=this._character.characterIndex();returnMath.floor(index/4)*4;}}',
            characterPatternX: 'function(){returnthis._character.pattern();}'
        }) &&
        srcz(GCB.screenZ) === 'function(){returnthis._priorityType*2+1;}' &&
        srcz(GCB.blendMode) === 'function(){returnthis._blendMode;}' &&
        noOwnOverride([Game_Character.prototype, GP, GE,
                       typeof Game_Follower !== 'undefined' ? Game_Follower.prototype : null,
                       typeof Game_Vehicle !== 'undefined' ? Game_Vehicle.prototype : null], ['screenZ', 'blendMode']);
    if (typeof SC.update === 'function' && SC.update !== V.Sprite_Character_update && scStock) {
        // Round 7: single-pass fast path — inlines updateBitmap (isImageChanged),
        // updateFrame (tile/character frame math), updatePosition/updateOther
        // (stock getters), updateVisibility (a one-liner; spriteUpdateVis was
        // `this.visible = !this._hidden`) and guards every PIXI property write;
        // the scale/tilt/shadow/icon/customZ/mirror/attach sequence is preserved
        // exactly from round 2.
        SC.update = function () {
            Sprite.prototype.update.call(this);
            var ch = this._character;
            // updateBitmap (inlined isImageChanged)
            if (this._tilesetId !== $gameMap.tilesetId() || this._tileId !== ch.tileId() ||
                this._characterName !== ch.characterName() || this._characterIndex !== ch.characterIndex()) {
                this._tilesetId = $gameMap.tilesetId();
                this._tileId = ch.tileId();
                this._characterName = ch.characterName();
                this._characterIndex = ch.characterIndex();
                if (this._tileId > 0) this.setTileBitmap(); else this.setCharacterBitmap();
            }
            // updateFrame (tile frame path + character frame path)
            if (this._tileId > 0) {
                var tid = this._tileId;
                var tw = $gameMap.tileWidth(), th = $gameMap.tileHeight();
                this.setFrame(((Math.floor(tid / 128) % 2) * 8 + (tid % 8)) * tw,
                    (Math.floor((tid % 256) / 8) % 16) * th, tw, th);
            } else {
                var bmp = this.bitmap;
                var big = this._isBigCharacter;
                var fpw = big ? bmp.width / 3 : bmp.width / 12;
                var fph = big ? bmp.height / 4 : bmp.height / 8;
                var fbx = 0, fby = 0;
                if (!big) {
                    var fci = ch.characterIndex();
                    fbx = (fci % 4) * 3;
                    fby = Math.floor(fci / 4) * 4;
                }
                var fsx = (fbx + ch.pattern()) * fpw;
                var fsy = (fby + this.characterPatternY()) * fph;
                if (this._bushDepth > 0) {
                    this.updateHalfBodySprites();
                    var fbd = this._bushDepth;
                    this._upperBody.setFrame(fsx, fsy, fpw, fph - fbd);
                    this._lowerBody.setFrame(fsx, fsy + fph - fbd, fpw, fbd);
                    this.setFrame(fsx, fsy, 0, fph);
                } else {
                    if (this._upperBody) {
                        this._upperBody.visible = false;
                        this._lowerBody.visible = false;
                    }
                    this.setFrame(fsx, fsy, fpw, fph);
                }
            }
            // updatePosition / updateOther (stock getters inlined)
            var spx = ch.screenX(), spy = ch.screenY();
            var spz = ch._priorityType * 2 + 1;
            if (this.x !== spx) this.x = spx;
            if (this.y !== spy) this.y = spy;
            if (this.z !== spz) this.z = spz;
            var op = ch.opacity();
            if (this.opacity !== op) this.opacity = op;
            var bm = ch._blendMode;
            if (this.blendMode !== bm) this.blendMode = bm;
            this._bushDepth = ch.bushDepth();
            // updateVisibility (stock one-liner + EM icon/attach check)
            this.visible = !this._hidden;
            var iconIdx = 0;
            if (ch && !ch._erased) {
                var d = ch.getEventIconData();
                iconIdx = d ? (d.iconIndex || 0) : 0;
            }
            if (iconIdx <= 0 && !(ch && ch.attachPictureFilename() !== '')) {
                if (this.isEmptyCharacter() || (ch && ch.isTransparent())) this.visible = false;
            }
            // updateEventsAndMovementCore: scaleBase, tilt, shadow, icon, customZ, mirror, attach
            if (ch) {
                var s = ch._scaleX, s2 = ch._scaleY;
                var scx = s == null ? 1 : s, scy = s2 == null ? 1 : s2;
                if (this.scale.x !== scx) this.scale.x = scx;
                if (this.scale.y !== scy) this.scale.y = scy;
            }
            if (tiltOn) this.updateTilt();
            if (this._shadowSprite) this.updateShadow();
            if (this._eventIconSprite) this.updateEventIconSprite();
            if (ch) {
                var cz = ch._customZ;
                if (cz !== undefined && cz !== false) this.updateEventCustomZ();
                var mscx = Math.abs(this.scale.x) * (ch._mirrorSprite ? -1 : 1);
                if (this.scale.x !== mscx) this.scale.x = mscx;
            }
            if (this._attachPictureSprite) this.updateAttachPictureSprite();
        };
        on.push('spriteUpdate');
    }

    // Sprite_Character.updateShadow: the plugin's shadow pass, with shadowX /
    // shadowY / isShadowVisible / isShadowShrink folded in (they were four
    // helper calls per sprite per frame around these same field reads).
    if (typeof SC.updateShadow === 'function') {
        SC.updateShadow = function () {
            var sh = this._shadowSprite;
            if (!sh) return;
            var ch = this._character;
            sh.x = ch.screenX();
            var th = $gameMap.tileHeight();
            sh.y = Math.floor(ch.scrolledY() * th + th);
            sh.opacity = this.opacity;
            sh.visible = !(ch.isTile() || ch._isObjectCharacter || ch._characterName === '' ||
                ch.constructor === Game_Vehicle || ch.isTransparent());
            sh._hidden = this._hidden;
            var sc = sh.scale;
            if (ch.isOnLadder() || (ch.constructor === Game_Player && ch.isInVehicle())) {
                sc.x = Math.max(0, sc.x - 0.1);
                sc.y = Math.max(0, sc.y - 0.1);
            } else {
                var tsx = this.scale.x;
                var tsy = this.scale.y;
                if (sc.x !== tsx) {
                    if (sc.x > tsx) sc.x = Math.min(sc.x + 0.1, tsx);
                    if (sc.x < tsx) sc.x = Math.max(sc.x - 0.1, tsx);
                }
                if (sc.y !== tsy) {
                    if (sc.y > tsy) sc.y = Math.min(sc.y + 0.1, tsy);
                    if (sc.y < tsy) sc.y = Math.max(sc.y - 0.1, tsy);
                }
            }
        };
        on.push('shadow');
    }

    // Sprite_Character.updateTilt: same arithmetic as the plugin's helper chain
    // (isAllowCharacterTilt -> isDashingAndMoving / isOnLadder / isPosing /
    // getEventIconIndex), with the settings baked in and the int[] includes()
    // arrays replaced by compares.
    if (typeof SC.updateTilt === 'function') {
        var tiltByPattern = [-tiltVert, 0, tiltVert];
        SC.updateTilt = function () {
            if (!tiltOn) return;
            var a = 0;
            var ch = this._character;
            if (ch && !this._dragonbones && ch.isDashing() && ch._stopCount === 0 &&
                !$gameMap.isLadder(ch._x, ch._y) && !(ch.isSpriteVS8dir() && ch._pose)) {
                var ok = true;
                if (!ch._erased) {
                    var d = ch.getEventIconData();
                    if (d && (d.iconIndex || 0) > 0) ok = false;
                }
                if (ok) {
                    var dir = ch.direction();
                    if (dir === 1 || dir === 4 || dir === 7) a = tiltLeft;
                    else if (dir === 3 || dir === 6 || dir === 9) a = tiltRight;
                    else if (dir === 2 || dir === 8) a = tiltByPattern[ch.pattern()];
                    if (this._reflection) a *= -1;
                }
            }
            if (this.rotation !== a) this.rotation = a;
        };
        on.push('tilt');
    }

    // Sprite_Character.updateAttachPictureSprite: needsAttachPictureUpdate's
    // three field compares and attachPictureOffsetX / Y / BlendMode folded in
    // (each of them called attachPictureSettings() again).
    if (typeof SC.updateAttachPictureSprite === 'function') {
        var origSetupAttach = SC.setupAttachPictureBitmap;
        SC.updateAttachPictureSprite = function () {
            var spr = this._attachPictureSprite;
            if (!spr) return;
            var ch = this._character;
            if (!ch) return;
            var st = ch._attachPicture;
            if (st === undefined && typeof ch.attachPictureSettings === 'function') st = ch.attachPictureSettings();
            if (st && (this._lastAttachPictureFilename !== st.filename ||
                this._lastAttachPictureMaxSize !== st.maxSize ||
                this._lastAttachPictureScale !== st.scale)) {
                if (typeof origSetupAttach === 'function') origSetupAttach.call(this);
                if (ch._attachPicture !== undefined) st = ch._attachPicture;
            }
            if (st) {
                spr.x = st.offsetX == null ? 0 : st.offsetX;
                spr.y = st.offsetY == null ? 0 : st.offsetY;
                spr.blendMode = st.blendMode == null ? 0 : st.blendMode;
            }
        };
        on.push('attach');
    }

    // Round 7: the two per-sprite-per-frame EM wrappers still paying the decode
    // table: getEventIconData ($gameSystem.getEventIconData(this)) and
    // attachPictureFilename (this.attachPictureSettings().filename ?? '').
    if (typeof GCB.getEventIconData === 'function' && typeof Game_System !== 'undefined' &&
        Game_System.prototype && typeof Game_System.prototype.getEventIconData === 'function') {
        GCB.getEventIconData = function () {
            return $gameSystem.getEventIconData(this);
        };
        on.push('evIconData');
    }
    if (typeof GCB.attachPictureFilename === 'function' && typeof GCB.attachPictureSettings === 'function') {
        GCB.attachPictureFilename = function () {
            var st = this.attachPictureSettings();
            var f = st.filename;
            return f == null ? '' : f;
        };
        on.push('attachName');
    }

    // Game_CharacterBase.screenX/screenY: the plugin's wrappers add
    // _spriteOffsetX/Y to the stock formulas; fold the wrapper away.
    if (typeof GCB.screenX === 'function' && GCB.screenX !== V.Game_CharacterBase_screenX &&
        hasTok(V.Game_CharacterBase_screenX, 'Math.floor(this.scrolledX()*tw+tw/2)')) {
        GCB.screenX = function () {
            var tw = $gameMap.tileWidth();
            return Math.floor(this.scrolledX() * tw + tw / 2) + (this._spriteOffsetX || 0);
        };
        on.push('screenX');
    }
    if (typeof GCB.screenY === 'function' && GCB.screenY !== V.Game_CharacterBase_screenY &&
        hasTok(V.Game_CharacterBase_screenY, 'this.scrolledY()*th+th-this.shiftY()-this.jumpHeight()')) {
        GCB.screenY = function () {
            var th = $gameMap.tileHeight();
            return Math.floor(this.scrolledY() * th + th - this.shiftY() - this.jumpHeight()) + (this._spriteOffsetY || 0);
        };
        on.push('screenY');
    }

    // Game_Event.checkEventTriggerAuto / updateParallel: literal wrappers.
    if (typeof GE.checkEventTriggerAuto === 'function' && typeof V.Game_Event_checkEventTriggerAuto === 'function' &&
        GE.checkEventTriggerAuto !== V.Game_Event_checkEventTriggerAuto) {
        var NS_checkAuto = V.Game_Event_checkEventTriggerAuto;
        GE.checkEventTriggerAuto = function () {
            if (this._trigger !== 3) return;
            if (this._activationProximityAutoTriggerBypass) return;
            if (!this.checkRegionEventTrigger(false)) return;
            if (!this.checkActivationProximity(false)) return;
            NS_checkAuto.call(this);
        };
        on.push('triggerAuto');
    }
    if (typeof GE.updateParallel === 'function' && typeof V.Game_Event_updateParallel === 'function' &&
        GE.updateParallel !== V.Game_Event_updateParallel) {
        var NS_updateParallel = V.Game_Event_updateParallel;
        GE.updateParallel = function () {
            if (!this._interpreter) return;
            if (!this.checkRegionEventTrigger(true)) return;
            if (!this.checkActivationProximity(true)) return;
            NS_updateParallel.call(this);
        };
        on.push('parallel');
    }

    // Game_Map.update: inline updatePeriodicRefresh (60-tick timer) around the
    // stock Game_Map_update, so the wrapper's decode dance is skipped.
    if (typeof GM.update === 'function' && typeof V.Game_Map_update === 'function' &&
        GM.update !== V.Game_Map_update) {
        var NS_GMupdate = V.Game_Map_update;
        GM.update = function (delta) {
            if (this._needsPeriodicRefresh) {
                if (!this._periodicRefreshTimer) this._periodicRefreshTimer = 60;
                this._periodicRefreshTimer--;
                if (this._periodicRefreshTimer <= 0) {
                    this.requestRefresh();
                    this._periodicRefreshTimer = 60;
                }
            }
            NS_GMupdate.call(this, delta);
        };
        on.push('mapUpdate');
    }

    // -- round 3: the remaining hot EventsMoveCore wrappers that the sprite /
    // frame path calls every tick and that still pay the obfuscated string-table
    // cost per call: direction, characterIndex, characterPatternY (frame path),
    // opacity, bushDepth, isTransparent, shiftY (Sprite_Character.updateOther /
    // updatePosition). Same semantics as the plugin (deobf'd); the stock tail
    // is inlined only when the plugin's saved original matches the token.
    if (typeof GCB.direction === 'function' && typeof V.Game_CharacterBase_direction === 'function' &&
        GCB.direction !== V.Game_CharacterBase_direction) {
        var NS_direction = V.Game_CharacterBase_direction;
        var dirStock = hasTok(NS_direction, 'returnthis._direction;');
        GCB.direction = function () {
            if (!$dataMap) return this._direction || 2;
            if (this.isOnLadder() && !(this._jumpCount > 0)) {
                if (this.isSpriteVS8dir()) return this.directionOnLadderSpriteVS8dir();
                return 8;
            }
            if (this._pose && this.isSpriteVS8dir()) return this.getPosingCharacterDirection();
            return dirStock ? this._direction : NS_direction.call(this);
        };
        on.push('direction');
    }
    if (typeof GCB.characterIndex === 'function' && typeof V.Game_CharacterBase_characterIndex === 'function' &&
        GCB.characterIndex !== V.Game_CharacterBase_characterIndex) {
        var NS_charIndex = V.Game_CharacterBase_characterIndex;
        var charIndexStock = hasTok(NS_charIndex, 'returnthis._characterIndex;');
        GCB.characterIndex = function () {
            if (this.isSpriteVS8dir()) return this.characterIndexVS8();
            return charIndexStock ? this._characterIndex : NS_charIndex.call(this);
        };
        on.push('charIndex');
    }
    if (typeof SC.characterPatternY === 'function' && typeof SC.characterPatternYVS8 === 'function' &&
        typeof SC.characterPatternYBasic === 'function') {
        SC.characterPatternY = function () {
            if (this.isSpriteVS8dir()) return this.characterPatternYVS8();
            var ch = this._character;
            var d = ch.direction();
            if (ch._mirrorSprite) {
                if (d === 4) d = 6;
                else if (d === 6) d = 4;
            }
            return (d - 2) / 2;
        };
        on.push('patY');
    }
    if (typeof GCB.opacity === 'function' && typeof V.Game_CharacterBase_opacity === 'function' &&
        GCB.opacity !== V.Game_CharacterBase_opacity) {
        var NS_opacity = V.Game_CharacterBase_opacity;
        var opStock = hasTok(NS_opacity, 'returnthis._opacity;');
        var amsRaw = typeof GCB.adjustMoveSynchOpacityDelta === 'function' ?
            String(GCB.adjustMoveSynchOpacityDelta).replace(/\s+/g, '') : '';
        var amsIdent = /^function\(([A-Za-z0-9_$]+)\)\{return\1;\}$/.test(amsRaw);
        GCB.opacity = function () {
            var v = opStock ? this._opacity : NS_opacity.call(this);
            return amsIdent ? v : this.adjustMoveSynchOpacityDelta(v);
        };
        on.push('opacity');
    }
    if (typeof GCB.bushDepth === 'function' && typeof V.Game_CharacterBase_bushDepth === 'function' &&
        GCB.bushDepth !== V.Game_CharacterBase_bushDepth) {
        var NS_bushDepth = V.Game_CharacterBase_bushDepth;
        var bushStock = hasTok(NS_bushDepth, 'returnthis._bushDepth;');
        GCB.bushDepth = function () {
            var v = bushStock ? this._bushDepth : NS_bushDepth.call(this);
            if (this._scaleY !== undefined) v /= Math.max(this._scaleY, 0.00001);
            return Math.floor(v);
        };
        on.push('bushDepth');
    }
    if (typeof GCB.isTransparent === 'function' && typeof V.Game_CharacterBase_isTransparent === 'function' &&
        GCB.isTransparent !== V.Game_CharacterBase_isTransparent) {
        var NS_isTransparent = V.Game_CharacterBase_isTransparent;
        GCB.isTransparent = function () {
            if (this === $gamePlayer) {
                if ($gameMap.isPlayerForceShown()) return false;
                if ($gameMap.isPlayerForceHidden()) return true;
            }
            return NS_isTransparent.call(this);
        };
        on.push('isTransparent');
    }
    if (typeof GCB.shiftY === 'function' && !V.Game_CharacterBase_shiftY) {
        GCB.shiftY = function () {
            var v = this.isObjectCharacter() ? 0 : -Game_CharacterBase.DEFAULT_SHIFT_Y;
            if (this._scaleY) v *= this._scaleY;
            return Math.round(v);
        };
        on.push('shiftY');
    }

    // -- round 4: VisuMZ MessageCore Sprite_Picture chain. This game keeps 100
    // Sprite_Picture sprites alive (all hidden on most maps; 3 visible big ones
    // on picture-heavy maps), and every one runs the obfuscated MessageCore
    // update chain every frame: Sprite_Clickable.update -> updateBitmap ->
    // createPictureText -> updatePictureText (resize/anchor/draw/attach with a
    // 9-zone text diff) plus unguarded PIXI scale/position/anchor/tone/rotation
    // sets. Fuse the chain in plain JS with change-guards (semantics mirror the
    // deobf'd plugin code).
    var SPicP = (typeof Sprite_Picture !== 'undefined' && Sprite_Picture.prototype) || null;
    // The fused chain = stock Sprite_Clickable/Sprite_Picture bodies + MessageCore's
    // updateBitmap/update wrappers + CoreEngine's updateOrigin anchor branch (+
    // VNPictureBusts' fidget branch): install only while each saved original
    // and each replaced helper is still that stock body.
    var VZp = (typeof VisuMZ !== 'undefined') ? VisuMZ : null;
    var spChainOk = !!(SPicP && VZp && VZp.MessageCore && VZp.CoreEngine &&
        srcz(VZp.MessageCore.Sprite_Picture_update) === 'function(){Sprite_Clickable.prototype.update.call(this);this.updateBitmap();if(this.visible){this.updateOrigin();this.updatePosition();this.updateScale();this.updateTone();this.updateOther();}}' &&
        srcz(VZp.MessageCore.Sprite_Picture_updateBitmap) === 'function(){constpicture=this.picture();if(picture){constpictureName=picture.name();if(this._pictureName!==pictureName){this._pictureName=pictureName;this.loadBitmap();}this.visible=true;}else{this._pictureName="";this.bitmap=null;this.visible=false;}}' &&
        srcz(VZp.CoreEngine.Sprite_Picture_updateOrigin) === 'function(){constpicture=this.picture();if(picture.origin()===0){this.anchor.x=0;this.anchor.y=0;}else{this.anchor.x=0.5;this.anchor.y=0.5;}}' &&
        typeof Sprite_Clickable !== 'undefined' &&
        allStock(Sprite_Clickable.prototype, {
            update: 'function(){Sprite.prototype.update.call(this);this.processTouch();}',
            isClickEnabled: 'function(){returnthis.worldVisible;}'
        }) &&
        srcz(Sprite.prototype.update) === 'function(){for(constchildofthis.children){if(child.update){child.update();}}}' &&
        allStock(SPicP, {
            updateScale: 'function(){constpicture=this.picture();this.scale.x=picture.scaleX()/100;this.scale.y=picture.scaleY()/100;}',
            updateTone: 'function(){constpicture=this.picture();if(picture.tone()){this.setColorTone(picture.tone());}else{this.setColorTone([0,0,0,0]);}}',
            updateOther: 'function(){constpicture=this.picture();this.opacity=picture.opacity();this.blendMode=picture.blendMode();this.rotation=(picture.angle()*Math.PI)/180;}'
        }) &&
        (typeof SPicP.updatePositionVnFidgeting !== 'function' ||
         (VZp.VNPictureBusts && srcz(VZp.VNPictureBusts.Sprite_Picture_updatePosition) ===
            'function(){constpicture=this.picture();this.x=Math.round(picture.x());this.y=Math.round(picture.y());}')));
    if (SPicP && spChainOk && typeof SPicP.createPictureText === 'function' &&
        typeof SPicP.updatePictureText === 'function' &&
        typeof SPicP.anyPictureTextChanges === 'function' &&
        typeof SPicP.drawPictureTextZone === 'function') {
        var PT_ZONES = ['upperleft', 'up', 'upperright', 'left', 'center', 'right', 'lowerleft', 'down', 'lowerright'];
        var PT_ZERO_TONE = [0, 0, 0, 0];
        SPicP.updateBitmap = function () {
            var pic = $gameScreen.picture(this._pictureId);
            if (pic) {
                var nm = pic.name();
                if (this._pictureName !== nm) { this._pictureName = nm; this.loadBitmap(); }
                this.visible = true;
            } else {
                if (this._pictureName !== '') this._pictureName = '';
                if (this.bitmap !== null) this.bitmap = null;
                this.visible = false;
            }
            // picture-text window is created lazily in updatePictureText only when text exists
        };
        SPicP.anyPictureTextChanges = function () {
            var gs = $gameScreen;
            var rf = gs._pictureTextRefresh;
            if (rf && rf.indexOf(this._pictureId) >= 0) return true;
            var map = gs._pictureText;
            if (map === undefined) { gs.clearAllPictureTexts(); map = gs._pictureText; }
            var realId = gs.realPictureId(this._pictureId);
            var data = map[realId] || (map[realId] = {});
            var cache = this._pictureTextCache || (this._pictureTextCache = {});
            for (var i = 0; i < 9; i++) {
                var z = PT_ZONES[i];
                var v = data[z] || '';
                if (cache[z] === v) continue;
                if (v === '' && cache[z] === undefined) continue;
                return true;
            }
            return false;
        };
        SPicP.updatePictureText = function () {
            if (!this.visible) return;
            var w = this._pictureTextWindow;
            if (!w) {
                if (!this.anyPictureTextChanges()) return;
                this.createPictureText();
                w = this._pictureTextWindow;
                if (!w) return;
            }
            if (w && (this._pictureTextWidth !== this.width || this._pictureTextHeight !== this.height)) {
                this._pictureTextWidth = this.width;
                this._pictureTextHeight = this.height;
                this._pictureTextCache = {};
                w.move(0, 0, this.width, this.height);
            }
            var s = this._pictureTextSprite;
            if (s && (s.anchor.x !== this.anchor.x || s.anchor.y !== this.anchor.y)) {
                s.anchor.x = this.anchor.x;
                s.anchor.y = this.anchor.y;
            }
            if (w && this.anyPictureTextChanges()) {
                w.createContents();
                for (var i = 0; i < 9; i++) this.drawPictureTextZone(PT_ZONES[i]);
            }
            if (w && s && s.bitmap !== w.contents) s.bitmap = w.contents;
        };
        SPicP.updateScale = function () {
            var pic = this.picture();
            var sx = pic.scaleX() / 100, sy = pic.scaleY() / 100;
            if (this.scale.x !== sx) this.scale.x = sx;
            if (this.scale.y !== sy) this.scale.y = sy;
        };
        SPicP.updateOther = function () {
            var pic = this.picture();
            var op = pic.opacity();
            if (this.opacity !== op) this.opacity = op;
            var bm = pic.blendMode();
            if (this.blendMode !== bm) this.blendMode = bm;
            var rot = (pic.angle() * Math.PI) / 180;
            if (this.rotation !== rot) this.rotation = rot;
        };
        SPicP.updateTone = function () {
            var tone = this.picture().tone();
            this.setColorTone(tone || PT_ZERO_TONE);
        };
        SPicP.updateOrigin = function () {
            var pic = this.picture();
            var an = (typeof pic.anchor === 'function') ? pic.anchor() : null;
            if (an) {
                if (this.anchor.x !== an.x) this.anchor.x = an.x;
                if (this.anchor.y !== an.y) this.anchor.y = an.y;
            } else {
                var a = pic.origin() === 0 ? 0 : 0.5;
                if (this.anchor.x !== a) this.anchor.x = a;
                if (this.anchor.y !== a) this.anchor.y = a;
            }
        };
        SPicP.update = function () {
            var ch = this.children, n = ch.length;
            for (var ci = 0; ci < n; ci++) {
                var c = ch[ci];
                if (c && c.update) c.update();
            }
            if (this.worldVisible) {
                if (this.processTouch) this.processTouch();
            } else {
                this._pressed = false;
                this._hovered = false;
            }
            this.updateBitmap();
            if (this.visible) {
                this.updateOrigin();
                this.updatePosition();
                this.updateScale();
                this.updateTone();
                this.updateOther();
            }
            this.updatePictureText();
        };
        if (typeof SPicP.updatePositionVnFidgeting === 'function') {
            SPicP.updatePosition = function () {
                var pic = this.picture();
                if (typeof pic.isVnPictureFidgeting === 'function' && pic.isVnPictureFidgeting()) {
                    this.updatePositionVnFidgeting();
                    return;
                }
                var x = Math.round(pic.x()), y = Math.round(pic.y());
                if (this.x !== x) this.x = x;
                if (this.y !== y) this.y = y;
            };
            on.push('spPos');
        }
        on.push('spChain');
    }

    // -- round 5: CoreEngine / MessageCore window update chain. Window_Base.update
    // (20 windows/frame) and Window_Scrollable.update (8 windows/frame) run through
    // obfuscated wrapper layers that decode string-table indices on every call, and
    // the scroll helpers touch PIXI transforms / allocate per frame. Fuse the whole
    // chain in plain JS (semantics from the deobf'd plugin bodies).
    var WBP = (typeof Window_Base !== 'undefined' && Window_Base.prototype) || null;
    // The fused body is stock Window_Base.update + CoreEngine's updateCoreEasing
    // + MessageCore's updateMove: require CoreEngine's saved original to be the
    // stock body and MessageCore's saved original to be a different (CoreEngine)
    // function, i.e. the chain the deobf'd plugins build.
    var VZw = (typeof VisuMZ !== 'undefined') ? VisuMZ : null;
    var wbChainOk = !!(VZw && VZw.CoreEngine && VZw.MessageCore &&
        srcz(VZw.CoreEngine.Window_Base_update) === 'function(){Window.prototype.update.call(this);this.updateTone();this.updateOpen();this.updateClose();this.updateBackgroundDimmer();}' &&
        typeof VZw.MessageCore.Window_Base_update === 'function' &&
        VZw.MessageCore.Window_Base_update !== VZw.CoreEngine.Window_Base_update);
    if (WBP && wbChainOk && typeof WBP.updateMove === 'function' && typeof WBP.updateCoreEasing === 'function' &&
        typeof WBP.updateBackgroundDimmer === 'function') {
        WBP.update = function () {
            Window.prototype.update.call(this);
            this.updateTone();
            this.updateOpen();
            this.updateClose();
            this.updateBackgroundDimmer();
            this.updateCoreEasing();
            this.updateMove();
        };
        on.push('wbUpd');
    }
    var WSP = (typeof Window_Scrollable !== 'undefined' && Window_Scrollable.prototype) || null;
    // The plain helpers below are the stock MZ bodies (isTouchedInsideFrame
    // without its two allocations); CoreEngine's wrapper adds updateScrollBars.
    var wsChainOk = !!(WSP && VZw && VZw.CoreEngine &&
        srcz(VZw.CoreEngine.Window_Scrollable_update) === 'function(){Window_Base.prototype.update.call(this);this.processWheelScroll();this.processTouchScroll();this.updateSmoothScroll();this.updateScrollAccel();this.updateArrows();this.updateOrigin();}' &&
        allStock(WSP, {
            processWheelScroll: 'function(){if(this.isWheelScrollEnabled()&&this.isTouchedInsideFrame()){constthreshold=20;if(TouchInput.wheelY>=threshold){this.smoothScrollDown(1);}if(TouchInput.wheelY<=-threshold){this.smoothScrollUp(1);}}}',
            processTouchScroll: 'function(){if(this.isTouchScrollEnabled()){if(TouchInput.isTriggered()&&this.isTouchedInsideFrame()){this.onTouchScrollStart();}if(this._scrollTouching){if(TouchInput.isReleased()){this.onTouchScrollEnd();}elseif(TouchInput.isMoved()){this.onTouchScroll();}}}}',
            updateSmoothScroll: 'function(){if(this._scrollDuration>0){constd=this._scrollDuration;constdeltaX=(this._scrollTargetX-this._scrollX)/d;constdeltaY=(this._scrollTargetY-this._scrollY)/d;this.scrollBy(deltaX,deltaY);this._scrollDuration--;}}',
            updateScrollAccel: 'function(){if(this._scrollAccelX!==0||this._scrollAccelY!==0){this.scrollBy(this._scrollAccelX,this._scrollAccelY);this._scrollAccelX*=0.92;this._scrollAccelY*=0.92;if(Math.abs(this._scrollAccelX)<1){this._scrollAccelX=0;}if(Math.abs(this._scrollAccelY)<1){this._scrollAccelY=0;}}}',
            updateArrows: 'function(){this.downArrowVisible=this._scrollY<this.maxScrollY();this.upArrowVisible=this._scrollY>0;}',
            updateOrigin: 'function(){constblockWidth=this.scrollBlockWidth()||1;constblockHeight=this.scrollBlockHeight()||1;constbaseX=this._scrollX-(this._scrollX%blockWidth);constbaseY=this._scrollY-(this._scrollY%blockHeight);if(baseX!==this._scrollBaseX||baseY!==this._scrollBaseY){this.updateScrollBase(baseX,baseY);this.paint();}this.origin.x=this._scrollX%blockWidth;this.origin.y=this._scrollY%blockHeight;}',
            isTouchedInsideFrame: 'function(){consttouchPos=newPoint(TouchInput.x,TouchInput.y);constlocalPos=this.worldTransform.applyInverse(touchPos);returnthis.innerRect.contains(localPos.x,localPos.y);}'
        }));
    if (WSP && wsChainOk && typeof WSP.processWheelScroll === 'function' && typeof WSP.updateScrollBars === 'function' &&
        typeof WSP.isTouchedInsideFrame === 'function') {
        var WSPtA = new Point(0, 0), WSPtB = new Point(0, 0);
        var wspIrDesc = typeof Window === 'function' && Window.prototype ?
            Object.getOwnPropertyDescriptor(Window.prototype, 'innerRect') : null;
        var wspStockIr = !!(wspIrDesc && typeof wspIrDesc.get === 'function' &&
            srcz(wspIrDesc.get) === 'function(){returnnewRectangle(this._padding,this._padding,this.innerWidth,this.innerHeight);}');
        var noZa = (window.__hrpgFlags && window.__hrpgFlags.noZeroAllocHot) || window.__hrpgNoZeroAllocHot;
        WSP.isTouchedInsideFrame = function () {
            WSPtA.x = TouchInput.x;
            WSPtA.y = TouchInput.y;
            var lp = this.worldTransform.applyInverse(WSPtA, WSPtB);
            if (wspStockIr && !noZa) {
                var iw = this.innerWidth, ih = this.innerHeight;
                if (iw <= 0 || ih <= 0) return false;
                var pad = this._padding;
                return lp.x >= pad && lp.x < pad + iw && lp.y >= pad && lp.y < pad + ih;
            }
            return this.innerRect.contains(lp.x, lp.y);
        };
        WSP.processWheelScroll = function () {
            var wy = TouchInput.wheelY;
            if (!noZa && wy < 20 && wy > -20) return;
            if (this.isWheelScrollEnabled() && this.isTouchedInsideFrame()) {
                if (wy >= 20) this.smoothScrollDown(1);
                if (wy <= -20) this.smoothScrollUp(1);
            }
        };
        WSP.processTouchScroll = function () {
            if (this.isTouchScrollEnabled()) {
                if (TouchInput.isTriggered() && this.isTouchedInsideFrame()) this.onTouchScrollStart();
                if (this._scrollTouching) {
                    if (TouchInput.isReleased()) this.onTouchScrollEnd();
                    else if (TouchInput.isMoved()) this.onTouchScroll();
                }
            }
        };
        WSP.updateSmoothScroll = function () {
            if (this._scrollDuration > 0) {
                var d = this._scrollDuration;
                var deltaX = (this._scrollTargetX - this._scrollX) / d;
                var deltaY = (this._scrollTargetY - this._scrollY) / d;
                this.scrollBy(deltaX, deltaY);
                this._scrollDuration--;
            }
        };
        WSP.updateScrollAccel = function () {
            if (this._scrollAccelX !== 0 || this._scrollAccelY !== 0) {
                this.scrollBy(this._scrollAccelX, this._scrollAccelY);
                this._scrollAccelX *= 0.92;
                this._scrollAccelY *= 0.92;
                if (Math.abs(this._scrollAccelX) < 1) this._scrollAccelX = 0;
                if (Math.abs(this._scrollAccelY) < 1) this._scrollAccelY = 0;
            }
        };
        WSP.updateArrows = function () {
            this.downArrowVisible = this._scrollY < this.maxScrollY();
            this.upArrowVisible = this._scrollY > 0;
        };
        WSP.updateOrigin = function () {
            var blockWidth = this.scrollBlockWidth() || 1;
            var blockHeight = this.scrollBlockHeight() || 1;
            var baseX = this._scrollX - (this._scrollX % blockWidth);
            var baseY = this._scrollY - (this._scrollY % blockHeight);
            if (baseX !== this._scrollBaseX || baseY !== this._scrollBaseY) {
                this.updateScrollBase(baseX, baseY);
                this.paint();
            }
            this.origin.x = this._scrollX % blockWidth;
            this.origin.y = this._scrollY % blockHeight;
        };
        WSP.updateScrollBars = function () {
            this.updateScrollBarVisibility();
            // Bars that are not shown (closed window, bars switched off) are not
            // worked out: the update that shows them does it before they are drawn.
            var hb = this._scrollBarHorz, vb = this._scrollBarVert;
            if (barSkip && hb && vb && hb.visible === false && vb.visible === false &&
                this.checkScrollBarBitmap === fastCheckBar && this.updateScrollBarPosition === fastBarPos &&
                this.updateScrollBarVisibility === fastBarVis) return;
            this.checkScrollBarBitmap(true);
            this.checkScrollBarBitmap(false);
            this.updateScrollBarPosition(true);
            this.updateScrollBarPosition(false);
        };
        WSP.updateScrollBarVisibility = function () {
            var vis = this.isScrollBarVisible() && this.isOpen();
            if (this._scrollBarHorz) this._scrollBarHorz.visible = vis;
            if (this._scrollBarVert) this._scrollBarVert.visible = vis;
        };
        WSP.checkScrollBarBitmap = function (horz) {
            if (!this._lastScrollBarValues) return;
            var sb = this.scrollbar(horz);
            var msb = this.maxScrollbar(horz);
            var k1 = horz ? 'horz' : 'vert';
            var k2 = horz ? 'maxHorz' : 'maxVert';
            if (this._lastScrollBarValues[k1] !== sb || this._lastScrollBarValues[k2] !== msb) {
                this._lastScrollBarValues[k1] = sb;
                this._lastScrollBarValues[k2] = msb;
                this.refreshScrollBarBitmap(horz, sb, msb);
            }
        };
        WSP.updateScrollBarPosition = function (horz) {
            var bar = horz ? this._scrollBarHorz : this._scrollBarVert;
            if (!bar) return;
            var SB = Window_Scrollable.SCROLLBAR;
            var thickness = SB.thickness, offset = SB.offset;
            if (!bar.transform) return;
            bar.x = this.padding + (horz ? thickness : this.innerWidth + offset);
            bar.y = this.padding + (horz ? this.innerHeight + offset : thickness);
        };
        var barSkip = !window.__hrpgNoScrollBarSkip, fastCheckBar = WSP.checkScrollBarBitmap,
            fastBarPos = WSP.updateScrollBarPosition, fastBarVis = WSP.updateScrollBarVisibility;
        if (barSkip) on.push('hiddenBars');
        WSP.update = function () {
            Window_Base.prototype.update.call(this);
            this.processWheelScroll();
            this.processTouchScroll();
            this.updateSmoothScroll();
            this.updateScrollAccel();
            this.updateArrows();
            this.updateOrigin();
            this.updateScrollBars();
        };
        on.push('winChain');
    }

    // (Round 9's text-path wrapper fusions were removed: they replaced the
    // outermost createTextState/drawText/processAllText/textSizeEx/
    // convertEscapeCharacters with fixed bodies, which would drop any later
    // plugin's wrapper, and they measured no gain on the Vita.)
    // -- round 10: convertButtonAssistEscapeCharacters ran 10 global regex
    // replaces unconditionally, each eagerly computing this.convertButtonAssistText()
    // for the replace() argument (~3.6 ms per call x25 per message page). All ten
    // patterns can only match text containing '<', so bail early and only run a
    // pattern when it actually matches (same order, same semantics).
    if (WBP && typeof WBP.convertButtonAssistEscapeCharacters === 'function' &&
        typeof WBP.convertButtonAssistText === 'function' && VZw && VZw.MessageCore) {
        var BA_PATTERNS = [
            { re: /<Up (?:KEY|BUTTON)>/gi, nm: 'up' },
            { re: /<Left (?:KEY|BUTTON)>/gi, nm: 'left' },
            { re: /<Right (?:KEY|BUTTON)>/gi, nm: 'right' },
            { re: /<Down (?:KEY|BUTTON)>/gi, nm: 'down' },
            { re: /<Ok (?:KEY|BUTTON)>/gi, nm: 'ok' },
            { re: /<Cancel (?:KEY|BUTTON)>/gi, nm: 'cancel' },
            { re: /<Menu (?:KEY|BUTTON)>/gi, nm: 'menu' },
            { re: /<Shift (?:KEY|BUTTON)>/gi, nm: 'shift' },
            { re: /<(?:PAGEUP|PAGE UP) (?:KEY|BUTTON)>/gi, nm: 'pageup' },
            { re: /<(?:PAGEDOWN|PAGEDN|PAGE DOWN) (?:KEY|BUTTON)>/gi, nm: 'pagedown' }
        ];
        var baSrc = String(WBP.convertButtonAssistEscapeCharacters);
        var baOk = baSrc.length < 2600 && baSrc.indexOf('Imported') >= 0;
        for (var bi = 0; baOk && bi < 10; bi++) baOk = baSrc.indexOf(String(BA_PATTERNS[bi].re).replace(/\/gi$/, '/gi')) >= 0;
        if (baOk) WBP.convertButtonAssistEscapeCharacters = function (text) {
            if (typeof Imported !== 'undefined' && Imported.VisuMZ_0_CoreEngine) {
                if (text.indexOf('<') < 0) return text;
                for (var i = 0; i < 10; i++) {
                    var p = BA_PATTERNS[i];
                    if (text.search(p.re) >= 0) text = text.replace(p.re, this.convertButtonAssistText(p.nm));
                }
            }
            return text;
        };
        if (baOk) on.push('btnAssist');
    }

    console.log('[logic-fast] visumz-eventsmove fast on (' + on.join(',') + ')');
    return true;
}

// Short hash of a function's source (comments and white space removed).
function __hrpgSrcHash(text) {
    var h = 5381;
    for (var i = 0; i < text.length; i++) h = ((h * 33) ^ text.charCodeAt(i)) | 0;
    return h >>> 0;
}

// Older MPP_MapLight (light circles on a darkness layer). It painted the
// darkness of the whole screen tile by tile whenever the tilemap was
// repainted, which animated water does twice a second, and drew all lights
// again every second frame although neither they nor the camera had moved.
function __hrpgApplyMapLightFast() {
    if (__hrpgApplyMapLightFast.done || window.__hrpgNoMapLightFast) return;
    __hrpgApplyMapLightFast.done = true;
    if (typeof Tilemap !== 'function') return;
    var TP = Tilemap.prototype, paint = TP._paintAllDarkness, draw = TP._updateDarkness, create = TP._createDarknessLayer;
    function hash(f) {
        return typeof f !== 'function' ? 0 : __hrpgSrcHash(String(f).replace(/\/\*[\s\S]*?\*\//g, '')
            .replace(/\/\/[^\n]*/g, '').replace(/\b(?:const|let)\b/g, 'var').replace(/\s+/g, ''));
    }
    var one = hash(paint) === 1087782881 && hash(TP._paintDarkness) === 796209073 && hash(draw) === 4249138361;
    var two = hash(paint) === 2212273404 && hash(TP._paintDarkness) === 2951116505 && hash(draw) === 2342974084;
    if (!one && !two) return;
    if (typeof ShaderTilemap === 'function' && (ShaderTilemap.prototype._paintAllDarkness !== paint ||
        ShaderTilemap.prototype._updateDarkness !== draw || ShaderTilemap.prototype._createDarknessLayer !== create)) return;

    // Brightness level of a region, read from the settings like the plugin does.
    var levels = Object.create(null);
    if (one) {
        var set = PluginManager.parameters('MPP_MapLight');
        for (var k = 7; k >= 1; k--) {
            var text = set['Light Level ' + k + ' Regions'];
            (text ? text.split(',') : []).forEach(function(part) {
                var m = /(\d+)\s*-\s*(\d+)/.exec(part);
                if (!m) levels[Number(part)] = k;
                else for (var id = Number(m[1]); id <= Number(m[2]); id++) levels[id] = k;
            });
        }
    }
    function memo(map) {
        return map._hrpgDark || (map._hrpgDark = { bitmap: null, cols: 0, rows: 0, regions: [], version: 0, target: null, lights: [], n: -1 });
    }
    TP._createDarknessLayer = function() {
        this._hrpgDark = null;
        return create.apply(this, arguments);
    };
    function sameRow(r, cols, a, b) {
        for (var x = 0; x < cols; x++) if ((levels[r[a * cols + x]] || 0) !== (levels[r[b * cols + x]] || 0)) return false;
        return true;
    }
    TP._paintAllDarkness = function(startX, startY) {
        var d = memo(this), bitmap = this._darknessBitmap, r = d.regions, i = 0, x, y;
        var cols = one ? Math.ceil(this._width / this._tileWidth) + 1 : bitmap.width;
        var rows = one ? Math.ceil(this._height / this._tileHeight) + 1 : bitmap.height;
        var same = d.bitmap === bitmap && d.cols === cols && d.rows === rows;
        for (y = 0; y < rows; y++) for (x = 0; x < cols; x++, i++) {
            var id = this._readMapData(startX + x, startY + y, 5);
            if (r[i] !== id) { r[i] = id; same = false; }
        }
        if (same) return;
        d.bitmap = bitmap; d.cols = cols; d.rows = rows; d.version++;
        if (!one) return paint.apply(this, arguments);
        bitmap.clear();
        var c = bitmap.context;
        c.save();
        c.fillStyle = 'black';
        for (y = 0; y < rows;) {
            var end = y + 1;
            while (end < rows && sameRow(r, cols, y, end)) end++;
            for (x = 0; x < cols;) {
                var level = levels[r[y * cols + x]] || 0, to = x + 1;
                while (to < cols && (levels[r[y * cols + to]] || 0) === level) to++;
                if (level < 7) {
                    c.globalAlpha = 1 - level / 7;
                    c.fillRect(x, y, to - x, end - y);
                }
                x = to;
            }
            y = end;
        }
        c.restore();
        bitmap._setDirty();
    };
    var now = [];
    TP._updateDarkness = function(startX, startY) {
        if (!(this._darknessLayer.opacity > 0)) return draw.apply(this, arguments);
        var d = memo(this), target = this._darknessLayer.bitmap, all = $gameMap.allMapLights(), n = 0, i;
        now[n++] = d.version;
        now[n++] = startX - $gameMap.displayX();
        now[n++] = startY - $gameMap.displayY();
        for (i = 0; i < all.length; i++) {
            var l = all[i];
            if (!l.isValid()) continue;
            // A light picture may still be loading: always drawn.
            if (l.customIndex > 0) { d.n = -1; return draw.apply(this, arguments); }
            now[n++] = l.colorIndex; now[n++] = l.scrolledX(); now[n++] = l.scrolledY();
            now[n++] = l.radius; now[n++] = l.opacity;
        }
        var same = d.n === n && d.target === target && d.bitmap === this._darknessBitmap, old = d.lights;
        for (i = 0; i < n; i++) if (old[i] !== now[i]) { old[i] = now[i]; same = false; }
        if (same) return;
        d.n = n; d.target = target;
        return draw.apply(this, arguments);
    };
    console.log('[logic-fast] MPP_MapLight redraws only what changed');
}

// Battle screens: parts that plugins compute or redraw every frame although
// nobody can see them or nothing changed. Every part checks the plugin's
// exact source first. window.__hrpgNoBattleFast switches all of it off.
function __hrpgApplyBattleFast() {
    if (__hrpgApplyBattleFast.done || window.__hrpgNoBattleFast) return;
    __hrpgApplyBattleFast.done = true;
    function src(f) {
        return f ? String(f).replace(/\/\*[\s\S]*?\*\//g, '').replace(/\/\/[^\n]*/g, '').replace(/\b(?:const|let)\b/g, 'var').replace(/\s+/g, '') : '';
    }
    function is(f) {
        if (typeof f !== 'function') return false;
        var h = __hrpgSrcHash(src(f));
        for (var i = 1; i < arguments.length; i++) if (h === arguments[i]) return true;
        return false;
    }
    var on = [];
    function part(name, install) {
        try { if (install()) on.push(name); }
        catch (e) { console.log('[battle-fast] ' + name + ' not installed: ' + e); }
    }
    // A window without frame, text or cursor draws nothing.
    function drawsNothing(w) {
        var back = w._windowSpriteContainer, text = w._windowContentsSprite, cur = w._cursorRect;
        return back && back.alpha === 0 && text && text.alpha === 0 && cur && !cur.width && !cur.height &&
            !w.pause && !w.downArrowVisible && !w.upArrowVisible;
    }

    // YEP Animated SV Enemies draws a random number whenever the size of an
    // enemy without a side-view picture is asked for. Those numbers must keep
    // coming, so the windows of such an enemy are never left alone.
    function sizeIsRandom(b) {
        return typeof b.svBattlerName === 'function' && !b._svBattlerName;
    }

    // YEP Battle Engine Core: one name window per enemy, visible only while
    // the player picks a target. While it is invisible its size, position and
    // text are left alone. The first visible frame computes them all before
    // anything is drawn.
    part('hidden target names', function() {
        if (typeof Window_EnemyVisualSelect !== 'function') return false;
        var p = Window_EnemyVisualSelect.prototype, aspects = p.updateWindowAspects;
        if (!(is(aspects, 1875072301) || aspects.__hrpgDeferred) || !is(p.update, 3536752212) ||
            !is(p.updateOpacity, 3998230187, 3269651430) || !is(p.updateCursor, 2988207596) ||
            !is(p.updateRefresh, 1234371642)) return false;
        var inner = window.Yanfly && Yanfly.Target && Yanfly.Target.Window_EnemyVisualSelect_isShowWindow;
        if (!is(p.isShowWindow, 290332308) && !(is(p.isShowWindow, 785683383) && is(inner, 290332308))) return false;
        // Other plugins' refresh may also hide the window itself; it has to
        // run whenever it is due.
        var fade = p.updateOpacity, draw = p.refresh, plainDraw = is(draw, 1957760327);
        p.updateWindowAspects = function() {
            if (this._hrpgPlacedFor === this._battler && this.updateOpacity === fade && drawsNothing(this) &&
                (!this._requestRefresh || plainDraw && this.refresh === p.refresh) &&
                !sizeIsRandom(this._battler) && !this.isShowWindow() && !this.isShowCursor()) return;
            this._hrpgPlacedFor = this._battler;
            return aspects.call(this);
        };
        return true;
    });

    // Older versions of the same plugin miss a pair of braces and measure and
    // draw every name again on every frame. The same text with the same font
    // on the same bitmap gives the same picture.
    part('unchanged target names', function() {
        if (typeof Window_EnemyVisualSelect !== 'function') return false;
        var p = Window_EnemyVisualSelect.prototype, draw = p.refresh;
        if (!is(draw, 1957760327) || !is(p.updateBattlerName, 2906869813) || !is(p.updateWindowSize, 580263910)) return false;
        function look(c) {
            return c.fontFace + '|' + c.fontItalic + '|' + c.textColor + '|' + c.outlineColor + '|' + c.outlineWidth + '|' + c.paintOpacity + '|' + Yanfly.Param.BECEnemyFontSize;
        }
        p.updateBattlerName = function() {
            var name = this._battler.name(), key = name + '|' + look(this.contents);
            this._battlerName = name;
            this._requestRefresh = true;
            if (this._hrpgNameKey !== key) {
                this._hrpgNameKey = key;
                this._nameTextWidth = undefined;
            }
        };
        p.refresh = function() {
            var b = this._battler, c = this.contents;
            if (!b || !c) return draw.call(this);
            var shown = this._showEnemyName && !b.isHidden();
            var key = shown ? b.name() + '|' + look(c) + '|' + c.height + '|' + c.width + '|' + this.lineHeight() : '';
            if (this._hrpgDrawn === c && this._hrpgDrawnKey === key) {
                if (shown) {
                    this._requestRefresh = false;
                    c.fontSize = Yanfly.Param.BECEnemyFontSize;
                }
                return;
            }
            draw.call(this);
            this._hrpgDrawn = c;
            this._hrpgDrawnKey = key;
        };
        return true;
    });

    // YEP Visual HP Gauge: the same for gauges that only appear on a change.
    part('hidden HP gauges', function() {
        if (typeof Window_VisualHPGauge !== 'function') return false;
        var p = Window_VisualHPGauge.prototype, aspects = p.updateWindowAspects;
        if (!is(aspects, 2689463802) || !is(p.update, 3536752212) || !is(p.updateHpPosition, 1168458795) ||
            !is(p.updateDisplayCounter, 217681644, 2393233567) || !is(p.isShowWindow, 211274358, 4286498624) ||
            !is(p.updateOpacity, 3998230187, 381785944) || !is(p.updateRefresh, 1234371642)) return false;
        var show = p.isShowWindow, fade = p.updateOpacity, count = p.updateHpPosition;
        p.updateWindowAspects = function() {
            // Below zero the display counter no longer decides anything.
            var b = this._battler;
            if (this._visibleCounter <= 0 && !b._barrierAltered && this._currentHpValue === this._displayedValue &&
                this.isShowWindow === show && this.updateOpacity === fade && this.updateHpPosition === count &&
                drawsNothing(this) && b.hp === this._currentHpValue && !sizeIsRandom(b) && !this.isShowWindow()) return;
            return aspects.call(this);
        };
        return true;
    });

    // MOG Scrollbar: every list window has a scroll bar that places itself
    // every frame, also when it cannot be seen. A hidden bar waits; when it
    // comes back it is placed anew.
    part('hidden scroll bars', function() {
        if (typeof SpriteScrollBar !== 'function') return false;
        var p = SpriteScrollBar.prototype, full = p.update;
        if (!is(full, 2966493823) || !is(p.updatePosition, 3235913789) || !is(p.isVisible, 3656303640) ||
            !is(p.needRefresh, 2742005698) || !is(p.refreshButton, 470280635) || !is(p.updateButton, 3007467483)) return false;
        p.update = function() {
            if (!this.visible && this._img1 && this._img1.isReady() && this.rc() && !this.isVisible()) {
                this._hrpgWaiting = true;
                return;
            }
            if (this._hrpgWaiting) {
                this._hrpgWaiting = false;
                this._window._refScroll = true;
                this._button._maxItens = -2;
            }
            return full.call(this);
        };
        return true;
    });

    // MPP Smooth Battle Log ends the log window's list mode on every frame of
    // a turn, which draws the log's background and lines again. Nothing
    // changes once the list mode has ended and the lines are the same.
    part('battle log already closed', function() {
        if (typeof Window_BattleLog !== 'function') return false;
        var p = Window_BattleLog.prototype, end = p.endSelect;
        if (!is(end, 1561789760, 2669679553, 3839398868) || !is(p.refresh, 2371923763) ||
            !is(p.drawLineText, 1168469652, 1663700466)) return false;
        var sel = Window_Selectable.prototype;
        var pick = sel.select;
        if (!is(pick, 546316487) && !(is(pick, 1568404461) && typeof _mog_scrollbar_wsel_select === 'function' && is(_mog_scrollbar_wsel_select, 546316487))) return false;
        if (!is(sel.deselect, 375117670) || !is(sel.reselect, 742899059) || !is(sel.deactivate, 2644513037) ||
            p.select !== pick || p.deselect !== sel.deselect || p.reselect !== sel.reselect || p.deactivate !== sel.deactivate) return false;
        // This version draws a line again only when its text changed.
        var keeps = is(p.drawLineText, 1663700466);
        function kept(w) {
            if (!w._linesCopy) return false;
            for (var i = 0; i < w._lines.length; i++) if (w._linesCopy[i] !== w._lines[i]) return false;
            return true;
        }
        // Codes that can read a value which changed since.
        var live = /\\(?!px\[|c\[|i\[|\{|\})/i;
        function ended(w) {
            var s = w._hrpgEnded, a = w._lines, cur = w._cursorRect;
            if (!s || w.active || w._index !== -1 || w._scrollY !== 0 || w._cursorAll || w.opacity !== 0 ||
                w.downArrowVisible || w.upArrowVisible || !cur || cur.width || cur.height ||
                !w._logMainSprite.visible || !w._backSprite.visible ||
                w._scrollBarSprite && w._scrollBarSprite.visible || w._scrollBar && w._scrollBar.visible ||
                s.back !== w._backBitmap || s.contents !== w.contents || s.first !== w._logSprites[0] ||
                s.lineHeight !== w.lineHeight() || s.fontSize !== w.standardFontSize() ||
                s.width !== w.width || s.height !== w.height || w.height !== w.windowHeight() || s.lines.length !== a.length) return false;
            for (var i = 0; i < a.length; i++) if (s.lines[i] !== a[i]) return false;
            return !s.kept || kept(w);
        }
        p.endSelect = function() {
            if (ended(this)) {
                this._stayCount = 0;
                if (this._scrollBar) this._refScroll = true;
                return;
            }
            end.call(this);
            var same = keeps && kept(this), fixed = true;
            for (var i = 0; i < this._lines.length && !same; i++) if (live.test(this._lines[i])) fixed = false;
            this._hrpgEnded = fixed ? { kept: same, back: this._backBitmap, contents: this.contents, first: this._logSprites[0],
                lineHeight: this.lineHeight(), fontSize: this.standardFontSize(),
                width: this.width, height: this.height, lines: this._lines.slice() } : null;
        };
        return true;
    });

    // YEP Battle System CTB: every turn icon sorts all battlers several times
    // per frame. The same battlers with the same ticks give the same order.
    part('CTB turn order', function() {
        if (typeof BattleManager === 'undefined' || !is(BattleManager.ctbTurnOrder, 803724912) ||
            !is(Game_Battler.prototype.ctbTicksToReady, 792798129)) return false;
        var sort = BattleManager.ctbTurnOrder, who = [], ticks = [], order = [];
        BattleManager.ctbTurnOrder = function() {
            var a = $gameParty.aliveMembers(), b = $gameTroop.aliveMembers(), n = a.length, m = n + b.length, i, w, t;
            if (m < 2) return sort.call(this);
            var same = who.length === m;
            for (i = 0; i < m; i++) {
                w = i < n ? a[i] : b[i - n];
                t = w.ctbTicksToReady();
                if (same && (who[i] !== w || ticks[i] !== t)) same = false;
                who[i] = w;
                ticks[i] = t;
            }
            if (!same) {
                who.length = ticks.length = m;
                order = sort.call(this);
            }
            return order.slice();
        };
        return true;
    });

    // BB Window Selector asks for the window picture and sets it and three
    // more values again in every window on every frame.
    part('window picture selector', function() {
        if (typeof Window_Base !== 'function' || !is(Window_Base.prototype.update, 748023426)) return false;
        var set = PluginManager.parameters('BB_WindowSelector3'), id = Number(set['Variable ID'] || '0');
        var looks = [1, 2, 3].map(function(n) {
            return { file: n === 1 ? 'Window' : 'Window' + n, back: Number(set['Window' + n + ' Opacity'] || '192'),
                color: String(set['Window' + n + ' OutlineColor'] || 'rgba(0, 0, 0, 0.5)'),
                width: Number(set['Window' + n + ' OutlineWidth'] || '4'), skin: null, frame: -1, scene: null };
        });
        Window_Base.prototype.update = function() {
            Window.prototype.update.call(this);
            var v = $gameVariables.value(id), look = looks[v == 3 ? 2 : v == 2 ? 1 : 0], c = this.contents;
            if (look.frame !== Graphics.frameCount || look.scene !== SceneManager._scene) {
                look.skin = ImageManager.loadSystem(look.file);
                look.frame = Graphics.frameCount;
                look.scene = SceneManager._scene;
            }
            if (this._windowskin !== look.skin) this.windowskin = look.skin;
            this.backOpacity = look.back;
            c.outlineColor = look.color;
            c.outlineWidth = look.width;
            this.updateTone();
            this.updateOpen();
            this.updateClose();
            this.updateBackgroundDimmer();
        };
        return true;
    });

    // Karryn's Prison works out an enemy's parameters anew at every read, and
    // the enemy pictures and gauges read them many times per frame. While
    // these are being updated nothing changes a battler; a refresh, a switch
    // or a variable drops the remembered values all the same.
    part('enemy parameters while drawing', function() {
        if (typeof Game_Enemy !== 'function' || typeof Spriteset_Battle !== 'function') return false;
        var p = Game_BattlerBase.prototype, theirs = p.param, read = theirs;
        if (!is(theirs, 4089988068) || Game_Enemy.prototype.param !== theirs) return false;
        var depth = 0, round = 1;
        // The usual formula is worked out here instead of through eval.
        // Off, at any time: window.__hrpgNoParamDirect = true.
        read = function(id) {
            if (Yanfly.Param.BPCFormula[id] !== '(base + plus) * paramRate * buffRate + flat' || window.__hrpgNoParamDirect) return theirs.call(this, id);
            this._baseParamCache = this._baseParamCache || [];
            if (this._baseParamCache[id] && this.isActor() && id != PARAM_CHARM_ID) return this._baseParamCache[id];
            var base = this.paramBase(id), plus = this.paramPlus(id), rate = this.paramRate(id), buff = this.paramBuffRate(id), flat = this.paramFlat(id);
            var min = this.paramMin(id), max = Math.max(min, this.paramMax(id));
            this._baseParamCache[id] = Math.round(((base + plus) * rate * buff + flat).clamp(min, max));
            return this._baseParamCache[id];
        };
        // Every enemy's rate asks for the same edicts and titles of the one
        // actor. During one pass over the pictures the answers stay the same.
        if (typeof Karryn !== 'undefined' && typeof Game_Actor === 'function' && !window.__hrpgNoActorAnswers) (function() {
            var a = Game_Actor.prototype, title = a.isUsingThisTitle, edict = a.hasEdict, learned = a.isStsLearnedSkill, ask = Karryn.hasEdict;
            var asked = 0, me = null, worn = 0, who = null, id0;
            if (is(title, 1942938308)) a.isUsingThisTitle = function(id) {
                if (!depth) return title.call(this, id);
                if (worn !== round || who !== this) {
                    var item = this.equips()[EQUIP_SLOT_TITLE_ID];
                    worn = round;
                    who = this;
                    id0 = item ? item.id : null;
                }
                return id0 !== null && id == id0;
            };
            if (is(ask, 2723029174) && is(edict, 1368504754) && is(learned, 2370614114)) Karryn.hasEdict = function(id) {
                if (!depth) return ask.call(this, id);
                if (asked !== round) {
                    me = $gameActors.actor(ACTOR_KARRYN_ID);
                    asked = round;
                }
                return me.hasEdict === edict && me.isStsLearnedSkill === learned ? me._stsLearnSkills[id] : me.hasEdict(id);
            };
            // The same for the pose questions every name, gauge and icon window asks,
            // as long as they read only the pose and the kind of battle.
            var seen = {};
            function poseOnly(k) {
                if (k in seen) return seen[k];
                seen[k] = false;
                var f = a[k], ok = typeof f === 'function', left;
                if (ok) {
                    left = src(f);
                    if (left.indexOf('function(){varpose=this.poseName;return') === 0)
                        left = 'function(){return' + left.slice(39).replace(/([|&(])pose==/g, '$1this.poseName==');
                    left = left.replace(/^function\(\)\{return/, '').replace(/;\}$/, '').replace(/this\.(is\w+Pose)\(\)/g, function(m, n) {
                        if (!poseOnly(n)) ok = false;
                        return '';
                    }).replace(/this\.poseName={2,3}[A-Z][A-Z0-9_]*(?![\w.(])/g, '').replace(/\$gameParty\.isIn\w+Battle(?![\w.(])/g, '');
                    ok = ok && /^[|&!()]*$/.test(left);
                }
                return seen[k] = ok;
            }
            Object.keys(Karryn).forEach(function(k) {
                var f = Karryn[k];
                if (!/^is\w+Pose$/.test(k) || typeof f !== 'function' ||
                    src(f) !== 'function(){return$gameActors.actor(ACTOR_KARRYN_ID).' + k + '();}' || !poseOnly(k)) return;
                var stamp = 0, v, pose, who;
                Karryn[k] = function() {
                    if (!depth) return f.call(this);
                    if (stamp !== round || who.poseName !== pose) {
                        v = f.call(this);
                        who = $gameActors.actor(ACTOR_KARRYN_ID);
                        pose = who.poseName;
                        stamp = round;
                    }
                    return v;
                };
            });
        })();
        function drops(o, k) {
            var f = o[k];
            o[k] = function() {
                round++;
                try { return f.apply(this, arguments); }
                finally { round++; }
            };
        }
        [Game_BattlerBase, Game_Battler, Game_Enemy].forEach(function(c) {
            ['refresh', 'addState', 'removeState', 'addNewState', 'eraseState', 'clearStates', 'setHp'].forEach(function(k) {
                if (Object.prototype.hasOwnProperty.call(c.prototype, k)) drops(c.prototype, k);
            });
        });
        drops(Game_Switches.prototype, 'setValue');
        drops(Game_Variables.prototype, 'setValue');
        p.param = function(id) {
            if (!depth || !this.isEnemy()) return read.call(this, id);
            var m = this._hrpgParams || newMemo(this);
            if (m.round !== round) {
                m.round = round;
                m.values = [];
            }
            var v = m.values[id];
            if (v === undefined) v = m.values[id] = read.call(this, id);
            else if (window.__hrpgCheckParams && v !== read.call(this, id)) console.log('[battle-fast] parameter ' + id + ' changed while drawing');
            return v;
        };
        p.param.__hrpgParamOf = theirs;
        function newMemo(b) {
            // Not enumerable: save files must not contain it.
            Object.defineProperty(b, '_hrpgParams', { value: { round: 0, values: [] }, configurable: true });
            return b._hrpgParams;
        }
        var draw = Spriteset_Battle.prototype.update;
        Spriteset_Battle.prototype.update = function() {
            round++;
            depth++;
            try { return draw.apply(this, arguments); }
            finally { depth--; }
        };
        return true;
    });

    // Karryn's Prison: what kind an enemy is (guard, boss, goblin, ...) is asked
    // dozens of times per frame through getters that call one another. Those that
    // read nothing but the enemy type give one answer per type.
    // Off: window.__hrpgNoEnemyKinds (before the first scene).
    part('enemy kinds by type', function() {
        if (window.__hrpgNoEnemyKinds || typeof Game_Enemy !== 'function') return false;
        var p = Game_Enemy.prototype, known = {}, n = 0;
        if (src(p.enemyType) !== 'function(){returnthis._enemyType;}') return false;
        function typeOnly(k) {
            if (k in known) return known[k];
            known[k] = false;
            var d = Object.getOwnPropertyDescriptor(p, k), ok = !!d && !!d.get && !d.set && d.configurable, left;
            if (ok) {
                left = src(d.get).replace(/^function\(\)\{return/, '').replace(/;\}$/, '')
                    .replace(/this\.enemyType\(\)(?:={2,3}|!={1,2})(?:ENEMYTYPE_\w+|\d+)(?![\w.(])/g, '')
                    .replace(/this\.(is\w+)(?![\w.(])/g, function(m, name) {
                        if (!typeOnly(name)) ok = false;
                        return '';
                    });
                ok = ok && /^[|&!()]*$/.test(left);
            }
            return known[k] = ok;
        }
        Object.getOwnPropertyNames(p).forEach(typeOnly);
        Object.keys(known).forEach(function(k) {
            if (!known[k]) return;
            var get = Object.getOwnPropertyDescriptor(p, k).get, answers = new Map();
            Object.defineProperty(p, k, { configurable: true, get: function() {
                var t = this._enemyType, v = answers.get(t);
                if (v === undefined) answers.set(t, v = get.call(this));
                return v;
            } });
            n++;
        });
        return n > 0;
    });

    // The enemy pictures and gauges ask on every frame whether an enemy has
    // reached a limit that grows with its endurance, and that parameter is the
    // most expensive part. It is never below 1, so an enemy that has not even
    // reached the limit for 1 has not reached the real one.
    // Off: window.__hrpgNoEnemyLimits (before the first scene).
    part('enemy limits without their parameters', function() {
        if (window.__hrpgNoEnemyLimits || typeof Game_Enemy !== 'function' || typeof VAR_AP_PER_CLVL !== 'number' ||
            typeof VAR_OP_PER_CLVL !== 'number' || typeof VAR_AP_PER_EJC !== 'number' || typeof VAR_OP_PER_EJC !== 'number' ||
            typeof DEBUG_MODE === 'undefined') return false;
        var p = Game_Enemy.prototype, b = Game_BattlerBase.prototype;
        var aroused = p.isAroused, point = p.arousalPoint, top = p.orgasmPoint, percent = b.currentPercentOfOrgasm;
        function got(name, body) {
            var d = Object.getOwnPropertyDescriptor(b, name);
            return !Object.getOwnPropertyDescriptor(p, name) && !!d && !!d.get && String(d.get).replace(/\s+/g, '') === 'function(){return' + body + ';}';
        }
        if (!is(aroused, 4277905333) || !is(point, 578028127) || !is(top, 2252359203) || !is(percent, 4080930475) ||
            p.currentPercentOfOrgasm !== percent || !is(p.enemyLvl, 2630175327) || !is(p.paramMin, 2003375074) ||
            !got('end', 'this.def') || !got('pleasure', 'this.tp') || !got('tp', 'this._tp')) return false;
        // The parameter itself: the game's own, or the one above that remembers it.
        var param = p.param, inner = param.__hrpgParamOf || param;
        if (!is(inner, 4089988068)) return false;
        // Both limits are a sum times factors; a factor below 0 or no number leaves it to the game.
        function low(e, base, per, level, guard, inmate, each) {
            var v = base + per + e.enemyLvl() * level, f = 1;
            if (!(per >= 0) || !(v >= 0)) return NaN;
            if (e.isPrisonGuard) f = e[guard]();
            else if (e.isInmate) f = e[inmate]();
            if (!(f >= 0)) return NaN;
            v *= f;
            for (var i = 0; i < e._ejaculationCount; i++) v *= each;
            return Math.round(v);
        }
        p.isAroused = function() {
            if (DEBUG_MODE && this.param === param && this.arousalPoint === point &&
                this._tp < low(this, this._arousalBasePoint, this.enemy().dataArousalPoint, VAR_AP_PER_CLVL,
                    'prisonGuardEdictArousalPoint', 'inmateEdictArousalPoint', VAR_AP_PER_EJC)) return false;
            return aroused.call(this);
        };
        // Nothing of a limit that is at least 1 is 0 %.
        b.currentPercentOfOrgasm = function(oneMax) {
            if (this._tp === 0 && this.orgasmPoint === top && this.param === param &&
                low(this, this._orgasmBasePoint, this.enemy().dataOrgasmPoint, VAR_OP_PER_CLVL,
                    'prisonGuardEdictOrgasmPoint', 'inmateEdictOrgasmPoint', VAR_OP_PER_EJC) >= 1) return 0;
            return percent.call(this, oneMax);
        };
        return true;
    });

    // MOG Battle HUD shows its own status display and hides the stock status
    // window for good, but the window is still drawn on every change of a
    // battler: names, icons, gauges and numbers. While it is hidden only the
    // drawing is left out. If a plugin shows it after all, it is drawn then.
    part('hidden status window', function() {
        if (typeof Window_BattleStatus !== 'function' || typeof _alias_mog_bhud_initialize !== 'function') return false;
        var p = Window_BattleStatus.prototype, draw = p.drawItem;
        if (!is(p.initialize, 1623843254) || !is(draw, 1114347884) || !is(p.drawBasicArea, 2337307112, 3460234483) ||
            !is(p.drawGaugeArea, 1578682930) || !is(p.drawGaugeAreaWithTp, 2060620233) ||
            !is(p.drawGaugeAreaWithoutTp, 443126883) || !is(p.drawActorName, 125982797) ||
            !is(p.drawActorIcons, 4023739785, 2177403195, 1776921567) || !is(p.drawActorHp, 3258352575, 401743804, 2191571083) ||
            !is(p.drawActorMp, 1155597279, 3285123849, 2828957192) || !is(p.drawActorTp, 227159871, 3551287238, 3072149385)) return false;
        // These tooltips remember where something was drawn.
        if (window.DreamX && DreamX.Param && DreamX.Param.BSIShowToolTips) return false;
        function drawLate(w) {
            var late = w._hrpgLate;
            w._hrpgLate = null;
            for (var i in late) {
                if (+i >= w.maxItems()) continue;
                if (w.drawItemWithContext) w.drawItemWithContext(+i);
                else w.drawItem(+i);
            }
        }
        p.drawItem = function(index) {
            if (this.visible || this.constructor !== Window_BattleStatus) return draw.call(this, index);
            (this._hrpgLate || (this._hrpgLate = {}))[index] = true;
        };
        ['show', 'update'].forEach(function(k) {
            var f = p[k];
            p[k] = function() {
                var r = f.apply(this, arguments);
                if (this._hrpgLate && this.visible) drawLate(this);
                return r;
            };
        });
        return true;
    });

    // Whether drawing this window may ask for random numbers: those must keep
    // coming. Read once for each kind of window.
    var knownDraws = [];
    function drawsRandom(w) {
        for (var i = 0; i < knownDraws.length; i++)
            if (knownDraws[i][0] === w.refresh && knownDraws[i][1] === w.drawItem) return knownDraws[i][2];
        var random = readsRandom(w);
        knownDraws.push([w.refresh, w.drawItem, random]);
        return random;
    }
    function readsRandom(w) {
        for (var k in w) {
            if (/^(refresh|draw|make|create|includes|isEnabled)/.test(k) && typeof w[k] === 'function' &&
                /Math\.random|randomInt/.test(String(w[k]))) return true;
        }
        return false;
    }

    // Choosing a skill type fills the list up to three times in one press: for
    // the actor, for the type and once more. Only the last one stays.
    part('skill list filled once', function() {
        if (window.__hrpgNoSkillListOnce || typeof Scene_Battle !== 'function' || typeof Window_SkillList !== 'function') return false;
        var home, key = 'commandSkill';
        if (is(Scene_Battle.prototype.commandSkill, 2372989137)) home = Scene_Battle.prototype;
        else if (window.Yanfly && Yanfly.BEC && is(Yanfly.BEC.Scene_Battle_commandSkill, 2372989137)) {
            home = Yanfly.BEC;
            key = 'Scene_Battle_commandSkill';
        } else {
            // Hidden under another plugin's wrapper: MV's own function was
            // replaced by a stand-in before the plugins came (rpg_update_helpers.js).
            home = window.__hrpgStock;
            if (!home || !is(home[key], 2372989137)) return false;
        }
        var orig = home[key], p = Window_SkillList.prototype;
        var setActor = p.setActor, setType = p.setStypeId, reset = p.resetScroll;
        if (!is(setActor, 2651879489) || !is(setType, 1388706124) || !is(reset, 2841224353)) return false;
        function nothing() {}
        home[key] = function() {
            var w = this._skillWindow;
            if (!w || w.setActor !== setActor || w.setStypeId !== setType || w.resetScroll !== reset ||
                w._cursorAll || Object.prototype.hasOwnProperty.call(w, 'refresh') || drawsRandom(w)) return orig.apply(this, arguments);
            var actor = BattleManager.actor(), changed = w._actor !== actor;
            w._actor = actor;
            var type = this._actorCommandWindow.currentExt();
            if (w._stypeId !== type) { w._stypeId = type; changed = true; }
            if (changed) {
                // Back to the first row, whatever the list holds.
                w.refresh = nothing;
                try { w.resetScroll(); } finally { delete w.refresh; }
            }
            w.refresh();
            w.show();
            w.activate();
        };
        return true;
    });

    // The end of a turn draws the party status once per battler, enemies
    // included, before anything can be shown. Only the last one stays. A turn
    // that asked exactly once per battler was the standard loop, so the next
    // one may leave the others out; any other number of requests ends that.
    part('status drawn once at turn end', function() {
        if (window.__hrpgNoStatusOnce || typeof BattleManager === 'undefined' || typeof BattleManager.endTurn !== 'function' ||
            !is(BattleManager.refreshStatus, 3422605350) || !is(BattleManager.allBattleMembers, 162767986)) return false;
        var refresh = BattleManager.refreshStatus, members = BattleManager.allBattleMembers, end = BattleManager.endTurn;
        // The loop is known from the start where MV's own function can be seen.
        var first = window.__hrpgLayers && __hrpgLayers['BattleManager.endTurn'];
        var plain = [end, window.Yanfly && Yanfly.BEC && Yanfly.BEC.BattleManager_endTurn, first && first[0] && first[0].f].some(function(f) { return is(f, 1280326889, 4241752702); });
        var inside = false, asked = 0, size = 0, standard = plain, waiting = false;
        BattleManager.refreshStatus = function() {
            if (inside) {
                asked++;
                if (standard && asked < size) { waiting = true; return; }
                waiting = false;
            }
            return refresh.apply(this, arguments);
        };
        BattleManager.endTurn = function() {
            if (inside || this.allBattleMembers !== members) return end.apply(this, arguments);
            var w = this._statusWindow;
            inside = true; asked = 0; waiting = false;
            size = this.allBattleMembers().length;
            if (!w || drawsRandom(w)) standard = false;
            try { return end.apply(this, arguments); }
            finally {
                inside = false;
                // YEP waits for effects here and asks for nothing on those frames.
                if (asked) standard = asked === size && !!w && !drawsRandom(w);
                if (waiting) { waiting = false; refresh.call(this); }
            }
        };
        return true;
    });

    // RetryBattle packs the whole save when a battle starts, only to unpack it
    // again after a defeat. It never leaves the memory, so the text is kept as
    // it is. The packed form of an older run is still read.
    part('retry save not packed', function() {
        if (window.__hrpgNoRetryPlain || typeof DataManager === 'undefined' || !is(DataManager.saveGameForRetry, 891175543) ||
            !is(DataManager.loadGameForRetry, 1295399322, 2518717055) || !is(DataManager.hasRetryData, 3426661502)) return false;
        var load = DataManager.loadGameForRetry;
        DataManager.saveGameForRetry = function() {
            var json = JsonEx.stringify(this.makeSaveContents());
            if (json.length >= 200000) {
                console.warn('Save data too big!');
            }
            this._retryData = json;
        };
        DataManager.loadGameForRetry = function() {
            if (this._retryData && this._retryData.charAt(0) === '{') this.extractSaveContents(JsonEx.parse(this._retryData));
            else load.apply(this, arguments);
        };
        return true;
    });

    // Karryn's Prison: a new pose resets about a hundred picture fields one by
    // one, and many of these resets refresh the whole party: states, traits,
    // equipment and parameters. No refresh reads those fields, so the first
    // refresh and one at the end give what all of them gave.
    part('one refresh per pose reset', function() {
        if (typeof Game_Actor !== 'function' || typeof Game_Unit !== 'function') return false;
        var p = Game_Actor.prototype, reset = p.completeResetBodyParts;
        if (!is(reset, 3178063009) || !is(p.setCacheChanged, 3911718404) || !is(Game_Unit.prototype.refreshMembers, 4144579516) ||
            !(window.Yanfly && Yanfly.APS && is(Yanfly.APS.Game_Player_refresh, 1640474977))) return false;
        var refresh = Game_Player.prototype.refresh, inside = 0, count = 0;
        Game_Player.prototype.refresh = function() {
            if (inside && ++count > 1) return;
            return refresh.apply(this, arguments);
        };
        p.completeResetBodyParts = function() {
            if (inside) return reset.apply(this, arguments);
            inside++;
            count = 0;
            try { return reset.apply(this, arguments); }
            finally {
                inside--;
                if (count > 1) $gamePlayer.refresh();
            }
        };
        return true;
    });

    // Karryn's Prison: the battle display asks for the greatest willpower
    // twice per frame, and that works out the same rate twice each time.
    // While the display updates itself nothing changes the rate.
    part('actor rates while drawing', function() {
        if (typeof Battle_Hud !== 'function' || typeof Game_Actor !== 'function') return false;
        var p = Game_Actor.prototype, rate = p.paramRate, hud = Battle_Hud.prototype.update;
        if (!is(rate, 1471812438) || !is(p.maxWill, 3165143600) || !is(hud, 1946747112)) return false;
        var depth = 0, who = null, values = [];
        function forget() { who = null; }
        [Game_BattlerBase, Game_Battler, Game_Actor].forEach(function(c) {
            ['refresh', 'addState', 'removeState', 'addNewState', 'eraseState', 'clearStates'].forEach(function(k) {
                if (!Object.prototype.hasOwnProperty.call(c.prototype, k)) return;
                var f = c.prototype[k];
                c.prototype[k] = function() {
                    forget();
                    try { return f.apply(this, arguments); }
                    finally { forget(); }
                };
            });
        });
        p.paramRate = function(id) {
            if (!depth) return rate.call(this, id);
            if (who !== this) {
                who = this;
                values = [];
            }
            var v = values[id];
            if (v === undefined) {
                v = rate.call(this, id);
                if (who === this) values[id] = v;
            } else if (window.__hrpgCheckParams && v !== rate.call(this, id)) console.log('[battle-fast] rate ' + id + ' changed while drawing');
            return v;
        };
        Battle_Hud.prototype.update = function() {
            forget();
            depth++;
            try { return hud.apply(this, arguments); }
            finally { depth--; forget(); }
        };
        return true;
    });

    if (on.length) console.log('[battle-fast] on: ' + on.join(', '));
}

// VisuMZ plugins (MZ). Their code is scrambled differently in every version, so
// these parts do not compare the source: they call the plugin's own function and
// keep its answer only for as long as everything it read stays the same.
// Off: window.__hrpgNoVisuMzFast = true. window.__hrpgCheckVisuMz = true asks the
// plugin every time as well and logs a difference.
function __hrpgApplyVisuMzFast() {
    if (window.__hrpgNoVisuMzFast || typeof VisuMZ !== 'object' || !VisuMZ) return;
    var on = [];
    function differs(what) { console.log('[visumz-fast] DIFFERENT ' + what); }

    // LightingEffects builds a light map with one dot per map tile, and for each
    // tile makes up to 20 strings to look up the light of its region.
    var LE = typeof Sprite_LightingEffects === 'function' && Sprite_LightingEffects.prototype;
    if (LE && typeof LE.createAutoLightBitmap === 'function' && typeof LE.regionAutoLightOpacity === 'function') {
        var build = LE.createAutoLightBitmap, light = LE.regionAutoLightOpacity, known = null;
        LE.regionAutoLightOpacity = function(id) {
            if (!known) return light.apply(this, arguments);
            var v = known.get(id);
            if (v === undefined) known.set(id, v = light.apply(this, arguments));
            else if (window.__hrpgCheckVisuMz && v !== light.apply(this, arguments)) differs('region light ' + id);
            return v;
        };
        LE.createAutoLightBitmap = function() {
            var before = known;
            known = new Map();
            try { return build.apply(this, arguments); }
            finally { known = before; }
        };
        on.push('region lights');
    }

    // It also paints the same light again for every torch. Lights painted from the
    // same values share one picture; nobody paints on it afterwards.
    var kept = [], keptScene = null;
    function usable(b) { return b._canvas && b._baseTexture && !b._baseTexture.destroyed; }
    function pixels(b) { return b.width + 'x' + b.height + ':' + b.context.getImageData(0, 0, b.width, b.height).data.join(); }
    function shareLights(name) {
        var c = window[name], p = typeof c === 'function' && c.prototype;
        if (!p || !Object.prototype.hasOwnProperty.call(p, 'generateLight') || typeof Proxy !== 'function') return;
        var paint = p.generateLight;
        p.generateLight = function(data) {
            if (!data || typeof data !== 'object' || arguments.length !== 1) return paint.apply(this, arguments);
            if (keptScene !== SceneManager._scene) {
                keptScene = SceneManager._scene;
                kept = [];
            }
            var i, j, e;
            for (i = 0; i < kept.length; i++) {
                e = kept[i];
                if (e.paint !== paint || !usable(e.bitmap)) continue;
                for (j = 0; j < e.read.length && data[e.read[j]] === e.value[j]; j++) ;
                if (j < e.read.length || e.radius !== null && this.getRadius(data) !== e.radius) continue;
                if (window.__hrpgCheckVisuMz) {
                    var again = paint.call(this, data);
                    if (pixels(again) !== pixels(e.bitmap)) differs('light picture');
                }
                return e.bitmap;
            }
            // Note what the painter reads. Anything but plain values of the light
            // and its radius, or a random number: painted for this light alone.
            var real = this, plain = true, rolls = 0, random = Math.random;
            e = { paint: paint, read: [], value: [], radius: null, bitmap: null };
            var watchedData = new Proxy(data, {
                get: function(t, k) {
                    var v = t[k];
                    if (typeof k !== 'string' || v !== null && (typeof v === 'object' || typeof v === 'function') || v !== v) plain = false;
                    else if (e.read.indexOf(k) < 0) { e.read.push(k); e.value.push(v); }
                    return v;
                },
                set: function(t, k, v) { plain = false; t[k] = v; return true; },
                has: function(t, k) { plain = false; return k in t; },
                ownKeys: function(t) { plain = false; return Reflect.ownKeys(t); }
            });
            var watchedThis = new Proxy(real, {
                get: function(t, k) {
                    if (k !== 'getRadius') { plain = false; return t[k]; }
                    return function() {
                        if (arguments[0] !== watchedData) plain = false;
                        return e.radius = t.getRadius(data);
                    };
                },
                set: function(t, k, v) { plain = false; t[k] = v; return true; }
            });
            Math.random = function() { rolls++; return random.call(Math); };
            try { e.bitmap = paint.call(watchedThis, watchedData); }
            finally { Math.random = random; }
            if (plain && !rolls && e.radius === e.radius && e.bitmap instanceof Bitmap && usable(e.bitmap)) kept.push(e);
            return e.bitmap;
        };
        if (on.indexOf('shared lights') < 0) on.push('shared lights');
    }
    shareLights('Sprite_RadialLight');
    shareLights('Sprite_ConicalLight');

    // EnhancedTpSystem searches the notes of all traits of a battler for its TP
    // mode, about eight times for one update of one gauge.
    var BB = typeof Game_BattlerBase === 'function' && Game_BattlerBase.prototype;
    if (VisuMZ.EnhancedTP && BB && typeof BB.tpMode === 'function' && typeof Sprite_Gauge === 'function') {
        var mode = BB.tpMode, update = Sprite_Gauge.prototype.update, depth = 0, who = null, answer;
        var forget = function() { who = null; };
        ['refresh', 'changeTpMode', 'initEnhancedTP'].forEach(function(k) {
            [Game_BattlerBase, Game_Battler, Game_Actor, Game_Enemy].forEach(function(c) {
                if (!Object.prototype.hasOwnProperty.call(c.prototype, k)) return;
                var f = c.prototype[k];
                c.prototype[k] = function() {
                    forget();
                    try { return f.apply(this, arguments); }
                    finally { forget(); }
                };
            });
        });
        BB.tpMode = function() {
            if (!depth) return mode.call(this);
            if (who === this) {
                if (window.__hrpgCheckVisuMz && answer !== mode.call(this)) differs('TP mode');
                return answer;
            }
            var v = mode.call(this);
            who = this;
            return answer = v;
        };
        Sprite_Gauge.prototype.update = function() {
            if (this._statusType !== 'tp') return update.apply(this, arguments);
            forget();
            depth++;
            try { return update.apply(this, arguments); }
            finally { depth--; forget(); }
        };
        on.push('TP mode');
    }
    if (on.length) console.log('[visumz-fast] on: ' + on.join(', '));
}

// MoviePicture marks a film picture as ready when its film has loaded and plays it at
// the end of the spriteset's update. Erased in between (the player skips the opening, or
// the film has already ended) the picture has no film any more and play() stopped the
// game with an error. A picture erased while its film loads also stayed "loading" for
// good and held back every later film. (Demons Roots)
function __hrpgFixMoviePicture() {
    var P = typeof Sprite_Picture === 'function' && Sprite_Picture.prototype;
    if (!P || P.__hrpgFilmGuard || typeof P.startVideo !== 'function' ||
        typeof P.isPrepared !== 'function' || typeof P.isLoading !== 'function' ||
        typeof P.clearVideo !== 'function' || typeof P.isVideoPicture !== 'function' ||
        String(P.startVideo).indexOf('_bitmap.play()') < 0) return;
    P.__hrpgFilmGuard = true;
    var start = P.startVideo, clear = P.clearVideo;
    P.startVideo = function() {
        if (!this.isVideoPicture()) { this._loadingState = null; return; }
        return start.apply(this, arguments);
    };
    P.clearVideo = function() {
        var film = this.isVideoPicture(), r = clear.apply(this, arguments);
        if (film && !this.bitmap) this._loadingState = null;
        return r;
    };
}

// Apply once every plugin has loaded: at the first Scene_Boot (or, if a plugin
// replaced Scene_Boot.start without calling it, the first Scene_Map) start.
(function() {
    var bootStart = Scene_Boot.prototype.start;
    Scene_Boot.prototype.start = function() {
        __hrpgFixMoviePicture();
        __hrpgApplyLogicFast();
        __hrpgApplyBattleFast();
        __hrpgApplyMapLightFast();
        __hrpgApplyVisuMzFast();
        return bootStart.apply(this, arguments);
    };
    var mapStart = Scene_Map.prototype.start;
    Scene_Map.prototype.start = function() {
        __hrpgFixMoviePicture();
        __hrpgApplyLogicFast();
        __hrpgApplyBattleFast();
        return mapStart.apply(this, arguments);
    };
    // Memoize DataManager.isDatabaseLoaded() once it returns true so plugins without
    // one-time guards (e.g. Archeia_Steamworks, YED_SideviewBattler, YEP_KeyboardConfig,
    // HIME_SyncSaveData, YEP_TargetCore) do not re-scan the entire database every frame
    // while Scene_Boot waits on images/audio. Reset if loadDatabase() is called again.
    if (typeof DataManager !== 'undefined' &&
        typeof DataManager.isDatabaseLoaded === 'function' &&
        !DataManager.__hrpgDbLoadedMemo) {
        DataManager.__hrpgDbLoadedMemo = true;
        var origDbLoaded = DataManager.isDatabaseLoaded;
        var dbLoadedOnce = false;
        if (typeof DataManager.loadDatabase === 'function') {
            var origLoadDb = DataManager.loadDatabase;
            DataManager.loadDatabase = function() {
                dbLoadedOnce = false;
                return origLoadDb.apply(this, arguments);
            };
        }
        DataManager.isDatabaseLoaded = function() {
            if (dbLoadedOnce) return true;
            var r = origDbLoaded.apply(this, arguments);
            if (r) dbLoadedOnce = true;
            return r;
        };
        console.log('[logic-fast] DataManager.isDatabaseLoaded memo on');
    }

    if (typeof SceneManager !== 'undefined' && typeof SceneManager.run === 'function') {
        var origRun = SceneManager.run;
        SceneManager.run = function(sceneClass) {
            // Vita runtime is Canvas2D: override any plugin (e.g. OMORI) that forces
            // 'webgl' in preferableRendererType() or throws in checkWebGL().
            if (typeof Graphics !== 'undefined' && typeof Graphics.hasWebGL === 'function' && !Graphics.hasWebGL()) {
                SceneManager.preferableRendererType = function() { return 'canvas'; };
                SceneManager.checkWebGL = function() {};
            }
            if (typeof SceneManager.catchException === 'function' && !SceneManager.__hrpgCatchLogged) {
                SceneManager.__hrpgCatchLogged = true;
                var origCatch = SceneManager.catchException;
                SceneManager.catchException = function(e) {
                    console.error('[SceneManager.catchException] ' + (e && e.stack ? e.stack : String(e)));
                    return origCatch.apply(this, arguments);
                };
            }
            return origRun.apply(this, arguments);
        };
    }
})();

// Character logic shortcuts for the YEP_SlipperyTiles, YED_Tiled and OMORI
// plugin stacks. Each one is enabled only when every method it stands in for
// has the known source (FNV-1a of the comment- and whitespace-free text);
// any other code keeps the plugins' own functions. Nothing is stored on game
// objects that the stock code would not store.
function __hrpgApplyCharLogicFast() {
    if (window.__hrpgCharLogicFast) return;
    window.__hrpgCharLogicFast = true;
    if (typeof Game_CharacterBase !== 'function' || typeof Game_Map !== 'function') return;
    var FL = window.__hrpgFlags || (window.__hrpgFlags = {});
    function srcLet(f) {
        return f ? String(f).replace(/\/\*[\s\S]*?\*\//g, '').replace(/\/\/[^\n]*/g, '').replace(/\b(?:const|let)\b/g, 'var').replace(/\s+/g, '') : '';
    }
    function hof(f) {
        if (typeof f !== 'function') return '';
        var s = srcLet(f), h = 0x811c9dc5;
        for (var i = 0; i < s.length; i++) { h ^= s.charCodeAt(i); h = Math.imul(h, 16777619) >>> 0; }
        return h.toString(16);
    }
    var CB = Game_CharacterBase.prototype, GM = Game_Map.prototype;
    var stats = window.__hrpgCharLogicStats = { slipHit: 0, slipMiss: 0, slipCheck: 0, slipBad: 0, reflFast: 0, evFast: 0, evSlow: 0, evOff: '' };

    // 1. YEP_SlipperyTiles: Game_Map.isSlippery(x, y) reads the region, the
    // terrain tag (every layer of the tile) and the tileset's list. Characters
    // ask it two or three times a tick (pattern, realMoveSpeed, slipperyPose).
    // The answer per tile is cached for one map, tileset and Tiled level; every
    // 128th answer is checked against the plugin's own code, and a mismatch
    // turns the cache off for good.
    var slipOrig = GM.isSlippery;
    if (hof(slipOrig) === '875903f9' && hof(GM.isValid) === '6e819b11' && hof(GM.tileset) === '8989fc20' &&
            typeof Yanfly === 'object' && Yanfly.Param && typeof Int8Array === 'function') {
        var sc = { map: null, data: null, mapId: -1, tsId: -1, level: -1, regions: null, slip: null, slipLen: -1, region: null, w: 0, h: 0, cells: null };
        var slipBroken = false;
        // Game_Unit.inBattle read as a field when stock.
        var partyInBattleStock = typeof Game_Unit === 'function' && typeof Game_Party === 'function' &&
            Game_Party.prototype.inBattle === Game_Unit.prototype.inBattle &&
            srcLet(Game_Unit.prototype.inBattle) === 'function(){returnthis._inBattle;}';
        var validFrame = -1;   // Graphics.frameCount at the last full validation
        GM.isSlippery = function(mx, my) {
            // The full key (map size, tileset list, slip parameters) is checked
            // once a frame; later calls in the same frame only check the fields
            // a transfer, tileset change or level change sets.
            if (validFrame === Graphics.frameCount && sc.map === this && this === $gameMap && sc.data === $dataMap &&
                    sc.tsId === this._tilesetId && sc.level === this.currentMapLevel && sc.regions === this._regions &&
                    !slipBroken && !FL.noSlipCache && (mx | 0) === mx && (my | 0) === my &&
                    mx >= 0 && my >= 0 && mx < sc.w && my < sc.h &&
                    partyInBattleStock && !$gameParty._inBattle) {
                var vf = sc.cells[my * sc.w + mx];
                if (vf >= 0 && (++stats.slipCheck & 127) !== 0) return vf === 1;
            }
            if (slipBroken || FL.noSlipCache || this !== $gameMap || (mx | 0) !== mx || (my | 0) !== my) return slipOrig.call(this, mx, my);
            if ($gameParty.inBattle()) return false;
            var w = this.width(), h = this.height();
            if (mx < 0 || my < 0 || mx >= w || my >= h) return slipOrig.call(this, mx, my);
            var ts = this.tileset();
            if (!ts) return false;
            if (sc.map !== this || sc.data !== $dataMap || sc.mapId !== this._mapId || sc.tsId !== this._tilesetId ||
                    sc.level !== this.currentMapLevel || sc.regions !== this._regions || sc.slip !== ts.slippery ||
                    sc.slipLen !== (ts.slippery ? ts.slippery.length : -1) || sc.region !== Yanfly.Param.SlipRegion ||
                    sc.w !== w || sc.h !== h) {
                sc.map = this; sc.data = $dataMap; sc.mapId = this._mapId; sc.tsId = this._tilesetId;
                sc.level = this.currentMapLevel; sc.regions = this._regions; sc.slip = ts.slippery;
                sc.slipLen = ts.slippery ? ts.slippery.length : -1; sc.region = Yanfly.Param.SlipRegion;
                sc.w = w; sc.h = h; sc.cells = new Int8Array(w * h); sc.cells.fill(-1);
            }
            validFrame = Graphics.frameCount;
            var i = my * w + mx, v = sc.cells[i];
            if (v >= 0) {
                stats.slipHit++;
                if ((++stats.slipCheck & 127) === 0) {
                    var real = slipOrig.call(this, mx, my) ? 1 : 0;
                    if (real !== v) {
                        slipBroken = true; stats.slipBad++;
                        console.log('[logic-fast] slippery tile cache off: map ' + this._mapId + ' ' + mx + ',' + my + ' changed');
                        return !!real;
                    }
                }
                return v === 1;
            }
            stats.slipMiss++;
            var r = slipOrig.call(this, mx, my);
            sc.cells[i] = r ? 1 : 0;
            return r;
        };
        GM.isSlippery.__hrpgOrig = slipOrig;
        console.log('[logic-fast] slippery tile cache on');
    }

    // 2. YED_Tiled: every character runs updateReflection each tick, which
    // walks the map's reflection areas and replaces character.reflections
    // with a new array. On a map without reflection areas (or not a Tiled
    // map) that is always an empty array; keep the one the character has.
    var reflOrig = CB.updateReflection;
    if (hof(reflOrig) === '48590268' && hof(GM.isOnReflection) === 'bd928b3b' && hof(GM.isTiledMap) === '2dc6f0e1') {
        var f_isOn = GM.isOnReflection, f_isTiled = GM.isTiledMap;
        CB.updateReflection = function() {
            var m = $gameMap;
            if (!FL.noReflFast && m && m.isOnReflection === f_isOn && m.isTiledMap === f_isTiled &&
                    (!m.tiledData || m._reflection.length === 0)) {
                var r = this.reflections;
                if (!(r && r.constructor === Array && r.length === 0)) this.reflections = [];
                stats.reflFast++;
                return;
            }
            return reflOrig.call(this);
        };
        CB.updateReflection.__hrpgOrig = reflOrig;
        console.log('[logic-fast] empty reflection update on');
    }

    // 3. OMORI map events standing still. Each tick every event runs about 40
    // calls through Omori BASE, Character_Movement_Graphics, YED_Tiled,
    // smart_path, YEP_MoveRouteCore, YEP_StopMapMovement, YEP_EventProxActivate
    // and YEP_EventChasePlayer. For an event that is not moving, jumping,
    // locked, pathing, on a forced route, spinning, frame-animating, chasing,
    // fleeing, auto-run or parallel, and has the fixed move type, all of that
    // comes down to: the stop counter, the animation counter (with the
    // game's own pattern and wait), the reflection update, and the alert and
    // return counters. Every function on that path is checked by source at
    // install and by identity on each tick and each event.
    (function() {
        var GE = typeof Game_Event === 'function' ? Game_Event.prototype : null;
        var GC = typeof Game_Character === 'function' ? Game_Character.prototype : null;
        var fail = '';
        function need(o, k, h) { if (!fail && hof(o && o[k]) !== h) fail = k + ' ' + hof(o && o[k]); }
        if (!GE || !GC) return;
        if (typeof _TDS_ !== 'object' || !_TDS_.OmoriBASE || !_TDS_.CharacterMovementGraphics || typeof Yanfly !== 'object' ||
                !Yanfly.ECP || !Yanfly.MoveRoute || !Yanfly.EvPrAc || !Yanfly.Stop) return;
        if (Object.prototype.hasOwnProperty.call(GC, 'update')) { stats.evOff = 'Game_Character.update'; return; }
        need(GM, 'updateEvents', '9b855b3d');
        need(CB, 'update', '4e0059ef');
        need(_TDS_.OmoriBASE, 'Game_CharacterBase_update', '94a357a2');
        need(_TDS_.CharacterMovementGraphics, 'Game_CharacterBase_update', '5da6759c');
        need(CB, 'updateSpinning', '97c2f19a');
        need(CB, 'updateCustomFrameAnimation', 'f45e02c1');
        need(CB, 'updateMovementGraphics', 'b9a2bb7e');
        need(CB, 'canUpdateMovementGraphics', 'ad064f74');
        need(CB, 'updateStop', 'e99382da');
        need(GE, 'updateStop', '1ba14a2c');
        need(GC, 'updateStop', '6e7b9703');
        need(GE, 'updateSelfMovement', 'b2096da4');
        need(Yanfly.MoveRoute, 'Game_Event_updateSelfMovement', '4e5c1436');
        need(GE, 'preventSelfMovement', '2b0aaaf6');
        need(GE, 'update', '855997cf');
        need(Yanfly.ECP, 'Game_Event_update', 'f846c67c');
        need(GE, 'checkEventTriggerAuto', '4dd66750');
        need(GE, 'updateParallel', '1e702d84');
        need(GE, 'updateAlert', '9a75717a');
        need(GE, 'alertConditions', '672f3d4b');
        need(GE, 'updateReturnPhase', '1c15544a');
        need(CB, 'updateAnimation', '2b67c0ca');
        need(CB, 'updateAnimationCount', '4c0ee278');
        need(CB, 'isStopping', 'edda339f');
        need(CB, 'isMoving', '2a7e0c67');
        need(CB, 'isJumping', '6e6f4cf');
        need(GC, 'isMoveRouteForcing', '2f0c2f48');
        need(CB, 'hasStepAnime', '7d479868');
        var inherit = ['updateSpinning', 'updateCustomFrameAnimation', 'updateMovementGraphics', 'canUpdateMovementGraphics',
                       'updateReflection', 'updateAnimation', 'updateAnimationCount', 'isStopping', 'isMoving', 'isJumping', 'hasStepAnime'];
        for (var ii = 0; ii < inherit.length && !fail; ii++) {
            if (GE[inherit[ii]] !== CB[inherit[ii]]) fail = 'Game_Event overrides ' + inherit[ii];
        }
        if (fail) { stats.evOff = fail; console.log('[logic-fast] OMORI still events off: ' + fail); return; }
        var p = {
            geUpdate: GE.update, geStop: GE.updateStop, gcStop: GC.updateStop, cbStop: CB.updateStop, usm: GE.updateSelfMovement,
            prevent: GE.preventSelfMovement, trig: GE.checkEventTriggerAuto, par: GE.updateParallel, alert: GE.updateAlert,
            alertCond: GE.alertConditions, ret: GE.updateReturnPhase, cbUpdate: CB.update, spin: CB.updateSpinning,
            custom: CB.updateCustomFrameAnimation, mg: CB.updateMovementGraphics, canMg: CB.canUpdateMovementGraphics,
            refl: CB.updateReflection, anim: CB.updateAnimation, animCount: CB.updateAnimationCount, stopping: CB.isStopping,
            moving: CB.isMoving, jumping: CB.isJumping, forcing: GC.isMoveRouteForcing, step: CB.hasStepAnime,
            mrcUsm: Yanfly.MoveRoute.Game_Event_updateSelfMovement, ecpUpd: Yanfly.ECP.Game_Event_update,
            omoriInner: _TDS_.OmoriBASE.Game_CharacterBase_update, cmgInner: _TDS_.CharacterMovementGraphics.Game_CharacterBase_update
        };
        function sm(a, b) { return a === b || (!!a && a.__profOriginal === b); }
        function protoValid() {
            return sm(GE.update, p.geUpdate) && sm(GE.updateStop, p.geStop) && sm(GC.updateStop, p.gcStop) && sm(CB.updateStop, p.cbStop) &&
                sm(GE.updateSelfMovement, p.usm) && sm(GE.preventSelfMovement, p.prevent) && sm(GE.checkEventTriggerAuto, p.trig) &&
                sm(GE.updateParallel, p.par) && sm(GE.updateAlert, p.alert) && sm(GE.alertConditions, p.alertCond) &&
                sm(GE.updateReturnPhase, p.ret) && sm(CB.update, p.cbUpdate) && sm(CB.updateSpinning, p.spin) &&
                sm(CB.updateCustomFrameAnimation, p.custom) && sm(CB.updateMovementGraphics, p.mg) &&
                sm(CB.canUpdateMovementGraphics, p.canMg) && sm(CB.updateReflection, p.refl) && sm(CB.updateAnimation, p.anim) &&
                sm(CB.updateAnimationCount, p.animCount) && sm(CB.isStopping, p.stopping) && sm(CB.isMoving, p.moving) &&
                sm(CB.isJumping, p.jumping) && sm(GC.isMoveRouteForcing, p.forcing) && sm(CB.hasStepAnime, p.step) &&
                !Object.prototype.hasOwnProperty.call(GC, 'update') &&
                sm(Yanfly.MoveRoute.Game_Event_updateSelfMovement, p.mrcUsm) && sm(Yanfly.ECP.Game_Event_update, p.ecpUpd) &&
                sm(_TDS_.OmoriBASE.Game_CharacterBase_update, p.omoriInner) &&
                sm(_TDS_.CharacterMovementGraphics.Game_CharacterBase_update, p.cmgInner);
        }
        var nearSrc = srcLet(CB.isNearTheScreen);
        var nearOk = GE.isNearTheScreen === CB.isNearTheScreen &&
            (nearSrc === 'function(){vargw=Graphics.width;vargh=Graphics.height;vartw=$gameMap.tileWidth();varth=$gameMap.tileHeight();varpx=this.scrolledX()*tw+tw/2-gw/2;varpy=this.scrolledY()*th+th/2-gh/2;returnpx>=-gw&&px<=gw&&py>=-gh&&py<=gh;}' ||
             nearSrc === 'function(ax,ay){vargw=Graphics.width;vargh=Graphics.height;vartw=$gameMap.tileWidth();varth=$gameMap.tileHeight();varpx=this.scrolledX()*tw+tw/2-gw/2;varpy=this.scrolledY()*th+th/2-gh/2;returnpx>=-gw&&px<=gw&&py>=-gh&&py<=gh;}');
        var proxOk = typeof Game_Player === 'function' && Game_Player.prototype &&
            srcLet(GE.meetEventProximityConditions) === 'function(parallel){if(!parallel&&$gameMap.isEventRunning())returnfalse;if(!parallel&&$gameMap.isAnyEventStarting())returnfalse;if(!this._activationType||this._activationType===\'none\')returntrue;return$gamePlayer.meetPlayerProximityConditions(this);}' &&
            srcLet(Game_Player.prototype.meetPlayerProximityConditions).indexOf('if(ev._activationType===\'radius\')') > 0 &&
            srcLet(Game_Player.prototype.meetPlayerProximityConditions).indexOf('elseif(ev._activationType===\'square\'){returnev._activationDist>=Math.abs(ev.deltaXFrom(this.x))&&ev._activationDist>=Math.abs(ev.deltaYFrom(this.y));}') > 0;
        var nearRef = CB.isNearTheScreen;
        var proxEvRef = GE.meetEventProximityConditions;
        var proxPlRef = typeof Game_Player === 'function' && Game_Player.prototype ? Game_Player.prototype.meetPlayerProximityConditions : null;
        function still(ev) {
            if (ev.constructor !== Game_Event || ev._realX !== ev._x || ev._realY !== ev._y || (ev._jumpCount > 0) ||
                ev._locked || ev._target || ev._targetX != null || ev._moveRouteForcing ||
                ev._isAlwaysUpdateMovement === undefined || (ev._spinCount > 0) ||
                ev._customFrameAnimation || ev._trigger === 3 || ev._chasePlayer || ev._fleePlayer) return false;
            if (ev._moveType !== 0) {
                if (!nearOk || ev._isAlwaysUpdateMovement || ev.isNearTheScreen !== nearRef || ev.isNearTheScreen()) return false;
            }
            if (ev._interpreter) {
                if (!proxOk || ev._activationType !== 'square' || !(ev._activationDist >= 0) ||
                    ev.meetEventProximityConditions !== proxEvRef ||
                    typeof $gamePlayer !== 'object' || !$gamePlayer || $gamePlayer.meetPlayerProximityConditions !== proxPlRef) return false;
                if (Math.abs($gameMap.deltaX(ev._x, $gamePlayer._x)) <= ev._activationDist &&
                    Math.abs($gameMap.deltaY(ev._y, $gamePlayer._y)) <= ev._activationDist) return false;
            }
            return sm(ev.update, p.geUpdate) && sm(ev.updateStop, p.geStop) && sm(ev.updateSelfMovement, p.usm) &&
                sm(ev.preventSelfMovement, p.prevent) && sm(ev.checkEventTriggerAuto, p.trig) && sm(ev.updateParallel, p.par) &&
                sm(ev.updateAlert, p.alert) && sm(ev.alertConditions, p.alertCond) && sm(ev.updateReturnPhase, p.ret) &&
                sm(ev.updateSpinning, p.spin) && sm(ev.updateCustomFrameAnimation, p.custom) &&
                sm(ev.updateMovementGraphics, p.mg) && sm(ev.canUpdateMovementGraphics, p.canMg) &&
                sm(ev.updateAnimation, p.anim) && sm(ev.updateAnimationCount, p.animCount) &&
                sm(ev.isStopping, p.stopping) && sm(ev.isMoving, p.moving) && sm(ev.isJumping, p.jumping) &&
                sm(ev.isMoveRouteForcing, p.forcing) && sm(ev.hasStepAnime, p.step);
        }
        if (FL.exposeChecks) { window.__hrpgStillCheck = still; window.__hrpgStillProto = protoValid; }
        // The animation step of a still event asks isOriginalPattern() and
        // animationWait(); through ExtraMovementFrames and YEP_SlipperyTiles
        // that is about 20 calls and two slippery lookups. With the known
        // sources (stock MV under both plugins) the same answers come from
        // the event's fields and one slippery lookup.
        var inl = null;
        (function() {
            var M = typeof ModernAlgebra === 'object' && ModernAlgebra.EMF, S = Yanfly.Slip;
            if (!M || !S || FL.noStillInline) return;
            // OMORI loads YEP_SlipperyTiles after ExtraMovementFrames: pattern is
            // Slip -> EMF -> stock; the other three are EMF -> stock or Slip -> stock.
            var ok = hof(CB.isOriginalPattern) === '13d20365' && hof(CB.pattern) === 'd19f29d9' &&
                hof(CB.animationWait) === '73fc0a22' && hof(CB.isEmfCharacter) === '6e3ba8ed' &&
                hof(M.GameCharacterBase_isOriginalpattern) === '955d6d2e' && hof(M.GameCharacterBase_pattern) === '711e9c68' &&
                hof(M.GameCharacterBase_animationWait) === '46625ad0' && hof(CB.realMoveSpeed) === '93e8c852' &&
                hof(S.Game_CharacterBase_realMoveSpeed) === '1b965b05' && hof(S.Game_CharacterBase_pattern) === 'bc6bfbc7' &&
                hof(CB.slipperyPose) === '39cae7b7' && hof(CB.onSlipperyFloor) === '92adf955' && hof(CB.isDashing) === 'ad064f74';
            // Events use MV's own Game_Event.isOriginalPattern (pattern() === _originalPattern).
            ok = ok && hof(GE.isOriginalPattern) === 'b9d45bd3';
            var names = ['pattern', 'animationWait', 'isEmfCharacter', 'realMoveSpeed', 'slipperyPose', 'onSlipperyFloor', 'isDashing'];
            for (var q = 0; q < names.length && ok; q++) if (GE[names[q]] !== CB[names[q]] || GC[names[q]] !== CB[names[q]]) ok = false;
            if (!ok) {
                console.log('[logic-fast] OMORI still animation inline off: ' + [
                    'iop=' + hof(CB.isOriginalPattern), 'pat=' + hof(CB.pattern), 'aw=' + hof(CB.animationWait), 'emf=' + hof(CB.isEmfCharacter),
                    'emfIop=' + hof(M.GameCharacterBase_isOriginalpattern), 'emfPat=' + hof(M.GameCharacterBase_pattern),
                    'emfAw=' + hof(M.GameCharacterBase_animationWait), 'rms=' + hof(CB.realMoveSpeed), 'slipRms=' + hof(S.Game_CharacterBase_realMoveSpeed),
                    'slipPat=' + hof(S.Game_CharacterBase_pattern), 'pose=' + hof(CB.slipperyPose), 'floor=' + hof(CB.onSlipperyFloor),
                    'dash=' + hof(CB.isDashing)].join(' '));
                ['isOriginalPattern', 'pattern', 'animationWait', 'realMoveSpeed'].forEach(function (k) { console.log('[logic-fast]   ' + k + ' ' + srcLet(CB[k]).slice(0, 220)); });
                return;
            }
            inl = { iop: GE.isOriginalPattern, pat: CB.pattern, aw: CB.animationWait, emf: CB.isEmfCharacter, rms: CB.realMoveSpeed,
                    pose: CB.slipperyPose, floor: CB.onSlipperyFloor, dash: CB.isDashing, emfIop: M.GameCharacterBase_isOriginalpattern,
                    emfPat: M.GameCharacterBase_pattern, emfAw: M.GameCharacterBase_animationWait, slipRms: S.Game_CharacterBase_realMoveSpeed,
                    slipPat: S.Game_CharacterBase_pattern };
            console.log('[logic-fast] OMORI still animation inline on');
        })();
        function inlValid() {
            var M = ModernAlgebra.EMF, S = Yanfly.Slip;
            return CB.pattern === inl.pat && CB.animationWait === inl.aw &&
                CB.isEmfCharacter === inl.emf && CB.realMoveSpeed === inl.rms && CB.slipperyPose === inl.pose &&
                CB.onSlipperyFloor === inl.floor && CB.isDashing === inl.dash && M.GameCharacterBase_isOriginalpattern === inl.emfIop &&
                M.GameCharacterBase_pattern === inl.emfPat && M.GameCharacterBase_animationWait === inl.emfAw &&
                S.Game_CharacterBase_realMoveSpeed === inl.slipRms && S.Game_CharacterBase_pattern === inl.slipPat &&
                GE.pattern === inl.pat && GE.animationWait === inl.aw && GE.isOriginalPattern === inl.iop &&
                GE.realMoveSpeed === inl.rms && GE.isDashing === inl.dash && GE.onSlipperyFloor === inl.floor;
        }
        // Active-event partition for OMORI still events: completely inert
        // fixed events (stopCount >= 2, not slippery, not stepping, no active
        // alert/return timers, no map reflection zones) are moved out of the
        // per-tick scan list and woken immediately on any mutating method.
        var omoriActMap = typeof WeakMap === 'function' && typeof WeakSet === 'function' ? new WeakMap() : null;
        function wakeOmoriEvent(ev) {
            if (!omoriActMap || !ev || typeof $gameMap === 'undefined' || !$gameMap) return;
            var st = omoriActMap.get($gameMap);
            if (st && st.inert.has(ev)) {
                st.inert.delete(ev);
                st.active.push(ev);
            }
        }
        if (omoriActMap) {
            var hookOmoriWake = function(proto, names) {
                if (!proto) return;
                for (var hi = 0; hi < names.length; hi++) {
                    var hk = names[hi], horig = proto[hk];
                    if (typeof horig !== 'function') continue;
                    (function(fn, key) {
                        proto[key] = function() {
                            if (this && this.constructor === Game_Event) wakeOmoriEvent(this);
                            return fn.apply(this, arguments);
                        };
                    })(horig, hk);
                }
            };
            hookOmoriWake(GE, ['setupPage', 'start', 'erase', 'lock', 'unlock',
                'setAlertLock', 'chasePlayer', 'fleePlayer', 'activateAlert', 'returnToOrigin',
                'startEventChase', 'startEventFlee', 'startReturnPhase']);
            hookOmoriWake(GC, ['forceMoveRoute', 'setMoveRoute']);
            hookOmoriWake(CB, ['setPosition', 'locate', 'jump', 'moveStraight', 'moveDiagonally',
                'setStepAnime', 'setMoveType', 'setMoveSpeed', 'setPattern', 'setDirection',
                'setPriorityType', 'startSpin', 'startCustomFrameAnimation', 'setTarget']);
        }
        var origUpdateEvents = GM.updateEvents;
        GM.updateEvents = function() {
            if (FL.noOmoriStill || !protoValid()) return origUpdateEvents.call(this);
            var evs = this._events;
            var useInl = inl !== null && !FL.noStillInline && inlValid();
            var slipFrame = Yanfly.Param.SlipFrame, slipSpeed = Yanfly.Param.SlipSpeed;
            var noRefl = !this.tiledData || !this._reflection || this._reflection.length === 0;
            var useAct = omoriActMap !== null && !FL.noOmoriActive && useInl;
            var st = null, list, i, ev;
            if (useAct) {
                var reflLen = (this.tiledData && this._reflection) ? this._reflection.length : 0;
                st = omoriActMap.get(this);
                if (!st || st.evs !== evs || st.len !== evs.length || st.tsId !== this._tilesetId ||
                    st.level !== this.currentMapLevel || st.reflLen !== reflLen) {
                    var act = [];
                    for (var ai = 0, al = evs.length; ai < al; ai++) {
                        if (evs[ai]) act.push(evs[ai]);
                    }
                    st = { evs: evs, len: evs.length, tsId: this._tilesetId, level: this.currentMapLevel,
                           reflLen: reflLen, active: act, inert: new WeakSet() };
                    omoriActMap.set(this, st);
                }
                list = st.active;
            } else {
                list = this.events();
            }
            for (i = 0; i < list.length; ++i) {
                ev = list[i];
                if (!ev) continue;
                if (!still(ev)) { stats.evSlow++; ev.update(); continue; }
                stats.evFast++;
                // Game_CharacterBase.update -> Game_Event.updateStop -> smart_path updateStop
                ev._stopCount++;
                // Game_CharacterBase.updateAnimation, not moving
                var canParkInert = false;
                if (useInl && !ev._isEmfCharacter && ev.pattern === inl.pat && ev.animationWait === inl.aw &&
                        ev.isOriginalPattern === inl.iop && ev.realMoveSpeed === inl.rms && ev.onSlipperyFloor === inl.floor &&
                        ev.isDashing === inl.dash && ev.slipperyPose === inl.pose) {
                    var slip = this.isSlippery(ev._x, ev._y);
                    var pt = (slip && !ev._stepAnime) ? slipFrame : (ev._pattern < 3 ? ev._pattern : 1);
                    if (ev._stepAnime || pt !== ev._originalPattern) ev._animationCount++;
                    var spd = (slip && slipSpeed > 0) ? slipSpeed : ev._moveSpeed;
                    if (ev._animationCount >= (9 - spd) * 3) {
                        ev.updatePattern();
                        ev._animationCount = 0;
                    } else if (!slip && !ev._stepAnime && pt === ev._originalPattern && ev._animationCount === 0) {
                        canParkInert = true;
                    }
                } else {
                    if (ev._stepAnime || !ev.isOriginalPattern()) ev._animationCount++;
                    if (ev._animationCount >= ev.animationWait()) {
                        ev.updatePattern();
                        ev._animationCount = 0;
                    }
                }
                // YED_Tiled
                if (noRefl) {
                    var rr = ev.reflections;
                    if (!(rr && rr.constructor === Array && rr.length === 0)) ev.reflections = [];
                } else {
                    ev.updateReflection();
                }
                // YEP_EventChasePlayer updateAlert / updateReturnPhase
                if (!ev._erased) {
                    ev._alertLock--;
                    if (ev._alertPlayer) ev._alertTimer--;
                }
                if (ev._returnPhase) ev._returnFrames--;
                if (useAct && canParkInert && noRefl && ev._moveType === 0 && !ev._interpreter &&
                    ev._stopCount >= 2 &&
                    !ev._alertPlayer && (ev._erased || ev._alertLock <= 0) && !ev._returnPhase) {
                    st.inert.add(ev);
                    var lastEv = list.pop();
                    if (i < list.length) { list[i] = lastEv; i--; }
                }
            }
            var ces = this._commonEvents, clen = ces.length;
            for (i = 0; i < clen; ++i) {
                ev = ces[i];
                if (ev) ev.update();
            }
        };
        GM.updateEvents.__hrpgOrig = origUpdateEvents;
        console.log('[logic-fast] OMORI still events on (activePartition=' + !!omoriActMap + ')');
    })();

    // 4. Zero-alloc Game_Follower.actor cache for OMORI's party lookup:
    // Omori BASE overrides Game_Party.allMembers (checking isInFaraway()),
    // which makes Game_Follower.actor -> battleMembers() allocate 3 arrays
    // ~39 times per tick. Cache the battle-member list per frame+party state.
    (function() {
        var GF = typeof Game_Follower === 'function' ? Game_Follower.prototype : null;
        var GP = typeof Game_Party === 'function' ? Game_Party.prototype : null;
        var GB = typeof Game_BattlerBase === 'function' ? Game_BattlerBase.prototype : null;
        if (!GF || !GP || !GB || FL.noOmoriFollowerCache) return;
        if (hof(GF.actor) !== '2fc4d566' || hof(GP.battleMembers) !== '3ab4ebd3' ||
            hof(GP.allMembers) !== '83f3066b' ||
            srcLet(GP.isInFaraway) !== 'function(){return$gameSwitches.value(7);}' ||
            srcLet(GB.isAppeared) !== 'function(){return!this.isHidden();}' ||
            srcLet(GB.isHidden) !== 'function(){returnthis._hidden;}') return;
        var origActor = GF.actor, origBm = GP.battleMembers, origAll = GP.allMembers, origFar = GP.isInFaraway;
        var origMax = GP.maxBattleMembers;
        var cacheParty = null, cacheFrame = -1, cacheFar = false, cacheLen = -1, cacheMax = -1;
        var cacheIdsRef = null, cacheRes = [];
        var partyGen = 0;
        ['addActor', 'removeActor', 'swapOrder', 'setupStartingMembers', 'setupBattleTestMembers'].forEach(function(m) {
            if (typeof GP[m] === 'function') {
                var o = GP[m];
                GP[m] = function() { partyGen++; return o.apply(this, arguments); };
            }
        });
        ['hide', 'appear'].forEach(function(m) {
            if (typeof GB[m] === 'function') {
                var o = GB[m];
                GB[m] = function() { partyGen++; return o.apply(this, arguments); };
            }
        });
        var cacheGen = -1;
        GF.actor = function() {
            var gp = $gameParty;
            if (FL.noOmoriFollowerCache || !gp || gp.battleMembers !== origBm || gp.allMembers !== origAll ||
                gp.isInFaraway !== origFar || gp.maxBattleMembers !== origMax) {
                return origActor.call(this);
            }
            var fc = typeof Graphics !== 'undefined' ? (Graphics.frameCount | 0) : -1;
            var far = !!$gameSwitches.value(7);
            var ids = gp._actors, n = ids ? ids.length : 0;
            if (cacheParty !== gp || cacheFrame !== fc || cacheGen !== partyGen || cacheFar !== far ||
                cacheIdsRef !== ids || cacheLen !== n) {
                cacheParty = gp; cacheFrame = fc; cacheGen = partyGen; cacheFar = far;
                cacheIdsRef = ids; cacheLen = n;
                cacheMax = gp.maxBattleMembers();
                var lim = n < cacheMax ? n : cacheMax;
                cacheRes.length = 0;
                for (var i = 0; i < lim; i++) {
                    var actor = $gameActors.actor(ids[i]);
                    if (far && actor && actor._farawayActorId) actor = $gameActors.actor(actor._farawayActorId);
                    if (actor && !actor._hidden) cacheRes.push(actor);
                }
            }
            return cacheRes[this._memberIndex];
        };
        GF.actor.__hrpgOrig = origActor;
        console.log('[logic-fast] OMORI Game_Follower.actor cache on');
    })();

    // Followers without throwaway arrays (every MV game): each path check of an
    // event built three arrays per follower and tile to ask who is visible, 131
    // of the 148 KB a frame on Termina's map 16.
    (function() {
        var GFs = typeof Game_Followers === 'function' ? Game_Followers.prototype : null;
        var GF = typeof Game_Follower === 'function' ? Game_Follower.prototype : null;
        var GP = typeof Game_Party === 'function' ? Game_Party.prototype : null;
        if (!GFs || !GF || !GP || FL.noFollowerArrays) return;
        function one(f, list) { return list.indexOf(srcLet(f)) >= 0; }
        var on = [];
        if (one(GP.allMembers, ['function(){returnthis._actors.map(function(id){return$gameActors.actor(id);});}',
                                'function(){returnthis._actors.map(id=>$gameActors.actor(id));}']) &&
            one(GP.battleMembers, ['function(){returnthis.allMembers().slice(0,this.maxBattleMembers()).filter(function(actor){returnactor.isAppeared();});}'])) {
            var all = GP.allMembers, battle = GP.battleMembers;
            // battleMembers()[n]; every member is still looked up, because the first look creates the actor.
            var nth = function(party, n) {
                var ids = party._actors, limit = party.maxBattleMembers(), seen = 0, found;
                if (!(limit >= 0) || limit !== Math.floor(limit)) return party.battleMembers()[n];
                for (var i = 0, len = ids.length; i < len; i++) {
                    var actor = $gameActors.actor(ids[i]);
                    if (i < limit && actor.isAppeared() && seen++ === n) found = actor;
                }
                return found;
            };
            if (srcLet(GF.actor) === 'function(){return$gameParty.battleMembers()[this._memberIndex];}') {
                var stockActor = GF.actor;
                GF.actor = function() {
                    var party = $gameParty;
                    return party.battleMembers === battle && party.allMembers === all && !FL.noFollowerArrays ?
                        nth(party, this._memberIndex) : stockActor.call(this);
                };
                GF.actor.__hrpgOrig = stockActor;
                on.push('actor');
            }
            if (one(GP.leader, ['function(){returnthis.battleMembers()[0];}'])) {
                var stockLeader = GP.leader;
                GP.leader = function() {
                    return this.battleMembers === battle && this.allMembers === all && !FL.noFollowerArrays ?
                        nth(this, 0) : stockLeader.call(this);
                };
                GP.leader.__hrpgOrig = stockLeader;
                on.push('leader');
            }
        }
        // Asking for the place first gives the same answer and leaves out nearly every "is visible".
        if (one(GFs.visibleFollowers, ['function(){returnthis._data.filter(function(follower){returnfollower.isVisible();},this);}',
                                       'function(){returnthis._data.filter(follower=>follower.isVisible());}']) &&
            one(GFs.isSomeoneCollided, ['function(x,y){returnthis.visibleFollowers().some(function(follower){returnfollower.pos(x,y);},this);}',
                                        'function(x,y){returnthis.visibleFollowers().some(follower=>follower.pos(x,y));}']) &&
            srcLet(GF.isVisible) === 'function(){returnthis.actor()&&$gamePlayer.followers().isVisible();}') {
            var stockCollided = GFs.isSomeoneCollided, visible = GFs.visibleFollowers;
            GFs.isSomeoneCollided = function(x, y) {
                if (this.visibleFollowers !== visible || FL.noFollowerArrays) return stockCollided.call(this, x, y);
                var data = this._data;
                for (var i = 0; i < data.length; i++) if (data[i].pos(x, y) && data[i].isVisible()) return true;
                return false;
            };
            GFs.isSomeoneCollided.__hrpgOrig = stockCollided;
            on.push('collided');
        }
        if (on.length) console.log('[logic-fast] followers without arrays: ' + on.join(' '));
    })();

    // 5. Fast inert-follower path for OMORI's Extra_Followers (14 follower slots):
    // Unused follower slots (no actor, no _graphicsData, stationary, non-free)
    // still run positionAutoMoveDirection + 4 update wrappers + 7 player-attr
    // setters every tick (~1.5 ms/tick across 14 slots). Inline the exact state
    // sync for inert slots after verifying the full prototype chain.
    (function() {
        var GFs = typeof Game_Followers === 'function' ? Game_Followers.prototype : null;
        var GF = typeof Game_Follower === 'function' ? Game_Follower.prototype : null;
        var GC = typeof Game_Character === 'function' ? Game_Character.prototype : null;
        if (!GFs || !GF || !GC || FL.noOmoriFastFollowers) return;
        if (typeof _TDS_ !== 'object' || !_TDS_ || !_TDS_.OmoriBASE || !_TDS_.CharacterMovementGraphics) return;
        if (typeof EXA !== 'object' || !EXA || !EXA.FC) return;
        var gfsStock = 'function(){if(this.areGathering()){if(!this.areMoving()){this.updateMove();}if(this.areGathered()){this._gathering=false;}}this.forEach(function(follower){follower.update();},this);}';
        var gfsOmori = 'function(){if(!this.areGathering()){varlastIndex=0;for(vari=0;i<this._data.length;i++){varfollower=this._data[i];if(!follower.isMoving()){varmoved=follower.updatePositionAutoMove();if(moved){this.updateMove()lastIndex=i+1;};};if(lastIndex>0){for(vari=lastIndex;i<this._data.length;i++){varprevFollower=this._data[i-1];varfollower=this._data[i];follower.chaseCharacter(prevFollower);};};};};_TDS_.OmoriBASE.Game_Followers_update.call(this);}';
        var gfCmg = 'function(){_TDS_.CharacterMovementGraphics.Game_Follower_update.call(this);this.updateToast();}';
        var gfFc = 'function(){if(this.isFree()){Game_Character.prototype.update.call(this);return;};_TDS_.FollowerControl.Game_Follower_update.call(this);}';
        var gfExa = 'function(){if(this._fcRetainAttrib||EXA.FC.followerControl){Game_Character.prototype.update.call(this);}else{EXA.FC.Game_Follower_update.call(this);}}';
        var gfStock = 'function(){Game_Character.prototype.update.call(this);this.setMoveSpeed($gamePlayer.realMoveSpeed());this.setOpacity($gamePlayer.opacity());this.setBlendMode($gamePlayer.blendMode());this.setWalkAnime($gamePlayer.hasWalkAnime());this.setStepAnime($gamePlayer.hasStepAnime());this.setDirectionFix($gamePlayer.isDirectionFixed());this.setTransparent($gamePlayer.isTransparent());}';
        var gfUpdStop = 'function(){if(this._fcEventLock){this.resetStopCount();}Game_Character.prototype.updateStop.call(this);if(!this.isMoveRouteForcing()){this.updateSelfMovement();}}';
        var cmgNext = _TDS_.CharacterMovementGraphics.Game_Follower_update;
        var gfChainOk = srcLet(GF.update) === gfCmg && (
            (srcLet(cmgNext) === gfExa && srcLet(EXA.FC.Game_Follower_update) === gfStock) ||
            (typeof _TDS_.FollowerControl === 'object' && _TDS_.FollowerControl &&
             srcLet(cmgNext) === gfFc && srcLet(_TDS_.FollowerControl.Game_Follower_update) === gfExa &&
             srcLet(EXA.FC.Game_Follower_update) === gfStock)
        );
        if (srcLet(GFs.update) !== gfsOmori ||
            srcLet(_TDS_.OmoriBASE.Game_Followers_update) !== gfsStock ||
            !gfChainOk ||
            srcLet(GF.updateStop) !== gfUpdStop) return;
        var origGfsUpd = GFs.update;
        var origGfUpd = GF.update;
        var origGcUpd = GC.update;
        GFs.update = function() {
            if (FL.noOmoriFastFollowers || GF.update !== origGfUpd || GC.update !== origGcUpd ||
                typeof $gamePlayer !== 'object' || !$gamePlayer || typeof $gameMap !== 'object' || !$gameMap) {
                return origGfsUpd.call(this);
            }
            var data = this._data, len = data.length;
            var gm = $gameMap, gp = $gamePlayer;
            if (!this._gathering) {
                var rmd = gm._regionMovedirections, hasRmd = false;
                if (rmd) { for (var rk in rmd) { hasRmd = true; break; } }
                if (hasRmd) {
                    var lastIndex = 0;
                    for (var i0 = 0; i0 < len; i0++) {
                        var f0 = data[i0];
                        if (!f0.isMoving()) {
                            if (f0.updatePositionAutoMove()) {
                                this.updateMove();
                                lastIndex = i0 + 1;
                            }
                        }
                        if (lastIndex > 0) {
                            for (var j0 = lastIndex; j0 < len; j0++) {
                                data[j0].chaseCharacter(data[j0 - 1]);
                            }
                        }
                    }
                }
            } else {
                if (!this.areMoving()) this.updateMove();
                if (this.areGathered()) this._gathering = false;
            }
            var fcCtrl = !!EXA.FC.followerControl;
            var hasRefl = !!(gm._reflection && gm._reflection.length > 0);
            var pSpd = gp.realMoveSpeed();
            var pOpa = gp.opacity();
            var pBm = gp.blendMode();
            var pWa = gp.hasWalkAnime();
            var pSa = gp.hasStepAnime();
            var pDf = gp.isDirectionFixed();
            var pTr = gp.isTransparent();
            for (var i = 0; i < len; i++) {
                var f = data[i];
                if (!fcCtrl && !hasRefl && f.update === origGfUpd &&
                    !f._graphicsData && !f.actor() && !f.isVisible() &&
                    !f._released && !f._fcRetainAttrib && !f._fcEventLock &&
                    !f._hasCharacterMovementGraphics && !f._characterMovementGraphics &&
                    f._realX === f._x && f._realY === f._y && f._jumpCount === 0 &&
                    !f._moveRouteForcing && f._moveType === 0 && f._animationCount === 0 &&
                    !f._animationId && !f._balloonId && !f._eventIndex && !f._bobble &&
                    !f._stepAnime && (!f.reflections || f.reflections.length === 0)) {
                    f._stopCount++;
                    if (f._moveSpeed !== pSpd) f.setMoveSpeed(pSpd);
                    if (f._opacity !== pOpa) f.setOpacity(pOpa);
                    if (f._blendMode !== pBm) f.setBlendMode(pBm);
                    if (f._walkAnime !== pWa) f.setWalkAnime(pWa);
                    if (f._stepAnime !== pSa) f.setStepAnime(pSa);
                    if (f._directionFix !== pDf) f.setDirectionFix(pDf);
                    if (f._transparent !== pTr) f.setTransparent(pTr);
                } else {
                    f.update();
                }
            }
        };
        GFs.update.__hrpgOrig = origGfsUpd;
        console.log('[logic-fast] OMORI inert followers fast update on');
    })();
}
