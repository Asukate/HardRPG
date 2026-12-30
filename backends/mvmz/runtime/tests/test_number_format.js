// toLocaleString without ICU (src/polyfills.js) against this Node's own ICU.
// Not compared: fi, sv, nb (their minus is U+2212, which game fonts often lack; ours is '-').
const assert = require('node:assert/strict'), fs = require('node:fs'), vm = require('node:vm');
const code = fs.readFileSync(__dirname + '/../src/polyfills.js', 'utf8');
const start = code.indexOf('// ---- Minimal Intl'), end = code.indexOf('// ----', start + 20);
assert(start > 0 && end > start);
const G = vm.createContext({});
vm.runInContext('delete globalThis.Intl; Number.prototype.toLocaleString = function () { return this.toString(); };', G);
vm.runInContext(code.slice(start, end), G);
const ours = vm.runInContext('(function (n, l, o) { return n.toLocaleString(l, o); })', G);
const intl = vm.runInContext('(function (n, l, o) { return new Intl.NumberFormat(l, o).format(n); })', G);

const numbers = [0, -0, 7, 999, 1000, 3225, 1379, -3225, 12345, 1234567, 99999999, 0.5, 1234.5678, -0.0004, 2.5, 1e15, NaN, Infinity, -Infinity];
for (let i = 0; i < 400; i++) numbers.push((i * 7919.37 % 1e7) - 5e6);
const options = [undefined, { minimumFractionDigits: 0 }, { minimumFractionDigits: 2 }, { maximumFractionDigits: 0 },
    { useGrouping: false }, { style: 'percent' }, { minimumFractionDigits: 1, maximumFractionDigits: 1 }, { minimumIntegerDigits: 2 }];
let checks = 0;
for (const locale of ['en', 'en-US', 'ja', 'ja-JP', 'zh-CN', 'ko', 'de', 'it', 'es', 'es-ES', 'es-MX', 'nl', 'id', 'tr', 'da', 'vi',
    'pt', 'pt-BR', 'pt-PT', 'fr', 'fr-CA', 'ru', 'uk', 'pl', 'cs', 'hu', 'bg'])
    for (const o of options) for (const n of numbers) {
        if (o && o.style === 'percent' && !/^(en|ja|zh|ko|it|pt-BR)/.test(locale)) continue;   // a space before the sign
        if (Number.isNaN(n) && !/^(en|ja|zh|ko|it|es|de|pt|pl)/.test(locale)) continue;
        const want = n.toLocaleString(locale, o);
        assert.equal(ours(n, locale, o), want, `${n} ${locale} ${JSON.stringify(o)}`);
        assert.equal(intl(n, locale, o), want);
        checks++;
    }
assert.equal(ours(3225), '3,225');
console.log('number format: ok', checks);
