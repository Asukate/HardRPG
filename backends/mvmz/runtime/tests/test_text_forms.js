// HTML text boxes laid over the game (src/polyfills.js, issue 58) use the system keyboard.
const assert = require('node:assert/strict'), fs = require('node:fs'), vm = require('node:vm');
const code = fs.readFileSync(__dirname + '/../src/polyfills.js', 'utf8');
const start = code.indexOf('// ---- Text forms laid over the game');
assert(start > 0);

function page(answer) {
    const asked = [], timers = [], native = [];
    const body = { appendChild: e => e, removeChild: e => e };
    const G = {
        console, native,
        setTimeout: fn => { timers.push(fn); },   // like the runtime's: no extra arguments
        __hrpgOpenOsk: (...a) => { asked.push(a); return answer; },
        Graphics: { _canvas: { width: 816, height: 624 }, _upperCanvas: { width: 816, height: 624 } },
        document: { body, getElementById: () => null, querySelector: () => null },
    };
    G.globalThis = G;
    vm.createContext(G);   // elements are plain objects of the runtime's own realm
    vm.runInContext('class E {} HTMLElement = E; document.createElement = () => ' +
        '({ style: {}, focus() { native.push(this); } });', G);
    vm.runInContext(code.slice(start), G);
    return { G, doc: G.document, asked, native, tick() { while (timers.length) timers.shift()(); } };
}
// The way 111_InputForm builds its form.
function form(p, buttons, attrs) {
    const got = { events: [], done: null }, d = p.doc;
    const input = d.createElement('input');
    input.setAttribute('type', 'text');
    input.setAttribute('id', '_111_input');
    for (const k in attrs) input.setAttribute(k, attrs[k]);
    d.body.appendChild(input);
    const all = [input, ...buttons.map(name => {
        const b = d.createElement('input');
        b.setAttribute('type', 'submit');
        b.addEventListener('click', () => {
            got.done = [name, input.value];
            all.forEach(e => e.remove());
        });
        d.body.appendChild(b);
        return b;
    })];
    input.focus();
    ['input', 'change', 'keydown'].forEach(t => input.addEventListener(t, e => got.events.push(e.keyCode || t)));
    return { input, got };
}

{   // typed: the text arrives, cut to the box's length, and OK is pressed
    const p = page('Rosalind'), f = form(p, ['ok'], { maxlength: '5' });
    assert.equal(p.asked.length, 0, 'the keyboard waits until the plugin has set the form up');
    p.tick();
    assert.equal(p.asked.length, 1);
    assert.equal(p.asked[0][2], 5);
    assert.deepEqual(f.got.events, ['input', 'change', 13]);
    assert.deepEqual(f.got.done, ['ok', 'Rosal']);
    assert.equal(p.doc.getElementById('_111_input'), null, 'removed from the page');
}
{   // typed, with a Cancel button: still OK
    const p = page('Zoe'), f = form(p, ['ok', 'cancel']);
    p.tick();
    assert.deepEqual(f.got.done, ['ok', 'Zoe']);
}
{   // cancelled, only OK on the form: goes on with the text that was there
    const p = page(null), f = form(p, ['ok'], { value: 'Boku' });
    p.tick();
    assert.equal(p.asked[0][1], 'Boku');
    assert.deepEqual(f.got.events, [27]);
    assert.deepEqual(f.got.done, ['ok', 'Boku']);
}
{   // cancelled, with a Cancel button
    const p = page(null), f = form(p, ['ok', 'cancel'], { value: 'Boku' });
    p.tick();
    assert.deepEqual(f.got.done, ['cancel', 'Boku']);
}
{   // Enter already closed the form: no button is pressed as well
    const p = page('Zoe'), f = form(p, ['ok']);
    f.input.addEventListener('keydown', () => f.input.remove());
    p.tick();
    assert.equal(f.got.done, null);
}
{   // a form taken away before the keyboard opened
    const p = page('Zoe'), f = form(p, ['ok']);
    p.doc.body.removeChild(f.input);
    p.tick();
    assert.equal(p.asked.length, 0);
}
{   // boxes that are not on the page keep their own focus (keyboard helpers)
    const p = page('Zoe'), input = p.doc.createElement('input');
    input.focus();
    p.tick();
    assert.equal(p.asked.length, 0);
    assert(p.native.length === 1 && p.native[0] === input);
}
{   // plugins measure the engine's canvas and extend HTMLElement
    const p = page(null);
    const r = p.doc.querySelector('#UpperCanvas').getBoundingClientRect();
    assert.deepEqual([r.left, r.top, r.width, r.height], [0, 0, 816, 624]);
    assert.equal(p.doc.querySelector('#nothing'), null);
    p.G.HTMLElement.prototype.postion = function () { return 'here'; };
    assert.equal(p.doc.createElement('input').postion(), 'here');
}
console.log('text forms: ok');
