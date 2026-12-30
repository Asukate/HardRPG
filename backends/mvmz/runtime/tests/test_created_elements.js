// document.getElementById must find elements the game made without keeping every
// canvas the game ever made in memory (src/polyfills.js, issue 124).
// Run with: node --expose-gc test_created_elements.js (it restarts itself without the flag).
const assert = require('node:assert/strict'), fs = require('node:fs'), vm = require('node:vm');
if (typeof gc !== 'function') {
    const r = require('node:child_process').spawnSync(process.execPath, ['--expose-gc', __filename], { stdio: 'inherit' });
    process.exit(r.status === null ? 1 : r.status);
}
const code = fs.readFileSync(__dirname + '/../src/polyfills.js', 'utf8');
const start = code.indexOf('// ---- Minimal DOM query / element helpers'), end = code.indexOf('\n// ----', start + 10);
assert(start > 0);
const part = code.slice(start, end > 0 ? end : undefined);

function page(extra) {
    // body as in jsbridge.cpp: appendChild returns the child and keeps nothing.
    // An element's own appendChild keeps nothing either (canvases have none).
    const doc = { createElement: tag => tag === 'canvas' ? { tagName: tag, style: {} }
                      : { tagName: tag, style: {}, appendChild: e => e },
                 head: { appendChild: e => e },
                  body: { appendChild: e => e, removeChild: e => { if (extra && extra.told) extra.told.push(e.id); }, children: [] } };
    const G = Object.assign({ console, document: doc, WeakRef }, extra);
    G.globalThis = G;
    vm.createContext(G);
    vm.runInContext(part, G);
    doc.G = G;
    return doc;
}
const settle = async () => { for (let i = 0; i < 4; i++) { await new Promise(r => setTimeout(r, 5)); gc(); } };

{   // a plugin adds rules to the page's sheet, as TDDP_MouseSystemEx does
    const sheet = page().styleSheets[0];
    assert.equal(sheet.insertRule('.a { cursor: help; }', sheet.cssRules.length), 0);
    assert.equal(sheet.insertRule('.b { cursor: wait; }', sheet.cssRules.length), 1);
    assert.equal(sheet.cssRules[1].cssText, '.b { cursor: wait; }');
    sheet.deleteRule(0);
    assert.equal(sheet.cssRules.length, 1);
}

