// Followers without throwaway arrays answer as the engine's own code does.
const fs = require('fs'), assert = require('assert'), path = require('path');
global.window = global;
console.log = () => {};
const stock = `
function Game_CharacterBase() {}
Game_CharacterBase.prototype.pos = function(x, y) { return this._x === x && this._y === y; };
function Game_Map() {}
function Game_Party() { this._actors = []; }
Game_Party.prototype.allMembers = function() {
    return this._actors.map(function(id) {
        return $gameActors.actor(id);
    });
};
Game_Party.prototype.battleMembers = function() {
    return this.allMembers().slice(0, this.maxBattleMembers()).filter(function(actor) {
        return actor.isAppeared();
    });
};
Game_Party.prototype.maxBattleMembers = function() { return this.max; };
Game_Party.prototype.leader = function() {
    return this.battleMembers()[0];
};
function Game_Follower(i) { this._memberIndex = i; }
Game_Follower.prototype = Object.create(Game_CharacterBase.prototype);
Game_Follower.prototype.actor = function() {
    return $gameParty.battleMembers()[this._memberIndex];
};
Game_Follower.prototype.isVisible = function() {
    return this.actor() && $gamePlayer.followers().isVisible();
};
function Game_Followers() { this._visible = true; this._data = []; }
Game_Followers.prototype.isVisible = function() { return this._visible; };
Game_Followers.prototype.visibleFollowers = function() {
    return this._data.filter(function(follower) {
        return follower.isVisible();
    }, this);
};
Game_Followers.prototype.isSomeoneCollided = function(x, y) {
    return this.visibleFollowers().some(function(follower) {
        return follower.pos(x, y);
    }, this);
};`;
(0, eval)(stock);
const old = { actor: Game_Follower.prototype.actor, leader: Game_Party.prototype.leader, hit: Game_Followers.prototype.isSomeoneCollided };
const file = fs.readFileSync(path.join(__dirname, '../src/mv_logic_fast.js'), 'utf8');
const at = file.indexOf('function __hrpgApplyCharLogicFast()');
(0, eval)(file.slice(at));
__hrpgApplyCharLogicFast();
assert.notStrictEqual(Game_Follower.prototype.actor, old.actor);
assert.notStrictEqual(Game_Party.prototype.leader, old.leader);
assert.notStrictEqual(Game_Followers.prototype.isSomeoneCollided, old.hit);

let made;
const actors = () => ({ data: {}, actor(id) {
    if (id > 6) return null;
    if (!this.data[id]) { made.push(id); this.data[id] = { id, isAppeared: () => id % 3 !== 0 }; }
    return this.data[id];
} });
const rnd = n => Math.floor(Math.random() * n);
const attempt = f => { try { return f(); } catch (e) { return 'throws ' + e.name; } };
for (let round = 0; round < 5000; round++) {
    global.$gameParty = new Game_Party();
    $gameParty.max = [0, 1, 2, 4, 4, 4, 1.5, -1, NaN][rnd(9)];
    for (let i = rnd(7); i > 0; i--) $gameParty._actors.push(1 + rnd(round % 10 ? 6 : 7));
    const f = new Game_Followers();
    f._visible = rnd(5) > 0;
    for (let i = 1; i < 5; i++) { const g = new Game_Follower(i); g._x = rnd(3); g._y = rnd(3); f._data.push(g); }
    global.$gamePlayer = { followers: () => f };
    const x = rnd(3), y = rnd(3), id = a => a && (a.id || a);
    for (const [now, was] of [[() => f._data[1].actor(), () => old.actor.call(f._data[1])],
                              [() => $gameParty.leader(), () => old.leader.call($gameParty)]]) {
        made = []; global.$gameActors = actors(); const b = [id(attempt(was)), made];
        made = []; global.$gameActors = actors(); const a = [id(attempt(now)), made];
        if (typeof b[0] === 'string') assert.strictEqual(a[0], b[0]); else assert.deepStrictEqual(a, b);
    }
    if ($gameParty._actors.indexOf(7) < 0)
        assert.strictEqual(f.isSomeoneCollided(x, y), old.hit.call(f, x, y));
}
process.stdout.write('ok\n');
