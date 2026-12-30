// Battle windows: the fast paths of mv_logic_fast.js against the plugins' own
// functions. The same random events go to both; what can be seen must match on
// every frame, with less text measuring and drawing.
// Run with node tests/test_battle_fast.js from backends/mvmz/runtime.
'use strict';
const assert = require('assert').strict;
const fs = require('fs');
const path = require('path');
const vm = require('vm');
const file = fs.readFileSync(path.resolve(__dirname, '../src/mv_logic_fast.js'), 'utf8');
function cut(a, b) {
    const i = file.indexOf(a), j = file.indexOf(b, i);
    assert(i >= 0 && j > i, a);
    return file.slice(i, j);
}
const battle = cut('// Short hash of a function', '// Apply once every plugin has loaded');
const selectable = cut('    // MV Window_Selectable closed inactive fast path.', '    // Steady-state fast path for YEP_X_ActSeqPack2');

// The plugins' functions, word for word: the fast paths check them.
const plugins = String.raw`
Window_EnemyVisualSelect.prototype.update = function() {
    Window_Base.prototype.update.call(this);
    if (!this._battler) return;
    this.updateWindowAspects();
};
Window_EnemyVisualSelect.prototype.updateWindowAspects = function() {
    this.updateBattlerName();
    this.updateWindowSize();
    this.updateWindowPosition();
    this.updateOpacity();
    this.updateRefresh();
    this.updateCursor();
};
Window_EnemyVisualSelect.prototype.updateBattlerName = function() {
    if (this._battlerName !== this._battler.name())
    this._battlerName = this._battler.name();
    this._requestRefresh = true;
    this._nameTextWidth = undefined;
};
Window_EnemyVisualSelect.prototype.updateWindowSize = function() {
    var spriteWidth = this._battler.spriteWidth();
    this.contents.fontSize = Yanfly.Param.BECEnemyFontSize;
    if (this._nameTextWidth === undefined) {
      this._nameTextWidth = this.textWidth(this._battler.name());
    }
    var textWidth = this._nameTextWidth;
    textWidth += this.textPadding() * 2;
    var width = Math.max(spriteWidth, textWidth) + this.standardPadding() * 2;
    width = Math.ceil(width);
    var height = this._battler.spriteHeight() + this.standardPadding() * 2;
    height = Math.ceil(height);
    height = Math.max(height, this.lineHeight() + this.standardPadding() * 2);
    if (width === this.width && height === this.height) return;
    this.width = width;
    this.height = height;
    this.createContents();
    this._requestRefresh = true;
    this.makeWindowBoundaries();
};
Window_EnemyVisualSelect.prototype.makeWindowBoundaries = function() {
    if (!this._requestRefresh) return;
    this._minX = -1 * this.standardPadding();
    this._maxX = Graphics.boxWidth - this.width + this.standardPadding();
    this._minY = -1 * this.standardPadding();
    this._maxY = Graphics.boxHeight - this.height + this.standardPadding();
    this._maxY -= SceneManager._scene._statusWindow.height;
};
Window_EnemyVisualSelect.prototype.updateWindowPosition = function() {
    if (!this._battler) return;
    this.x = -1 * this.width / 2;
    this.y = -1 * this.height + this.standardPadding();
    this.x += this._battler.spritePosX();
    this.y += this._battler.spritePosY();
    this.x = this.x.clamp(this._minX, this._maxX);
    this.y = this.y.clamp(this._minY, this._maxY);
};
Window_EnemyVisualSelect.prototype.updateOpacity = function() {
    if (this.isShowWindow()) {
      this.contentsOpacity += 32;
    } else {
      this.contentsOpacity -= 32;
    }
};
Window_EnemyVisualSelect.prototype.isShowWindow = function() {
    var scene = SceneManager._scene;
    if (!scene._enemyWindow) return false;
    var enemyWindow = scene._enemyWindow;
    if (!enemyWindow.active) return false;
    if (!this._battler.isAppeared()) return false;
    if (this._battler.isDead()) {
      return enemyWindow._selectDead;
    }
    return enemyWindow._enemies.contains(this._battler);
};
Window_EnemyVisualSelect.prototype.updateCursor = function() {
    if (this.isShowCursor()) {
      var wy = this.contents.height - this.lineHeight();
      this.setCursorRect(0, wy, this.contents.width, this.lineHeight());
    } else {
      this.setCursorRect(0, 0, 0, 0);
    }
};
Window_EnemyVisualSelect.prototype.isShowCursor = function() {
    if (!this._showSelectCursor) return false;
    var scene = SceneManager._scene;
    if (!scene._enemyWindow) return false;
    var enemyWindow = scene._enemyWindow;
    if (!enemyWindow.active) return false;
    if (!this._battler.isAppeared()) return false;
    return this._battler.isSelected();
};
Window_EnemyVisualSelect.prototype.updateRefresh = function() {
    if (this._requestRefresh) this.refresh();
};
Window_EnemyVisualSelect.prototype.refresh = function() {
    this.contents.clear();
    if (!this._battler) return;
    if (!this._showEnemyName) return;
    if (this._battler.isHidden()) return;
    this._requestRefresh = false;
    this.contents.fontSize = Yanfly.Param.BECEnemyFontSize;
    var text = this._battler.name();
    var wy = this.contents.height - this.lineHeight();
    this.drawText(text, 0, wy, this.contents.width, 'center');
};
Window_BattleLog.prototype.endSelect = function() {
    this.deactivate();
    this.opacity = 0;
    this.height = this.windowHeight();
    this._logMainSprite.visible = true;
    this._backSprite.visible = true;
    this.downArrowVisible = false;
    this.upArrowVisible = false;
    this.deselect();
    this.refresh();
};
Window_BattleLog.prototype.refresh = function() {
    if (this.active) {
        Window_Selectable.prototype.refresh.apply(this, arguments);
    } else {
        Alias.WiBaLo_refresh.apply(this, arguments);
    }
};
Window_BattleLog.prototype.drawLineText = function(index) {
    var sprite = this._logSprites[index + 1];
    var baseContents = this.contents;
    this.contents = sprite.bitmap;
    
    if (MPPlugin.ItemNameOnly) {
        var rect = this.itemRectForText(index);
        this.contents.clearRect(rect.x, rect.y, rect.width, rect.height);
        this.drawText(this._lines[index], rect.x, rect.y, rect.width, 'center');
    } else {
        Alias.WiBaLo_drawLineText.apply(this, arguments);
    }
    
    this.contents = baseContents;
};
Window_Selectable.prototype.select = function(index) {
    this._index = index;
    this._stayCount = 0;
    this.ensureCursorVisible();
    this.updateCursor();
    this.callUpdateHelp();
};
Window_Selectable.prototype.deselect = function() {
    this.select(-1);
};
Window_Selectable.prototype.reselect = function() {
    this.select(this._index);
};
Window_Selectable.prototype.deactivate = function() {
    Window_Base.prototype.deactivate.call(this);
    this.reselect();
};
Window_Selectable.prototype.ensureCursorVisible = function() {
    var row = this.row();
    if (row < this.topRow()) {
        this.setTopRow(row);
    } else if (row > this.bottomRow()) {
        this.setBottomRow(row);
    }
};
Window_Selectable.prototype.updateCursor = function() {
    if (this._cursorAll) {
        var allRowsHeight = this.maxRows() * this.itemHeight();
        this.setCursorRect(0, 0, this.contents.width, allRowsHeight);
        this.setTopRow(0);
    } else if (this.isCursorVisible()) {
        var rect = this.itemRect(this.index());
        this.setCursorRect(rect.x, rect.y, rect.width, rect.height);
    } else {
        this.setCursorRect(0, 0, 0, 0);
    }
};
Window_Selectable.prototype.callUpdateHelp = function() {
    if (this.active && this._helpWindow) {
        this.updateHelp();
    }
};
Window_Selectable.prototype.isOpenAndActive = function() {
    return this.isOpen() && this.active;
};
Window_Selectable.prototype.isCursorMovable = function() {
    return (this.isOpenAndActive() && !this._cursorFixed &&
            !this._cursorAll && this.maxItems() > 0);
};
Window_Selectable.prototype.processCursorMove = function() {
    if (this.isCursorMovable()) {
        var lastIndex = this.index();
        if (Input.isRepeated('down')) {
            this.cursorDown(Input.isTriggered('down'));
        }
        if (Input.isRepeated('up')) {
            this.cursorUp(Input.isTriggered('up'));
        }
        if (Input.isRepeated('right')) {
            this.cursorRight(Input.isTriggered('right'));
        }
        if (Input.isRepeated('left')) {
            this.cursorLeft(Input.isTriggered('left'));
        }
        if (!this.isHandled('pagedown') && Input.isTriggered('pagedown')) {
            this.cursorPagedown();
        }
        if (!this.isHandled('pageup') && Input.isTriggered('pageup')) {
            this.cursorPageup();
        }
        if (this.index() !== lastIndex) {
            SoundManager.playCursor();
        }
    }
};
Window_Selectable.prototype.processHandling = function() {
    if (this.isOpenAndActive()) {
        if (this.isOkEnabled() && this.isOkTriggered()) {
            this.processOk();
        } else if (this.isCancelEnabled() && this.isCancelTriggered()) {
            this.processCancel();
        } else if (this.isHandled('pagedown') && Input.isTriggered('pagedown')) {
            this.processPagedown();
        } else if (this.isHandled('pageup') && Input.isTriggered('pageup')) {
            this.processPageup();
        }
    }
};
Window_Selectable.prototype.processWheel = function() {
    if (this.isOpenAndActive()) {
        var threshold = 20;
        if (TouchInput.wheelY >= threshold) {
            this.scrollDown();
        }
        if (TouchInput.wheelY <= -threshold) {
            this.scrollUp();
        }
    }
};
Window_Selectable.prototype.processTouch = function() {
    if (this.isOpenAndActive()) {
        if (TouchInput.isTriggered() && this.isTouchedInsideFrame()) {
            this._touching = true;
            this.onTouch(true);
        } else if (TouchInput.isCancelled()) {
            if (this.isCancelEnabled()) {
                this.processCancel();
            }
        }
        if (this._touching) {
            if (TouchInput.isPressed()) {
                this.onTouch(false);
            } else {
                this._touching = false;
            }
        }
    } else {
        this._touching = false;
    }
};
Window_Selectable.prototype.update = function() {
    Window_Base.prototype.update.call(this);
    this.updateArrows();
    this.processCursorMove();
    this.processHandling();
    this.processWheel();
    this.processTouch();
    this._stayCount++;
};
Window_Selectable.prototype.updateArrows = function() {
    var topRow = this.topRow();
    var maxTopRow = this.maxTopRow();
    this.downArrowVisible = maxTopRow > 0 && topRow < maxTopRow;
    this.upArrowVisible = topRow > 0;
};
`;
const turnOrder = String.raw`
BattleManager.ctbTurnOrder = function() {
    var battlers = $gameParty.aliveMembers().concat($gameTroop.aliveMembers());
    battlers.sort(function(a, b) {
      if (a.ctbTicksToReady() > b.ctbTicksToReady()) return 1;
      if (a.ctbTicksToReady() < b.ctbTicksToReady()) return -1;
      return 0;
    });
    return battlers;
};
Game_Battler.prototype.ctbTicksToReady = function() {
    if (this._ctbTicksToReady !== undefined) return this._ctbTicksToReady;
    var goal = BattleManager.ctbTarget();
    if (this.isCTBCharging()) goal += this.ctbChargeDestination();
    goal -= this.ctbSpeed();
    goal -= (this.isCTBCharging()) ? this.ctbCharge() : 0;
    var rate = this.ctbSpeedTick();
    if (this.ctbTicksToReadyActionCheck()) {
      var item = this.ctbTicksToReadyActionCheck();
      if (item.speed < 0) goal -= item.speed;
    }
    this._ctbTicksToReady = goal / Math.max(1, rate);
    return this._ctbTicksToReady;
};
`;
const selector = String.raw`
Window_Base.prototype.update = function() {
    Window.prototype.update.call(this);
    if($gameVariables.value(BBWSvar) == 3){
        this.windowskin = ImageManager.loadSystem('Window3');
        this.backOpacity = BBWS3o;
        this.contents.outlineColor = BBWS3oc;
        this.contents.outlineWidth = BBWS3ow;
    }else if($gameVariables.value(BBWSvar) == 2){
        this.windowskin = ImageManager.loadSystem('Window2');
        this.backOpacity = BBWS2o;
        this.contents.outlineColor = BBWS2oc;
        this.contents.outlineWidth = BBWS2ow;
    }else{
        this.windowskin = ImageManager.loadSystem('Window');
        this.backOpacity = BBWS1o;
        this.contents.outlineColor = BBWS1oc;
        this.contents.outlineWidth = BBWS1ow;
    }
    this.updateTone();
    this.updateOpen();
    this.updateClose();
    this.updateBackgroundDimmer();
};
`;
const world = String.raw`
Number.prototype.clamp = function(a, b) { return Math.min(Math.max(this, a), b); };
var draws = 0, inputs = 0, SceneManager = { _scene: null }, Graphics = { boxWidth: 816, boxHeight: 624 };
var Yanfly = { Param: { BECEnemyFontSize: 20 } }, MPPlugin = { ItemNameOnly: false };
var Input = { isRepeated: () => (inputs++, false), isTriggered: () => (inputs++, false) };
var TouchInput = { wheelY: 0, isTriggered: () => false, isCancelled: () => false, isPressed: () => false };
var SoundManager = { playCursor() {} };
function Bitmap(w, h) { this.width = w; this.height = h; this.ops = []; this.fontSize = 28; this.fontFace = 'GameFont';
    this.fontItalic = false; this.textColor = '#fff'; this.outlineColor = '#000'; this.outlineWidth = 4; this.paintOpacity = 255; }
Bitmap.prototype.clear = function() { this.ops = []; draws++; };
Bitmap.prototype.clearRect = function() { this.ops = []; draws++; };
Bitmap.prototype.text = function() { this.ops.push([].slice.call(arguments).concat(this.fontSize, this.textColor, this.fontFace).join()); draws++; };
function Window_Base() {}
Window_Base.prototype.initialize = function(x, y, w, h) {
    this.x = x; this.y = y; this.width = w; this.height = h; this.children = []; this.active = false; this._openness = 255;
    this._windowSpriteContainer = { alpha: 1 }; this._windowContentsSprite = { alpha: 1 };
    this._cursorRect = { x: 0, y: 0, width: 0, height: 0 }; this.pause = this.downArrowVisible = this.upArrowVisible = false;
    this.createContents();
};
Object.defineProperty(Window_Base.prototype, 'opacity', { get() { return this._windowSpriteContainer.alpha * 255; },
    set(v) { this._windowSpriteContainer.alpha = v.clamp(0, 255) / 255; } });
Object.defineProperty(Window_Base.prototype, 'contentsOpacity', { get() { return this._windowContentsSprite.alpha * 255; },
    set(v) { this._windowContentsSprite.alpha = v.clamp(0, 255) / 255; } });
Object.assign(Window_Base.prototype, {
    update() {}, createContents() { this.contents = new Bitmap(this.width - 36, this.height - 36); },
    standardPadding: () => 18, textPadding: () => 6, lineHeight: () => 36, standardFontSize: () => 28,
    isOpen() { return this._openness >= 255; }, deactivate() { this.active = false; },
    textWidth(t) { draws++; return t.length * this.contents.fontSize / 2; },
    drawText(t, x, y, w, a) { this.contents.text(t, x, y, w, a); },
    setCursorRect(x, y, w, h) { this._cursorRect = { x: x, y: y, width: w, height: h }; }
});
function Window_Selectable() {}
Window_Selectable.prototype = Object.create(Window_Base.prototype);
Object.assign(Window_Selectable.prototype, {
    index() { return this._index; }, row() { return this._index; }, topRow: () => 0, bottomRow: () => 3, maxItems: () => 4,
    maxTopRow: () => 0, isCursorVisible() { return this._index >= 0; }, itemRect: i => ({ x: 0, y: i * 36, width: 100, height: 36 }),
    setTopRow() {}, setBottomRow() {}, isHandled: () => false, isOkEnabled: () => false, isCancelEnabled: () => false
});
function Window_EnemyVisualSelect() { this.initialize(); }
Window_EnemyVisualSelect.prototype = Object.create(Window_Base.prototype);
Window_EnemyVisualSelect.prototype.initialize = function() {
    Window_Base.prototype.initialize.call(this, 0, 0, 1, 1);
    this._battler = null; this._battlerName = ''; this._requestRefresh = false;
    this._showSelectCursor = true; this._showEnemyName = true; this.contentsOpacity = 0; this.opacity = 0;
};
Window_EnemyVisualSelect.prototype.setBattler = function(b) { this._battler = b; this._battlerName = b.name(); };
function Window_BattleLog() {
    Window_Base.prototype.initialize.call(this, 0, 0, 816, 200);
    this._index = -1; this._scrollY = 0; this._lines = []; this._backBitmap = new Bitmap(816, 200);
    this._logMainSprite = { visible: true }; this._backSprite = { visible: true };
    this._logSprites = [0, 1, 2, 3, 4].map(() => ({ bitmap: new Bitmap(800, 36) }));
}
Window_BattleLog.prototype = Object.create(Window_Selectable.prototype);
Window_BattleLog.prototype.windowHeight = () => 200;
Window_BattleLog.prototype.itemRectForText = i => ({ x: 6, y: 0, width: 780, height: 36 });
Window_Selectable.prototype.refresh = function() { this.contents.clear(); this.contents.text('list'); };
var Alias = {
    WiBaLo_refresh() { this._backBitmap.clear(); this.contents.clear(); for (var i = 0; i < this._lines.length; i++) this.drawLineText(i); },
    WiBaLo_drawLineText(i) { this.contents.clearRect(); this.contents.text(this._lines[i].replace(/\\\\V/g, variable)); }
};
var variable = 7;
`;

