// YEP_KeyboardConfig's note scan, rewritten to read comments without the
// lists, finds what the plugin's own code finds.
const fs = require('fs'), assert = require('assert'), path = require('path');
const body = `DataManager.processKeyConfigCommentTags = function(group) {
  Yanfly.KeyConfig.RequiredCommonEvents = [];
  for (var n = 1; n < group.length; n++) {
    var obj = group[n];
    var list = obj.list;
    var length = list.length;
    var comment = '';
    for (var i = 0; i < length; ++i) {
      var ev = list[i];
      if ([108, 408].contains(ev.code)) comment += ev.parameters[0] + '\\n';
    }
    this.extraKeyConfigCommentTags(obj, comment);
  }
};`;
global.window = global;
global.Utils = { RPGMAKER_NAME: 'MV' };
global.Yanfly = { KeyConfig: {} };
Array.prototype.contains = function (x) { return this.indexOf(x) >= 0; };
(0, eval)(fs.readFileSync(path.join(__dirname, '../src/mv_plugin_rewrites.js'), 'utf8'));
const file = 'js/plugins/YEP_KeyboardConfig.js';
const list = [{ code: 108, parameters: ['<Config Key: a>'] }, { code: 355, parameters: ['x'] },
    { code: 408, parameters: ['b\nc'] }, { code: 0, parameters: [] }];
const group = [null, { list }, { list: [{ code: 0, parameters: [] }] }];
function run(source) {
    const out = [];
    global.DataManager = { extraKeyConfigCommentTags: (obj, c) => out.push([group.indexOf(obj), c]) };
    (0, eval)(source);
    DataManager.processKeyConfigCommentTags(group);
    return JSON.stringify(out);
}
const want = run(body);
for (const source of [body, body.replace(/\n/g, '\r\n')]) {
    const fast = __hrpgRewritePluginSource(file, source);
    assert(fast.includes('__hrpgListComments'));
    delete global.__hrpgListComments;
    assert.strictEqual(run(fast), want);                      // without the lazy lists
    global.__hrpgListComments = () => null;
    assert.strictEqual(run(fast), want);                      // a list read already
    global.__hrpgListComments = o => o.list.filter(c => c.code === 108 || c.code === 408).map(c => c.parameters[0]);
    assert.strictEqual(run(fast), want);
}
const other = body.replace('[108, 408]', '[108]');
assert.strictEqual(__hrpgRewritePluginSource(file, other), other);
console.log('key config notes ok');
