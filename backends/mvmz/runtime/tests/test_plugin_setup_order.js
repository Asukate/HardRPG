// PluginManager.setup ordering: scripts in browsers run only after the setup
// loop registered every enabled plugin, so during any plugin's evaluation
// PluginManager._scripts and _parameters must already be complete (MV3D picks
// its own parameter table from _scripts). Scripts load synchronously here, so
// rpg_update_helpers registers the whole list before calling loadScript.
// Run with node tests/test_plugin_setup_order.js from backends/mvmz/runtime.
'use strict';
const assert = require('assert').strict;
const fs = require('fs');
const path = require('path');
const vm = require('vm');
// rpg_core.js (MV) adds Array.prototype.contains; the stock MV setup uses it.
Object.defineProperty(Array.prototype, 'contains', {
    value: function (x) { return this.indexOf(x) >= 0; }, configurable: true
});
const helpers = fs.readFileSync(path.resolve(__dirname, '../src/rpg_update_helpers.js'), 'utf8');

function run(engine, customSetup) {
    function Tilemap() {}
    Tilemap.prototype._sortChildren = function () {};
    Tilemap.prototype._compareChildOrder = function () {};
    function PluginManager() {}
    PluginManager._scripts = [];
    PluginManager._parameters = {};
    PluginManager.loaded = [];
    PluginManager.seen = [];
    PluginManager.loadScript = function (name) {
        this.loaded.push(name);
        this.seen.push({
            name,
            scripts: this._scripts.slice(),
            params: Object.keys(this._parameters).sort()
        });
    };
    PluginManager.setParameters = function (name, parameters) {
        this._parameters[name.toLowerCase()] = parameters;
    };
    PluginManager.parameters = function (name) {
        return this._parameters[name.toLowerCase()] || {};
    };
    PluginManager.setup = customSetup ? customSetup : engine === 'MZ'
        ? function (plugins) {
            for (const plugin of plugins) {
                const key = Utils.extractFileName(plugin.name);
                if (plugin.status && !this._scripts.includes(key)) {
                    this.setParameters(key, plugin.parameters);
                    this.loadScript(plugin.name);
                    this._scripts.push(key);
                }
            }
        }
        : function (plugins) {
            plugins.forEach(function (plugin) {
                if (plugin.status && !this._scripts.contains(plugin.name)) {
                    this.setParameters(plugin.name, plugin.parameters);
                    this.loadScript(plugin.name + '.js');
                    this._scripts.push(plugin.name);
                }
            }, this);
        };
    const Utils = {
        RPGMAKER_NAME: engine,
        extractFileName(name) { return String(name).split('/').pop(); }
    };
    const context = { Tilemap, PluginManager, Utils, console };
    vm.runInNewContext(helpers, context);
    PluginManager.setup([
        { name: 'Alpha', status: true, parameters: { a: 1 } },
        { name: 'Beta', status: true, parameters: { b: 2 } },
        { name: 'Off', status: false, parameters: { c: 3 } },
        { name: 'Alpha', status: true, parameters: { a: 1 } }
    ]);
    return PluginManager;
}

for (const engine of ['MV', 'MZ']) {
    const pm = run(engine);
    assert.deepEqual(pm.loaded, engine === 'MZ' ? ['Alpha', 'Beta'] : ['Alpha.js', 'Beta.js'],
        engine + ' loadScript arguments');
    assert.deepEqual(pm._scripts, ['Alpha', 'Beta'], engine + ' _scripts');
    for (const seen of pm.seen) {
        assert.deepEqual(seen.scripts, ['Alpha', 'Beta'],
            engine + ': ' + seen.name + ' evaluated before _scripts was complete');
        assert.deepEqual(seen.params, ['alpha', 'beta'],
            engine + ': ' + seen.name + ' evaluated before parameters were registered');
    }
}
// A game's own setup must still run (issue 70): Magical Girl Konoha's
// rpg_managers.js setup also loads every module named in a plugin's
// '#include' parameter. All of them must load, after the whole list is known.
{
    const konohaSetup = function (plugins) {
        plugins.forEach(function (plugin) {
            if (plugin.status && !this._scripts.contains(plugin.name)) {
                const setup = function (plugin) {
                    this.setParameters(plugin.name, plugin.parameters);
                    this.loadScript(plugin.name + '.js');
                    this._scripts.push(plugin.name);
                    const include = plugin.parameters['#include'];
                    if (include instanceof Array)
                        include.forEach(module => setup({ name: module, parameters: {} }));
                }.bind(this);
                setup(plugin);
            }
        }, this);
    };
    const all = ['Alpha', 'KonohaSystem/common', 'KonohaSystem/map/system', 'Beta'];
    const pm2 = run('MV', function (plugins) {
        konohaSetup.call(this, plugins.map(p => p.name === 'Alpha'
            ? { name: 'Alpha', status: true, parameters: { '#include': ['KonohaSystem/common', 'KonohaSystem/map/system'] } }
            : p));
    });
    assert.deepEqual(pm2.loaded, all.map(n => n + '.js'), 'game setup #include modules are loaded');
    for (const seen of pm2.seen)
        assert.deepEqual(seen.scripts, all, seen.name + ' evaluated before the include list was complete');
}
console.log(JSON.stringify({ status: 'pass', cases: 4 }));
