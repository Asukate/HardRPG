// A menu opened while a picture still loads waits for it (src/mv_window_release.js).
// Run with node tests/test_menu_picture_wait.js from backends/mvmz/runtime.
'use strict';
const assert = require('assert').strict;
const fs = require('fs'), path = require('path');
const all = fs.readFileSync(path.resolve(__dirname, '../src/mv_window_release.js'), 'utf8');
const from = all.indexOf('    // A menu keeps a picture of the map behind it.');
const to = all.indexOf('    function normSrc(fn) {');
assert(from > 0 && to > from);
let now = 0;
function Scene_Map() {} function Scene_MenuBase() {} function Scene_Battle() {}
const make = (Next, pictures) => {
    const S = { _scene: new Scene_Map(), _nextScene: new Next(), isCurrentSceneBusy() { return this.fading || false; } };
    S._scene._spriteset = { _pictureContainer: { children: pictures } };
    new Function('window', 'SceneManager', 'Scene_Map', 'Scene_MenuBase', 'Date', all.slice(from, to) + '; installPictureWait();')(
        {}, S, Scene_Map, Scene_MenuBase, { now: () => now });
    return S;
};
const pic = (ready, more) => Object.assign({ visible: true, opacity: 255, bitmap: { ready, isReady() { return this.ready; } } }, more);
assert.equal(make(Scene_MenuBase, [pic(true), { visible: true, opacity: 255 }]).isCurrentSceneBusy(), false, 'no wait without need');
assert.equal(make(Scene_Battle, [pic(false)]).isCurrentSceneBusy(), false, 'only menus wait');
assert.equal(make(Scene_MenuBase, [pic(false, { opacity: 0 }), pic(false, { visible: false })]).isCurrentSceneBusy(), false, 'hidden pictures');
assert.equal(make(Scene_MenuBase, [{ visible: true, opacity: 9, bitmap: { isReady: () => false, isError: () => true } }]).isCurrentSceneBusy(), false, 'missing file');
const p = pic(false);
let s = make(Scene_MenuBase, [p]);
assert.equal(s.isCurrentSceneBusy(), true); now = 300;
assert.equal(s.isCurrentSceneBusy(), true); p.bitmap.ready = true;
assert.deepEqual([1, 2, 3].map(() => s.isCurrentSceneBusy()), [true, true, false], 'two more frames');
now = 1000; s = make(Scene_MenuBase, [pic(false)]);
assert.equal(s.isCurrentSceneBusy(), true); now = 2600;
assert.equal(s.isCurrentSceneBusy(), false, 'not longer than 1.5 s');
s = make(Scene_MenuBase, []); s.fading = true;
assert.equal(s.isCurrentSceneBusy(), true, "the scene's own wait stays");
console.log('PASS: menus wait for loading pictures');
