// A headless Chromium for the tests of the packer's page: real folders, no window, no desktop input.
import { spawn } from 'node:child_process';
import { mkdirSync, mkdtempSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

export const sleep = ms => new Promise(r => setTimeout(r, ms));
export async function browser({ width = 1100, height = 900, scale = 1, phone = '', writable = '', origin = 'http://localhost:8790' } = {}) {
  const profile = mkdtempSync(join(tmpdir(), 'hrpack-chromium-'));
  // This throwaway profile may write to the given folder without asking (as after "Allow on every visit"), or to none.
  mkdirSync(join(profile, 'Default'));
  const site = setting => ({ [origin + ',*']: { setting } });
  writeFileSync(join(profile, 'Default/Preferences'), JSON.stringify({ profile: { content_settings: { exceptions: writable ? {
    file_system_access_extended_permission: site(1),
    file_system_access_chooser_data: site({ 'chosen-objects': [{ path: writable, 'display-name': writable.split('/').pop(), 'is-directory': true, readable: true, writable: true }] }),
  } : { file_system_write_guard: site(2) } } } }));
  const p = spawn(process.env.CHROMIUM || 'chromium', ['--headless=new', '--remote-debugging-port=0', `--user-data-dir=${profile}`, '--no-first-run',
    '--disable-background-networking', '--disable-gpu', ...(process.env.CHROMIUM_FLAGS || '').split(' ').filter(Boolean), 'about:blank'], { stdio: ['ignore', 'ignore', 'pipe'] });
  const url = await new Promise((ok, bad) => {
    let s = '';
    p.stderr.on('data', d => { s += d; const m = /ws:\/\/\S+/.exec(s); if (m) ok(m[0]); });
    p.on('exit', () => bad(new Error('chromium stopped: ' + s)));
  });
  const ws = new WebSocket(url), waiting = new Map(), listeners = [];
  await new Promise(r => { ws.onopen = r; });
  let id = 0;
  ws.onmessage = ({ data }) => {
    const m = JSON.parse(data);
    if (m.id) { const w = waiting.get(m.id); waiting.delete(m.id); m.error ? w[1](new Error(m.error.message)) : w[0](m.result); } else listeners.forEach(f => f(m));
  };
  const raw = (method, params = {}, sessionId) => new Promise((ok, bad) => { waiting.set(++id, [ok, bad]); setTimeout(() => bad(new Error(method + ' did not answer')), 90000).unref(); ws.send(JSON.stringify({ id, method, params, sessionId })); });
  const { targetId } = await raw('Target.createTarget', { url: 'about:blank' });
  const { sessionId } = await raw('Target.attachToTarget', { targetId, flatten: true });
  const send = (m, q) => raw(m, q, sessionId), b = { send, raw, log: [], requests: [] };
  listeners.push(m => {
    if (m.method === 'Runtime.exceptionThrown') b.log.push('EXCEPTION ' + (m.params.exceptionDetails.exception?.description || m.params.exceptionDetails.text));
    if (m.method === 'Runtime.consoleAPICalled' || m.method === 'Log.entryAdded') b.log.push(JSON.stringify(m.params.entry?.text || m.params.args?.map(a => a.value)));
    if (m.method === 'Network.requestWillBeSent') b.requests.push(m.params.request.url);
  });
  for (const d of ['Page', 'Runtime', 'Log', 'Network', 'DOM']) await send(d + '.enable');
  await send('Emulation.setDeviceMetricsOverride', { width, height, deviceScaleFactor: scale, mobile: !!phone });
  if (phone) { await send('Emulation.setUserAgentOverride', { userAgent: phone }); await send('Emulation.setTouchEmulationEnabled', { enabled: true, maxTouchPoints: 5 }); }
  b.eval = async (expression, userGesture = false) => {
    const r = await send('Runtime.evaluate', { expression, awaitPromise: true, returnByValue: true, userGesture });
    if (r.exceptionDetails) throw new Error(r.exceptionDetails.exception?.description || r.exceptionDetails.text);
    return r.result.value;
  };
  b.open = async url => { await send('Page.navigate', { url }); await b.until('document.readyState === "complete"'); };
  b.until = async (cond, seconds = 60) => {
    for (const end = Date.now() + seconds * 1000; Date.now() < end; await sleep(100)) if (await b.eval(cond).catch(() => false)) return;
    throw new Error(`still waiting for ${cond}\n${b.log.join('\n')}\n${await b.eval('document.querySelector("main").innerText').catch(() => '')}`);
  };
  b.key = async (key, code = key, text) => { for (const type of [text ? 'keyDown' : 'rawKeyDown', 'keyUp']) await send('Input.dispatchKeyEvent', { type, key, code, text: type === 'keyUp' ? undefined : text, windowsVirtualKeyCode: { Tab: 9, Enter: 13, ' ': 32 }[key] }); };
  b.drop = async (...paths) => {   // as if folders were dragged in from the file manager
    const data = { items: [], files: paths, dragOperationsMask: 1 };
    for (const type of ['dragEnter', 'dragOver', 'drop']) await send('Input.dispatchDragEvent', { type, x: 300, y: 300, data });
  };
  b.choose = async (sel, ...files) => { const { root } = await send('DOM.getDocument'), { nodeId } = await send('DOM.querySelector', { nodeId: root.nodeId, selector: sel }); await send('DOM.setFileInputFiles', { nodeId, files }); };
  b.downloads = folder => raw('Browser.setDownloadBehavior', { behavior: 'allow', downloadPath: folder });
  b.shot = async (file, full = false) => {
    writeFileSync(file, Buffer.from((await send('Page.captureScreenshot', { format: 'png', captureBeyondViewport: full })).data, 'base64'));
  };
  b.pid = p.pid;
  b.close = async () => { if (b.closed) return; b.closed = true; await raw('Browser.close').catch(() => {}); await new Promise(r => p.exitCode === null ? p.on('exit', r) : r()); rmSync(profile, { recursive: true, force: true, maxRetries: 5 }); };
  return b;
}