function make(fast, more) {
    const c = vm.createContext({ console: { log() {} } });
    vm.runInContext('var window = this;' + world + plugins + (more || ''), c);
    if (!fast) vm.runInContext('window.__hrpgNoBattleFast = true;', c);
    vm.runInContext(battle + `
        var srcLet = function(f) { return String(f).replace(/\\s+/g, ''); }, loopFastCount = 0;
        if (!window.__hrpgNoBattleFast) { ${selectable} }
        // Stand-ins for long plugin functions carry the mark of the original.
        var realHash = __hrpgSrcHash;
        __hrpgSrcHash = function(t) { var m = /'#(\\d+)'/.exec(t); return m ? +m[1] : realHash(t); };
        __hrpgApplyBattleFast();`, c);
    return c;
}
let seed = 5;
const rnd = n => (seed = (seed * 1103515245 + 12345) & 0x7fffffff, (seed >> 8) % n);

// Runs the same code in both worlds and compares what 'see' returns.
function both(setup, events, see, frames, less, more) {
    const w = [make(false, more), make(true, more)];
    w.forEach(c => vm.runInContext(setup, c));
    for (let n = 0; n < frames; n++) {
        const e = rnd(3) ? '' : events[rnd(events.length)].replace(/#/g, () => rnd(100));
        const r = w.map(c => vm.runInContext(e + '; frame(); JSON.stringify(' + see + ')', c));
        assert.equal(r[1], r[0], 'frame ' + n + ' after ' + e);
    }
    if (!less) return;
    const [a, b] = w.map(c => vm.runInContext(less, c));
    assert(b < a / 2, less + ': ' + b + ' against ' + a);
}

// Target names. Only a window that draws something counts.
const seen = `(function(w) { return w.contentsOpacity || w._cursorRect.width ?
    [w.x, w.y, w.width, w.height, w.contentsOpacity, w._cursorRect, w.contents.ops, w.contents.fontSize] : 0; })(win)`;
const enemy = `var b = { n: 'Slime', w: 80, h: 90, px: 300, py: 400, dead: false, hid: false, name() { return this.n; },
    spriteWidth() { return this.w; }, spriteHeight() { return this.h; }, spritePosX() { return this.px; },
    spritePosY() { return this.py; }, isAppeared() { return !this.hid; }, isHidden() { return this.hid; },
    isDead() { return this.dead; }, isEnemy() { return true; },
    sel: false, isSelected() { return this.sel; } };
    var ew = { active: false, _enemies: { contains() { return true; } }, enemy: () => b };
    SceneManager._scene = { _enemyWindow: ew, _statusWindow: { height: 180 } };
    var win = new Window_EnemyVisualSelect(); win.setBattler(b); function frame() { win.update(); }`;
const events = ['ew.active = !ew.active', 'ew.active = !ew.active', "b.n = 'Bat #'", 'b.w = 50 + #', 'b.h = 50 + #', 'b.px = 100 + #',
    'b.dead = !b.dead', 'b.hid = !b.hid', 'b.sel = !b.sel', "if (win.contentsOpacity) win.contents.textColor = 'c#'", 'Yanfly.Param.BECEnemyFontSize = 18 + # % 4'];
both(enemy, events, seen, 6000, 'draws');

// An enemy whose size costs a random number is asked as often as before.
{
    const w = [make(false), make(true)].map(c => vm.runInContext(enemy + `;var asked = 0;
        b.svBattlerName = function() {}; b.spriteWidth = function() { asked++; return 80; };
        for (var i = 0; i < 50; i++) frame(); asked`, c));
    assert.equal(w[1], w[0]);
}

// The battle log, closed again on every frame of a turn.
const logWorld = `var win = new Window_BattleLog(), on = true;
    function frame() { if (on) { win.endSelect(); win.endSelect(); } }
    function add(t) { win._lines.push(t); if (win._lines.length > 4) shift(); win.drawLineText(win._lines.length - 1); }
    function shift() { win._lines.shift(); var s = win._logSprites.shift(); s.bitmap.clear(); win._logSprites.push(s); }`;
const logEvents = ["add('hit #')", "add('hit')", 'shift()', 'win._lines = []; win._logSprites.forEach(s => s.bitmap.clear())',
        'on = !on', 'win.active = true; win.opacity = 255; win.height = 400; win.createContents(); win._logMainSprite.visible = false; win.select(1); win.refresh(); on = true'];
const logSeen = `[win.active, win.opacity, win.height, win._index, win._cursorRect, win._logMainSprite.visible, win._stayCount,
      win._backBitmap.ops, win.contents.ops, win._logSprites.map(s => s.bitmap.ops)]`;
both(logWorld, logEvents, logSeen, 4000, 'draws');
// A line that shows a game variable is drawn every time, as before.
both(logWorld, logEvents.concat("add('gold \\\\\\\\V')", 'variable = #'), logSeen, 4000);

// Karryn's Prison keeps a copy of each drawn line and draws only what changed,
// so there a line may hold any code.
const copyLog = String.raw`
Window_BattleLog.prototype.drawLineText = function(index) {
    var sprite = this._logSprites[index + 1];
    var baseContents = this.contents;
    this.contents = sprite.bitmap;
    if (MPPlugin.ItemNameOnly) {
        var rect = this.itemRectForText(index);
        this.contents.clearRect(rect.x, rect.y, rect.width, rect.height);
        this.drawText(this._lines[index], rect.x, rect.y, rect.width, 'center');
    } else {
        if(this._lines[index] !== this._linesCopy[index]) {
            this._linesCopy[index] = this._lines[index];
            var rect = this.itemRectForText(index);
            this.contents.clearRect(rect.x, rect.y, rect.width, rect.height);
            this.drawTextEx(this._lines[index], rect.x, rect.y, rect.width);
        }
    }
    this.contents = baseContents;
};
Window_BattleLog.prototype.drawTextEx = function(t, x, y, w) { this.contents.text(t.replace(/\\\\V/g, variable), x, y, w); };
`;
const copyWorld = logWorld.replace('on = true;', "on = true; win._linesCopy = ['', '', '', '', ''];")
    .replace('function shift() {', "function shift() { win._linesCopy = ['', '', '', '', ''];");
both(copyWorld, logEvents.concat("add('gold \\\\\\\\V')", 'variable = #', "win._linesCopy[0] = ''"), logSeen, 4000, 'draws', copyLog);

// The hidden status window: nothing is drawn while it is hidden, and what a
// plugin sees when it shows the window is up to date.
both(`var win = new Window_BattleStatus(); function frame() { win.update(); }`,
    ['hp = [#, #, #, #]; win.refresh()', 'hp = [#, #, #, #]; win.refresh()', 'hp[0] = #; win.drawItemWithContext(0)', 'win.show()', 'win.visible = false', 'win.visible = false', 'win.visible = false', 'win.visible = false', 'win.visible = false', 'members = 1 + # % 4; win.refresh()'],
    '[win.visible, win.visible ? win.contents.ops : 0]', 3000, 'draws', `
    var hp = [0, 0, 0, 0], members = 3; function _alias_mog_bhud_initialize() {}
    function Window_BattleStatus() { this.initialize(); }
    Window_BattleStatus.prototype = Object.create(Window_Base.prototype);
    Window_BattleStatus.prototype.constructor = Window_BattleStatus;
    Object.assign(Window_BattleStatus.prototype, {
        initialize() { '#1623843254'; Window_Base.prototype.initialize.call(this, 0, 0, 400, 180); this.visible = true; this.refresh(); this.visible = false; },
        maxItems: () => members, show() { this.visible = true; },
        refresh() { this.contents.clear(); for (var i = 0; i < this.maxItems(); i++) this.drawItem(i); },
        drawItemWithContext(i) { this.contents.ops = this.contents.ops.filter(o => o[0] !== String(i)); this.drawItem(i); },
        drawItem(i) { '#1114347884'; this.contents.text(i + ' hp ' + hp[i]); this.contents.ops.sort(); draws += 3; },
        drawBasicArea() { '#2337307112'; }, drawGaugeArea() { '#1578682930'; }, drawGaugeAreaWithTp() { '#2060620233'; },
        drawGaugeAreaWithoutTp() { '#443126883'; }, drawActorName() { '#125982797'; }, drawActorIcons() { '#4023739785'; },
        drawActorHp() { '#3258352575'; }, drawActorMp() { '#1155597279'; }, drawActorTp() { '#227159871'; }
    });`);

// Karryn's Prison: one pose reset leaves the party as many refreshes did, and
// a refresh outside a reset, or of a reset inside a reset, still happens.
const party = `
    var fresh = 0, Yanfly = { Param: {}, APS: { Game_Player_refresh() { '#1640474977'; } } };
    function Game_Unit() {} Game_Unit.prototype.refreshMembers = function() { '#4144579516'; };
    function Game_Player() {} Game_Player.prototype.refresh = function() { fresh++; actor.shown = actor.level * 2 + actor.wet; };
    var $gamePlayer = new Game_Player();
    function Game_BattlerBase() {} Game_BattlerBase.prototype.refresh = function() {};
    function Game_Battler() {} Game_Battler.prototype.addState = function() { this.rates[9] = ++this.level; };
    function Game_Actor() { this.level = 1; this.wet = 0; this.shown = 0; this.parts = []; this.rates = []; }
    Game_Actor.prototype = Object.create(Game_Battler.prototype);
    Object.assign(Game_Actor.prototype, {
        setCacheChanged() { '#3911718404'; $gamePlayer.refresh(); },
        completeResetBodyParts(n) { '#3178063009'; for (var i = 0; i < (n || 0); i++) { this.wet = i; this.setCacheChanged(); } if (n > 90) throw new Error('stop'); },
        maxWill() { '#3165143600'; return this.paramRate(4) * this.paramRate(4) + this.paramRate(4); },
        paramRate(id) { '#1471812438'; rates++; return this.level * 10 + id; }
    });
    var rates = 0, out = [], actor = new Game_Actor();
    function Battle_Hud() {} Battle_Hud.prototype.update = function() { '#1946747112'; out = [actor.maxWill(), actor.maxWill()]; if (turn) { actor.addState(); out.push(actor.maxWill()); } };
    var hud = new Battle_Hud(), turn = false;`;
both('function frame() { hud.update(); }', ['actor.completeResetBodyParts(# % 80)', 'actor.completeResetBodyParts(1)', 'try { actor.completeResetBodyParts(95); } catch (e) {}',
    'actor.wet = #; actor.setCacheChanged()', 'actor.level = #', 'turn = !turn'], '[actor, out]', 3000, 'fresh', party);
both('function frame() { hud.update(); }', ['actor.level = #', 'turn = !turn'], '[actor, out]', 1000, 'rates', party);

// A list window without the focus.
both(`var win = new Window_Selectable(), calls = 0; win.initialize(0, 0, 200, 200); win._index = 0; win._stayCount = 0; win._scrollY = 0;
    var open = Window_Base.prototype.isOpen; Window_Base.prototype.isOpen = function() { calls++; return open.call(this); };
    function frame() { win.update(); }`,
    ['win.active = true', 'win.active = false', 'win.active = false', 'win.active = false', 'win._touching = true', 'win._openness = 0', 'win._openness = 255'],
    '[win._stayCount, win._touching, win.downArrowVisible, inputs, win._index]', 3000, 'calls');
// The turn order: the same battlers in the same order, also when a caller
// turns the list around, and with ticks worked out at the same moments.
both(`var sorts = 0, sort = Array.prototype.sort;
    Array.prototype.sort = function(f) { sorts++; return sort.call(this, f); };
    var out; function frame() { out = []; for (var i = 0; i < 4; i++) { out.push(BattleManager.ctbTurnOrder().map(b => b.id)); out.push(BattleManager.ctbTurnOrder().reverse().map(b => b.id)); } }`,
    ['all[# % 6]._ctbTicksToReady = undefined; all[# % 6].speed = #', 'all[# % 6]._ctbTicksToReady = undefined', 'all[# % 6].alive = false', 'all[# % 6].alive = true',
        'all.forEach(b => b.alive = false)', 'all.forEach(b => b.alive = true)', 'all.forEach(b => b.alive = true)'],
    '[out, all.map(b => b._ctbTicksToReady)]', 2000, 'sorts', `
    function BattleManager() {} BattleManager.ctbTarget = () => 100;
    function Game_Battler(i) { this.id = i; this.speed = 10 * i; this.alive = true; }
    Object.assign(Game_Battler.prototype, { isCTBCharging: () => false, ctbSpeed() { return this.speed; }, ctbSpeedTick: () => 3, ctbTicksToReadyActionCheck: () => null });
    var all = [0, 1, 2, 3, 4, 5].map(i => new Game_Battler(i));
    var $gameParty = { aliveMembers: () => all.slice(0, 3).filter(b => b.alive) }, $gameTroop = { aliveMembers: () => all.slice(3).filter(b => b.alive) };
    ` + turnOrder);

// The window picture selector.
both(`Graphics.frameCount = 0; var wins = [0, 1, 2].map(() => { var w = new Window_Base(); w.initialize(0, 0, 100, 100); return w; });
    function frame() { Graphics.frameCount++; wins.forEach(w => w.update()); }`,
    ['vars[7] = 1 + # % 4', "vars[7] = '3'", 'wins[1].createContents()', 'wins[# % 3].windowskin = null', 'files.Window = { n: # }; SceneManager._scene = {}'],
    '[wins.map(w => [w._windowskin, w.backOpacity, w.contents.outlineColor, w.contents.outlineWidth, w.log]), 0]', 2000, 'loads', `
    var vars = [], loads = 0, files = { Window: { n: 'a' }, Window2: { n: 'b' }, Window3: { n: 'c' } };
    var $gameVariables = { value: i => vars[i] || 0 }, ImageManager = { loadSystem(n) { loads++; return files[n]; } };
    var PluginManager = { parameters: () => ({ 'Variable ID': '7', 'Window2 Opacity': '20', 'Window3 OutlineColor': 'red', 'Window3 OutlineWidth': '2' }) };
    function Window() {} Window.prototype.update = function() {};
    Object.defineProperty(Window_Base.prototype, 'windowskin', { get() { return this._windowskin; }, set(v) { this._windowskin = v; } });
    ['updateTone', 'updateOpen', 'updateClose', 'updateBackgroundDimmer'].forEach(k => Window_Base.prototype[k] = function() { this.log = (this.log || 0) + 1; });
    (function() { var BBWSvar = 7, BBWS1o = 192, BBWS2o = 20, BBWS3o = 192, BBWS1oc = 'rgba(0, 0, 0, 0.5)', BBWS2oc = BBWS1oc, BBWS3oc = 'red', BBWS1ow = 4, BBWS2ow = 4, BBWS3ow = 2;
    ` + selector + '})();');
console.log('battle windows: same pictures, less work');
