// Events without a graphic get no sprite until they show something, unless a
// plugin may draw for them: labels and lights on Melty's Quest's exits.
// Run with node from backends/mvmz/runtime.
'use strict';
const assert = require('assert').strict;
const fs = require('fs');
const vm = require('vm');
const source = fs.readFileSync(require('path').resolve(__dirname, '../src/mv_logic_fast.js'), 'utf8');
const from = source.indexOf('    // --- Stock-guarded lazy Sprite_Character creation');
const to = source.indexOf('    // --- Lazy YEP_EventMiniLabel', from);
assert(from >= 0 && to > from);

const srcLet = f => f ? String(f).replace(/\/\*[\s\S]*?\*\//g, '').replace(/\/\/[^\n]*/g, '')
    .replace(/\b(?:const|let)\b/g, 'var').replace(/\s+/g, '') : '';

function setup(plugins) {
    // Which plugins turn this off altogether is test_blank_event_sprites.js's.
    const ctx = {srcLet, console: {log() {}}, gameCharSprite: {}, blankCharSpriteShowsNothing: () => ''};
    ctx.window = ctx;
    vm.runInNewContext(`
        function Spriteset_Map() {}
        Spriteset_Map.prototype.createCharacters = function() {
            this._characterSprites = [];
            $gameMap.events().forEach(function(event) {
                this._characterSprites.push(new Sprite_Character(event));
            }, this);
            $gameMap.vehicles().forEach(function(vehicle) {
                this._characterSprites.push(new Sprite_Character(vehicle));
            }, this);
            $gamePlayer.followers().reverseEach(function(follower) {
                this._characterSprites.push(new Sprite_Character(follower));
            }, this);
            this._characterSprites.push(new Sprite_Character($gamePlayer));
            for (var i = 0; i < this._characterSprites.length; i++) {
                this._tilemap.addChild(this._characterSprites[i]);
            }
        };
        function Sprite_Character(c) { this._character = c; }
        function Game_CharacterBase() {}
        Game_CharacterBase.prototype.setImage = function(n) { this._characterName = n; };
        function Game_Event(id, data) { this._eventId = id; this._data = data; this._characterName = ''; this._tileId = 0; }
        Game_Event.prototype = Object.create(Game_CharacterBase.prototype);
        Game_Event.prototype.event = function() { return this._data; };
        ${plugins.label ? 'function Window_EventMiniLabel() {}' : ''}
        var player = {followers: () => ({reverseEach() {}})};
        var $gamePlayer = player;
        var $gameMap = {_events: [], events() { return this._events.filter(Boolean); }, vehicles: () => []};
        var SceneManager = {_scene: null};
    `, ctx);
    vm.runInNewContext(source.slice(from, to), ctx);
    return ctx;
}
function page(comment, graphic) {
    return {image: {characterName: graphic || '', tileId: 0},
            list: comment ? [{code: 108, parameters: [comment]}, {code: 0, parameters: []}] : [{code: 0, parameters: []}]};
}
function build(ctx, datas) {
    ctx.$gameMap._events = [null].concat(datas.map((d, i) => new ctx.Game_Event(i + 1, d)));
    const ss = {_tilemap: {children: [], addChild(s) { this.children.push(s); }}};
    ctx.Spriteset_Map.prototype.createCharacters.call(ss);
    ctx.SceneManager._scene = {_spriteset: ss};
    return Array.from(ss._characterSprites.filter(s => s._character._eventId), s => s._character._eventId);
}

const events = [
    {note: '', pages: [page('', 'Actor1')]},                        // 1 graphic
    {note: '', pages: [page('<Mini Label: Goodyvis Quarry>')]},     // 2 label, no graphic
    {note: '<animeLight:light1 255>', pages: [page('')]},           // 3 light in note
    {note: '', pages: [page('<animeLight:light2>')]},               // 4 light in comment
    {note: '<collider:box>', pages: [page('<TE>')]},                // 5 other tags
    {note: '', pages: [page('')]},                                  // 6 plain trigger
];

// A note or a comment may ask a plugin to draw something: those events keep
// their sprite. Only the plain trigger goes without.
const ctx = setup({label: true});
assert.deepEqual(build(ctx, events), [1, 2, 3, 4, 5]);

// It gets one as soon as it shows something, once.
const ss = ctx.SceneManager._scene._spriteset, before = ss._characterSprites.length;
const plain = ctx.$gameMap._events[6];
plain.setImage('Actor1');
plain.setImage('Actor2');
assert.equal(ss._characterSprites.length, before + 1);
assert.equal(ss._characterSprites[before]._character, plain);
console.log('lazy event sprite checks passed');
