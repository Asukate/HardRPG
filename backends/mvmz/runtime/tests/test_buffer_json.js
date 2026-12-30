// A Buffer lists and copies only its bytes, as in Node: its internal links
// are hidden.
// Usage: node test_buffer_json.js [polyfills.js]
const fs = require('fs'), path = require('path'), vm = require('vm');
const file = process.argv[2] || path.join(__dirname, '../src/polyfills.js');
const box = { console, setTimeout, clearTimeout };
box.window = box; box.globalThis = box; box.document = { createElement() { return {}; } };
vm.createContext(box);
try { vm.runInContext(fs.readFileSync(file, 'utf8'), box); } catch (e) { console.log('polyfills stopped at: ' + e.message); }
const run = s => { try { return String(vm.runInContext(s, box)); } catch (e) { return 'threw ' + e.message.split('\n')[0]; } };
const B = "(globalThis.Buffer || require('buffer').Buffer)";
const checks = [
    ['is a buffer', `${B}.isBuffer(${B}.from([1,2,3]))`, 'true'],
    ['only byte keys', `Object.keys(${B}.from([1,2,3])).join()`, '0,1,2'],
    ['JSON.stringify', `JSON.stringify({ a: ${B}.from([1,2,3]) }).indexOf('_b')`, '-1'],
    ['Object.assign copy', `Object.keys(Object.assign({}, ${B}.from([7]))).join()`, '0'],
    ['recursive copy', `(function copy(o) { const r = {}; for (const k in o) r[k] = o[k] && typeof o[k] === 'object' ? copy(o[k]) : o[k]; return Object.keys(r).length; })(${B}.from([1,2]))>=2`, 'true'],
    ['slice', `${B}.from([1,2,3]).slice(1).length`, '2'],
    ['toString', `${B}.from('abc').toString('hex')`, '616263'],
];
let bad = 0;
for (const [n, s, want] of checks) { const got = run(s); if (got !== want) { bad++; console.log(`FAIL ${n}: ${got}, want ${want}`); } }
console.log(bad ? `${bad} failed` : 'buffer: all checks passed');
process.exit(bad ? 1 : 0);
