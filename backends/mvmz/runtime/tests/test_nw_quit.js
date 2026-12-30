// The NW.js surface of polyfills.js: one object for `nw` and
// require('nw.gui'), and quitting reaches the host (issue 133).
// node tests/test_nw_quit.js
'use strict';
const assert = require('assert').strict, fs = require('fs'), path = require('path'), vm = require('vm');
const source = fs.readFileSync(path.resolve(__dirname, '../src/polyfills.js'), 'utf8');
const from = source.indexOf('    // --- NW.js: `nw`'), to = source.indexOf('    G.require = function(name)', from);
assert(from >= 0 && to > from, 'block not found');

function boot() {
    function Scene_Boot() {}
    const G = { nw: { App: { argv: ['test'] } }, process: { cwd: () => '/game' }, Scene_Boot,
        SceneManager: { _scene: {} } };
    G.window = G;
    vm.runInNewContext('(function (G, nwScreenObj, fsShim) {' + source.slice(from, to) + '})')(G, { screens: [] },
        () => ({ readFileSync: () => '{"name":"a game"}' }));
    return G;
}
for (const quit of [g => g.nw.App.quit(), g => g.nw.App.closeAllWindows(), g => g.window.close(), g => g.nw.Window.get().close()]) {
    const g = boot();
    assert(!g.__hrpgQuit);
    quit(g);
    assert.equal(g.__hrpgQuit, true, String(quit));
}
{   // start-up checks for a PC window close it before the title: ignored
    const g = boot();
    g.SceneManager._scene = new g.Scene_Boot();
    g.window.close();
    assert(!g.__hrpgQuit);
    g.SceneManager._scene = null;
    g.window.close();
    assert(!g.__hrpgQuit);
    g.SceneManager._exiting = true;   // stock Quit drops the scene first
    g.window.close();
    assert.equal(g.__hrpgQuit, true);
}
const g = boot(), win = g.nw.Window.get();
assert.deepEqual([...g.nw.App.argv], ['test'], 'launch arguments kept');
assert.equal(g.nw.App.manifest.name, 'a game');
assert.equal(g.nw.App.dataPath, '/game');
assert.equal(win, g.nw.Window.get(), 'one window, so handlers and menus stay on it');
for (const m of ['on', 'removeAllListeners', 'showDevTools', 'focus', 'moveTo', 'enterFullscreen', 'setMinimumSize', 'maximize'])
    win[m]();
assert.equal(win.isDevToolsOpen(), false);
g.nw.Window.open('tool.html').close();
g.nw.Window.open('tool.html').window.close();
assert(!g.__hrpgQuit, 'closing a tool window keeps the game');
const menu = new g.nw.Menu({ type: 'menubar' });
menu.append(new g.nw.MenuItem({ label: 'a' }));
menu.createMacBuiltin('a');
assert.equal(menu.items.length, 1);
g.nw.Clipboard.get().set('x');
assert.equal(g.nw.Clipboard.get().get('text'), 'x');
g.nw.Shell.openExternal('https://example.com');
console.log('nw quit checks passed');