(async () => {
    {   // canvases nobody uses go away, however early they were made
        const doc = page();
        const refs = [];
        (() => { for (let i = 0; i < 300; i++) refs.push(new WeakRef(doc.createElement('canvas'))); })();
        await settle();
        assert.equal(refs.filter(r => r.deref()).length, 0, 'unused canvases are still held');
    }
    {   // on the page: found by id with no other reference, until it is removed
        const doc = page();
        (() => {
            const a = doc.createElement('div'); a.id = 'box'; doc.body.appendChild(a);
            const b = doc.createElement('div'); doc.body.appendChild(b); b.id = 'late';
        })();
        await settle();
        assert.equal(doc.getElementById('box').id, 'box');
        assert.equal(doc.getElementById('late').id, 'late');
        (() => { doc.body.removeChild(doc.getElementById('box')); doc.getElementById('late').remove(); })();
        await settle();
        assert.equal(doc.getElementById('box'), null);
        assert.equal(doc.getElementById('late'), null);
    }
    {   // a canvas on the page knows its parent, and every way off the page tells the runtime
        const off = [], doc = page({ told: off });
        const canvas = id => { const c = doc.createElement('canvas'); c.id = id; c.getContext = () => null; doc.body.appendChild(c); return c; };
        const a = canvas('a'), b = canvas('b'), c = canvas('c');
        assert.equal(a.parentNode, doc.body);
        doc.body.removeChild(a);
        b.remove();
        c.parentNode.removeChild(c);
        assert.deepEqual(off, ['a', 'b', 'c']);
        assert.equal(a.parentNode, null);
        assert.equal(b.parentElement, null);
        b.remove();   // not on the page: nothing happens
        assert.equal(off.length, 3);
    }
    {   // found after any number of elements, also when not on the page but in use
        const doc = page(), keep = [];
        for (let i = 0; i < 2000; i++) { const e = doc.createElement('div'); e.id = 'e' + i; keep.push(e); }
        assert.equal(doc.getElementById('e0'), keep[0]);
        assert.equal(doc.getElementById('e1999'), keep[1999]);
        assert.equal(doc.getElementById('nothing'), null);
        const twin = doc.createElement('div'); twin.id = 'e5';
        assert.equal(doc.getElementById('e5'), twin, 'the newest one wins, as before');
    }
    {   // an element inside a box on the page stays, and goes with the box
        const doc = page();
        (() => {
            const box = doc.createElement('div'), input = doc.createElement('input');
            box.id = 'box'; input.id = 'inside';
            box.appendChild(input); doc.body.appendChild(box);
            const css = doc.createElement('style'); css.id = 'css'; doc.head.appendChild(css);
        })();
        await settle();
        assert.equal(doc.getElementById('inside').id, 'inside');
        assert.equal(doc.getElementById('css').id, 'css');
        (() => doc.getElementById('box').remove())();
        await settle();
        assert.equal(doc.getElementById('inside'), null);
    }
    for (const how of ['removeChild', 'remove', 'parent']) {   // put on the page, moved, dropped
        const doc = page(), keep = { a: doc.createElement('div'), b: doc.createElement('div') };
        doc.body.appendChild(keep.a);
        const ref = (() => {
            const c = doc.createElement('canvas'); c.id = 'moved';
            doc.body.appendChild(c); keep.a.appendChild(c); keep.b.appendChild(c);
            return new WeakRef(c);
        })();
        await settle();
        assert(ref.deref(), 'still in a box');
        (() => {
            const c = ref.deref();
            doc.body.removeChild(c); keep.a.removeChild(c);   // it is no longer in these
        })();
        await settle();
        assert(ref.deref(), 'only its own parent can take it out');
        (() => {
            if (how === 'removeChild') keep.b.removeChild(ref.deref());
            else if (how === 'remove') ref.deref().remove();
            else keep.b = null;
        })();
        await settle();
        assert.equal(ref.deref(), undefined, how + ': a moved element is still held');
        assert.equal(doc.getElementById('moved'), null);
    }
    {   // document.removeEventListener
        const doc = page(), G = doc.G, a = () => {}, b = () => {};
        a.__evtType = 'keydown'; b.__evtType = 'mousedown';   // as js_doc_addEventListener does
        doc.removeEventListener('keydown', a);
        G.__keyListeners = [a, b];
        const during = G.__keyListeners;
        doc.removeEventListener('keyup', a);
        doc.removeEventListener('keydown', null);
        assert.equal(G.__keyListeners.length, 2);
        doc.removeEventListener('keydown', a);
        assert.deepEqual([...G.__keyListeners], [b]);
        assert.equal(during.length, 2, 'a list being called is left alone');
    }
    {   // the elements of index.html: its canvas is one (Look Outside clears it every second)
        const html = '<div id="box"></div><canvas id="refresher" style="width:100%"></div><canvas class=x id=\'two\'>';
        const doc = page({ require: () => ({ readFileSync: () => html }) });
        assert.deepEqual(['box', 'refresher', 'two'].map(id => doc.getElementById(id).tagName), ['div', 'canvas', 'canvas']);
        assert.equal(doc.getElementById('refresher'), doc.getElementById('refresher'));
        assert.equal(doc.getElementById('three'), null);
    }
    {   // a script engine without weak references: found as before, canvases not held
        const doc = page({ WeakRef: undefined });
        (() => { const a = doc.createElement('div'); a.id = 'old'; })();
        const ref = (() => new WeakRef(doc.createElement('canvas')))();
        await settle();
        assert.equal(doc.getElementById('old').id, 'old');
        assert.equal(ref.deref(), undefined);
    }
    console.log('created elements: ok');
})().catch(e => { console.error(e); process.exit(1); });
