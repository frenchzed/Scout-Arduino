// Page tests: loads web/ in headless Chrome against a mock Scout, and checks what the page shows and sends.
// Needs Node.js 22 or later and Chrome or Chromium (set CHROME to its path if it isn't found):
//   node tests/web/run.mjs            all the tests
//   node tests/web/run.mjs wifi ota   only those
// Each check that fails prints FAIL, and the last line counts them. Exits with 1 if any failed.
import http from 'node:http';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import crypto from 'node:crypto';
import {spawn, execFileSync} from 'node:child_process';

const WEB = path.join(path.dirname(new URL(import.meta.url).pathname), '..', '..', 'web');
const PORT = 18080, CDP_PORT = 9333;
const sleep = ms => new Promise(r => setTimeout(r, ms));

// --- Mock Scout: serves web/ like the firmware, keeps settings, and logs the requests ---

const scout = {
  token: '', badPage: false, state: {}, log: [], btRunning: true, pairUntil: 0, sockets: new Set(), streams: new Set(), noSocket: false,
  reset(state) {
    this.token = crypto.randomBytes(16).toString('hex');
    this.badPage = false; this.btRunning = true; this.pairUntil = 0; this.log = []; this.noSocket = false;
    this.state = {camera: 1, framesize: 3, quality: 20, brightness: -1, contrast: 1, saturation: 2, mirror: 1, speed: 5, trim: -100, rotation: 270, flash: 50,
                  wifi: 'ap', ssid: '', apName: 'Scout32', hostname: 'Scout32', appassSet: 0, pagepassSet: 0, ...state};
  },
  reboot() { // A new token, and the WebSockets close, like a restart
    this.token = crypto.randomBytes(16).toString('hex');
    for (const sock of this.sockets) sock.destroy();
  },
  drop() { // Like the Wi-Fi dropping: the videos stop, and the WebSockets close only once the page sends something
    for (const stop of this.streams) stop();
    for (const sock of this.sockets) sock.dead = true;
  },
  requests(re) { return this.log.filter(l => re.test(l)); },
  // Drive commands, over HTTP or the WebSocket
  cars() { return this.requests(/var=car|WS car/).map(l => +l.match(/(?:val=|WS car )(\d+)/)[1]); },
  httpCars() { return this.requests(/var=car/).length; },
};

function respond(req, res, body) {
  const u = new URL(req.url, 'http://x');
  const tokenOk = u.searchParams.get('token') === scout.token;
  const query = u.search.replace(/[?&]token=\w*/, '').replace(/^&/, '?');
  scout.log.push(`${Date.now()} ${req.method} ${u.pathname}${query}${body ? ' ' + body : ''}`);
  const send = (code, text = '') => { res.statusCode = code; res.end(text); };
  const st = scout.state;

  if (u.pathname === '/') {
    return send(200, fs.readFileSync(path.join(WEB, 'index.html'), 'utf8').replace('%TOKEN%', scout.badPage ? '0'.repeat(32) : scout.token));
  }
  if (['/status', '/control', '/settings', '/update'].includes(u.pathname) && !tokenOk) {
    return send(403, 'Missing or old token, reload the page');
  }
  if (u.pathname === '/status') {
    if (scout.pairUntil && Date.now() > scout.pairUntil) { st.controllers = [{name: '8BitDo Zero 2 gamepad', rssi: 0}]; scout.pairUntil = 0; }
    const out = {...st};
    if (st.controllers) out.pairing = scout.pairUntil ? Math.ceil((scout.pairUntil - Date.now()) / 1000) : 0;
    if (!st.camera) for (const k of ['framesize', 'quality', 'brightness', 'contrast', 'saturation', 'mirror']) delete out[k];
    res.setHeader('Content-Type', 'application/json');
    return send(200, JSON.stringify(out));
  }
  if (u.pathname === '/control') {
    const v = u.searchParams.get('var'), val = +u.searchParams.get('val');
    if (v === 'controller') {
      if (!st.controllers || !scout.btRunning) return send(500);
      if (val) scout.pairUntil = Date.now() + 2500; // A controller connects 2.5 s later
      else { st.controllers = []; scout.pairUntil = 0; }
      return send(200);
    }
    if (v !== 'car') st[v] = val;
    return send(200);
  }
  if (u.pathname === '/settings' && req.method === 'POST') {
    const f = new URLSearchParams(body);
    if (f.get('ssid') === 'toolong') return send(400, "The network name can't be longer than 32 bytes");
    if (f.has('pagepass') && !f.has('ssid') && !f.has('appass')) { st.pagepassSet = f.get('pagepass') ? 1 : 0; return send(200, 'Saved'); }
    return send(200, 'Saved, restarting');
  }
  if (u.pathname === '/update' && req.method === 'POST') {
    if (req.headers['x-ota-password'] !== 'right') return send(401, 'Wrong update password');
    return send(200, 'Updated, restarting');
  }
  if (u.pathname === '/stream') { // Like the rover: a frame every 100 ms until the browser closes it
    if (!tokenOk) return send(403);
    const frame = fs.readFileSync(path.join(WEB, 'favicon.png'));
    res.writeHead(200, {'Content-Type': 'multipart/x-mixed-replace;boundary=frame'});
    const timer = setInterval(() => res.write(Buffer.concat([
      Buffer.from(`--frame\r\nContent-Type: image/png\r\nContent-Length: ${frame.length}\r\n\r\n`), frame, Buffer.from('\r\n')])), 100);
    const stop = () => clearInterval(timer);
    scout.streams.add(stop);
    res.on('close', () => { stop(); scout.streams.delete(stop); scout.log.push(`${Date.now()} stream closed`); });
    return;
  }
  const file = path.join(WEB, u.pathname);
  if (/^\/[\w.-]+$/.test(u.pathname) && fs.existsSync(file)) return send(200, fs.readFileSync(file));
  send(404);
}

const server = http.createServer((req, res) => {
  let body = '';
  req.setEncoding('latin1');
  req.on('data', d => { body += d; });
  req.on('end', () => respond(req, res, body.length > 200 ? `(${body.length} bytes)` : body));
});

// The WebSocket, /ws: like the rover, its first message must be the token, or it's closed.
// Logs "WS open" once the token matched, "WS refused", "WS car <n>" for each command, and "WS closed".
server.on('upgrade', (req, sock) => {
  if (new URL(req.url, 'http://x').pathname !== '/ws' || scout.noSocket) { sock.destroy(); return; }
  const accept = crypto.createHash('sha1').update(req.headers['sec-websocket-key'] + '258EAFA5-E914-47DA-95CA-C5AB0DC85B11').digest('base64');
  sock.write(`HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: ${accept}\r\n\r\n`);
  const note = text => scout.log.push(`${Date.now()} ${text}`);
  let checked = false, buf = Buffer.alloc(0);
  scout.sockets.add(sock);
  sock.on('data', d => {
    if (sock.dead) { sock.destroy(); return; }
    buf = Buffer.concat([buf, d]);
    while (buf.length >= 6) { // The page's frames are short and masked: 2 header bytes, 4 mask bytes, then the text
      const op = buf[0] & 0x0f, len = buf[1] & 0x7f;
      if (len > 125 || buf.length < 6 + len) break;
      const text = Buffer.from(buf.subarray(6, 6 + len).map((b, i) => b ^ buf[2 + (i % 4)])).toString();
      buf = buf.subarray(6 + len);
      if (op === 8) { sock.write(Buffer.from([0x88, 0])); sock.destroy(); return; } // Close: answer, like the rover
      if (op !== 1) continue;
      if (!checked) {
        if (text !== `token ${scout.token}`) { note('WS refused'); sock.destroy(); return; }
        checked = true;
        note('WS open');
      } else note(`WS ${text}`);
    }
  });
  sock.on('close', () => { scout.sockets.delete(sock); if (checked) note('WS closed'); });
  sock.on('error', () => {});
});

// --- Chrome, driven over the DevTools protocol ---

function findChrome() {
  if (process.env.CHROME) return process.env.CHROME;
  for (const name of ['google-chrome-stable', 'google-chrome', 'chromium', 'chromium-browser']) {
    try { return execFileSync('which', [name], {encoding: 'utf8'}).trim(); } catch { /* not this one */ }
  }
  throw new Error('Chrome not found: set CHROME to its path');
}

let chrome, ws, nextId = 0, exceptions = [];
const pending = new Map();

async function startChrome() {
  const profile = fs.mkdtempSync(path.join(os.tmpdir(), 'scout-web-tests-'));
  chrome = spawn(findChrome(), ['--headless=new', `--remote-debugging-port=${CDP_PORT}`, `--user-data-dir=${profile}`,
                                '--window-size=500,1500', '--no-first-run',
                                // GitHub's Ubuntu runners don't allow Chrome's sandbox. Only there, on a throwaway machine.
                                ...(process.env.CI ? ['--no-sandbox'] : []), 'about:blank'], {stdio: 'ignore'});
  chrome.on('exit', () => fs.rmSync(profile, {recursive: true, force: true}));
  // Up to 30 seconds: on GitHub's runners, Chrome once took over the 10 seconds this used to wait
  let page;
  for (let i = 0; i < 150 && !page; i++) {
    try { page = (await (await fetch(`http://127.0.0.1:${CDP_PORT}/json/list`)).json()).find(t => t.type === 'page'); } catch {}
    if (!page) await sleep(200);
  }
  if (!page) throw new Error(`Chrome didn't answer on port ${CDP_PORT} within 30 seconds`);
  ws = new WebSocket(page.webSocketDebuggerUrl);
  await new Promise(r => { ws.onopen = r; });
  ws.onmessage = e => {
    const m = JSON.parse(e.data);
    if (m.id && pending.has(m.id)) { pending.get(m.id)(m); pending.delete(m.id); }
    if (m.method === 'Runtime.exceptionThrown') exceptions.push(m.params.exceptionDetails.exception?.description || m.params.exceptionDetails.text);
  };
  await cdp('Runtime.enable');
  await cdp('Page.enable');
}

function cdp(method, params = {}) {
  return new Promise(r => { const id = ++nextId; pending.set(id, r); ws.send(JSON.stringify({id, method, params})); });
}

// Evaluates JavaScript in the page and returns its value
async function E(expr) {
  const r = await cdp('Runtime.evaluate', {expression: expr, returnByValue: true, awaitPromise: true});
  if (r.result.exceptionDetails) throw new Error(`${expr}: ${r.result.exceptionDetails.exception?.description}`);
  return r.result.result.value;
}

const key = (type, k, code) => cdp('Input.dispatchKeyEvent', {type, key: k, code: k, windowsVirtualKeyCode: code});

// Loads the page against a fresh mock Scout. Dialogs (confirm) answer window.answer, true by default.
async function load(state = {}, mock = {}) {
  scout.reset(state);
  Object.assign(scout, mock);
  exceptions = [];
  await cdp('Page.navigate', {url: `http://127.0.0.1:${PORT}/`});
  await sleep(1200);
  await E(`window.answer = true; window.asked = []; window.confirm = q => { asked.push(q); return window.answer; }`);
}

// --- Checks ---

let checks = 0, fails = 0;
function check(name, ok, got) {
  checks++;
  if (ok) return;
  fails++;
  console.log(`FAIL ${name}${got !== undefined ? ': got ' + JSON.stringify(got) : ''}`);
}
const noExceptions = () => check('no uncaught exceptions', exceptions.length === 0, exceptions);

const tests = {
  async settings() {
    await load();
    const ui = await E(`({speed: speed.value, trim: trim.value, flash: flash.value, quality: quality.value, framesize: framesize.value,
                          turned: drive.classList.contains('turned')})`);
    check('sliders show the saved settings', ui.speed === '5' && ui.trim === '-100' && ui.flash === '50' && ui.quality === '20' &&
          ui.framesize === '3', ui);
    check('the saved rotation (270) is applied, the page doing the last 90', ui.turned, ui);
    const fit = await E(`(v => (s => ({vw: v.width, vh: v.height, sw: s.width, sh: s.height, dx: s.x - v.x, dy: s.y - v.y}))(
                           stream.getBoundingClientRect()))(video.getBoundingClientRect())`);
    check('the frame takes the upright video\'s shape, and the turned video fills it', Math.abs(fit.vh / fit.vw - 4 / 3) < 0.02 &&
          Math.abs(fit.sw - fit.vw) < 1 && Math.abs(fit.sh - fit.vh) < 1 && Math.abs(fit.dx) < 1 && Math.abs(fit.dy) < 1, fit);
    check('the video starts, on the page\'s address', (await E(`stream.src`)) === (await E(`location.origin`)) + '/stream?token=' + scout.token);
    await E(`speed.value = 2; speed.dispatchEvent(new Event('change'))`);
    await E(`rotate.click()`);
    await sleep(300);
    check('a slider change is sent', scout.requests(/var=speed&val=2$/).length === 1, scout.log);
    const pic = await E(`({b: brightness.value, c: contrast.value, s: saturation.value, m: mirror.checked, shown: !picturebox.hidden})`);
    check('the picture settings show the saved ones', pic.b === '-1' && pic.c === '1' && pic.s === '2' && pic.m === true && pic.shown, pic);
    await E(`brightness.value = 2; brightness.dispatchEvent(new Event('change')); mirror.click()`);
    await sleep(300);
    check('changing them is sent', scout.requests(/var=brightness&val=2$/).length === 1 && scout.requests(/var=mirror&val=0$/).length === 1,
          scout.log);
    await E(`openSettings(); picturebox.open = true; quality.scrollIntoView()`);
    const q = await E(`(r => ({x: r.right - 3, y: r.y + r.height / 2}))(quality.getBoundingClientRect())`);
    for (const type of ['mousePressed', 'mouseReleased']) await cdp('Input.dispatchMouseEvent', {type, ...q, button: 'left', clickCount: 1});
    await sleep(300);
    check('Quality is sharpest to the right (10)', scout.requests(/var=quality&val=10$/).length === 1, scout.log);
    check('rotating sends the new rotation', scout.state.rotation === 0 && !(await E(`drive.classList.contains('turned')`)));
    await E(`rotate.click(); rotate.click()`);
    await sleep(300);
    check('at 180, the page doesn\'t turn the video, the camera does', scout.state.rotation === 180 &&
          !(await E(`drive.classList.contains('turned')`)));
    noExceptions();
  },

  async hidden() {
    await load();
    // The test's own document.hidden, removed at the end so leaving the page works as usual
    const hide = h => E(`Object.defineProperty(document, 'hidden', {get: () => ${h}, configurable: true});
                         document.dispatchEvent(new Event('visibilitychange'))`);
    check('the video plays', (await E(`stream.src`)).includes('/stream'));
    scout.log = [];
    await hide(true);
    await sleep(500);
    check('hiding the page stops it', scout.requests(/stream closed/).length === 1 && !(await E(`stream.src`)), scout.log);
    await hide(false);
    await sleep(500);
    check('showing the page starts it again', scout.requests(/GET \/stream/).length === 1 && scout.requests(/stream closed/).length === 1,
          scout.log);
    await E(`delete document.hidden`);
    await load({camera: 0});
    scout.log = [];
    await hide(true);
    await hide(false);
    await sleep(300);
    check('without a camera, showing the page doesn\'t start it', scout.requests(/GET \/stream/).length === 0, scout.log);
    await E(`delete document.hidden`);
    noExceptions();
  },

  async noCamera() {
    await load({camera: 0});
    const ui = await E(`({video: stream.style.display, msg: getComputedStyle(nocam).display, q: quality.disabled, f: framesize.disabled, src: stream.src})`);
    check('without a camera, a message replaces the video', ui.video === 'none' && ui.msg === 'flex' && !ui.src.includes('stream'), ui);
    check('without a camera, the video sliders are disabled', ui.q && ui.f, ui);
    check('and the picture settings are hidden', await E(`picturebox.hidden`));
    noExceptions();
  },

  async driving() {
    await load();
    await sleep(1500);
    check('loading the page sends no driving command', scout.cars().length === 0, scout.cars());
    await key('keyDown', 'ArrowUp', 38);
    await sleep(2500);
    await key('keyUp', 'ArrowUp', 38);
    await sleep(1500);
    check('holding up resends forward every second, release stops once', JSON.stringify(scout.cars()) === '[1,1,1,5]', scout.cars());
    const times = scout.requests(/var=car&val=1|WS car 1/).map(l => +l.split(' ')[0]);
    const gaps = times.slice(1).map((t, i) => t - times[i]);
    check('the resends are a second apart', gaps.length === 2 && gaps.every(g => g > 800 && g < 1300), gaps);
    check('they go over the WebSocket', scout.httpCars() === 0 && scout.requests(/WS open/).length === 1, scout.log);

    scout.log = [];
    await E(`window.dispatchEvent(new Event('blur'))`);
    await sleep(300);
    check('losing focus while stopped sends nothing', scout.cars().length === 0, scout.cars());
    await key('keyDown', 'ArrowLeft', 37);
    await sleep(300);
    await E(`window.dispatchEvent(new Event('blur'))`);
    await sleep(300);
    check('losing focus while driving stops', JSON.stringify(scout.cars()) === '[3,5]', scout.cars());

    scout.log = [];
    await E(`openSettings(); wifibox.open = true; ssid.focus()`);
    await key('keyDown', 'ArrowUp', 38);
    await sleep(400);
    await key('keyUp', 'ArrowUp', 38);
    check('arrows in a text field don\'t drive', scout.cars().length === 0, scout.cars());
    noExceptions();
  },

  async homeScreen() {
    await load();
    const got = await E(`(async () => {
      const m = await (await fetch(document.querySelector('link[rel=manifest]').href)).json();
      const icons = [...m.icons.map(i => i.src), document.querySelector('link[rel=apple-touch-icon]').getAttribute('href')];
      const ok = await Promise.all(icons.map(async src => { const r = await fetch(src); const b = await createImageBitmap(await r.blob());
                                                             return r.ok && b.width === b.height ? b.width : 0; }));
      return {name: m.name, display: m.display, sizes: m.icons.map(i => i.sizes), ok};
    })()`);
    check('the manifest loads, and its icons are square images of their size', got.name === 'Scout32' && got.display === 'fullscreen' &&
          JSON.stringify(got.ok) === '[192,512,180]' && JSON.stringify(got.sizes) === '["192x192","512x512"]', got);
    noExceptions();
  },

  async fullscreen() {
    await load();
    const fill = await E(`(r => ({w: r.width, h: r.height, W: innerWidth, H: innerHeight, settings: settings.hidden}))(drive.getBoundingClientRect())`);
    check('the driving view fills the window, the settings hidden', fill.w === fill.W && fill.h === fill.H && fill.settings, fill);
    check('where the browser allows full screen, its button shows', !(await E(`fullscreen.hidden`)));
    const click = () => cdp('Runtime.evaluate', {expression: 'fullscreen.click()', userGesture: true});
    await click();
    await sleep(500);
    check('it makes the page full screen', await E(`document.fullscreenElement === document.documentElement`));
    await click();
    await sleep(500);
    check('pressing it again goes back', await E(`document.fullscreenElement === null`));
    noExceptions();
  },

  async videoOnly() {
    await load({controllers: []});
    const shown = () => E(`({only: drive.classList.contains('videoonly'), pressed: videoonly.getAttribute('aria-pressed'),
                             pads: getComputedStyle(padfb).display !== 'none' && getComputedStyle(padlr).display !== 'none',
                             fills: (r => r.width === innerWidth && r.height === innerHeight)(video.getBoundingClientRect())})`);
    let s = await shown();
    check('the pads show at first', !s.only && s.pads && s.pressed === 'false', s);
    await E(`videoonly.click()`);
    s = await shown();
    check('the button hides them, and the video fills the screen', s.only && !s.pads && s.fills && s.pressed === 'true', s);
    await E(`videoonly.click()`);
    check('pressing it again brings them back', (await shown()).pads);
    scout.state.controllers = [{name: 'Pad', rssi: 0}];
    await sleep(3300);
    check('a controller connecting turns video only on', (await shown()).only);
    await E(`videoonly.click()`);
    await sleep(3300);
    check('the button still turns it off while it stays connected', !(await shown()).only);
    scout.state.controllers = [];
    await sleep(3300);
    await E(`videoonly.click()`);
    scout.state.controllers = [{name: 'Pad', rssi: 0}];
    await sleep(3300);
    scout.state.controllers = [];
    await sleep(3300);
    check('the controller disconnecting turns it off', !(await shown()).only);
    await E(`openSettings()`);
    const polls = scout.requests(/GET \/status/).length;
    await sleep(3300);
    check('with the settings open, the page doesn\'t check for controllers', scout.requests(/GET \/status/).length === polls);
    check('the settings cover the driving view', await E(`(r => r.width === innerWidth && r.height === innerHeight)(settings.getBoundingClientRect())`));
    await E(`closesettings.click()`);
    check('and close', await E(`settings.hidden`));
    await load({controllers: [{name: 'Pad', rssi: 0}]});
    check('a controller already connected when the page opens: video only', (await shown()).only);
    await load();
    const polled = scout.requests(/GET \/status/).length;
    await sleep(3300);
    check('without controllers in the firmware, the page doesn\'t check', scout.requests(/GET \/status/).length === polled);
    noExceptions();
  },

  async touch() {
    await load();
    const centre = id => E(`(r => ({x: r.x + r.width / 2, y: r.y + r.height / 2}))(${id}.getBoundingClientRect())`);
    const touch = (type, p) => cdp('Input.dispatchTouchEvent', {type, touchPoints: p ? [p] : []});
    await E(`forward.scrollIntoView()`);
    const f = await centre('forward');
    await touch('touchStart', f);
    await sleep(300);
    check('a held button shows it', await E(`forward.classList.contains('held')`));
    await sleep(1000);
    await touch('touchEnd');
    await sleep(300);
    check('holding Forward drives, lifting the finger stops', JSON.stringify(scout.cars()) === '[1,1,5]', scout.cars());
    check('and it no longer shows held', !(await E(`forward.classList.contains('held')`)));
    scout.log = [];
    await E(`turnleft.dispatchEvent(new PointerEvent('pointerdown', {bubbles: true}))`);
    await sleep(300);
    await E(`turnleft.dispatchEvent(new PointerEvent('pointercancel', {bubbles: true}))`);
    await sleep(300);
    check('a touch the browser takes over stops too', JSON.stringify(scout.cars()) === '[3,5]', scout.cars());
    check('a long press opens no menu', !(await E(`turnright.dispatchEvent(new MouseEvent('contextmenu', {bubbles: true, cancelable: true}))`)));
    noExceptions();
  },

  async socket() {
    await load({}, {noSocket: true});
    await key('keyDown', 'ArrowUp', 38);
    await sleep(300);
    await key('keyUp', 'ArrowUp', 38);
    await sleep(300);
    check('without the WebSocket, commands go over HTTP', scout.httpCars() === 2 && JSON.stringify(scout.cars()) === '[1,5]', scout.log);
    scout.noSocket = false;
    await sleep(2500);
    scout.log = [];
    await key('keyDown', 'ArrowUp', 38);
    await sleep(300);
    check('it reconnects, then commands use it', scout.httpCars() === 0 && JSON.stringify(scout.cars()) === '[1]', scout.log);
    await cdp('Page.navigate', {url: 'about:blank'});
    await sleep(500);
    check('leaving the page closes it, which stops the rover', scout.requests(/WS closed/).length === 1, scout.log);
    const history = (await cdp('Page.getNavigationHistory')).result;
    await cdp('Page.navigateToHistoryEntry', {entryId: history.entries[history.currentIndex - 1].id});
    await sleep(3000);
    check('coming back opens it again', scout.requests(/WS open/).length === 1, scout.log);
    noExceptions();
  },

  async token() {
    await load();
    scout.reboot();
    await key('keyDown', 'ArrowUp', 38);
    await sleep(2000);
    await key('keyUp', 'ArrowUp', 38);
    await sleep(500);
    check('after a restart, the page reloads to get the new token', scout.requests(/GET \/$/).length === 2, scout.requests(/GET \/$/));
    scout.log = [];
    await key('keyDown', 'ArrowUp', 38);
    await sleep(300);
    await key('keyUp', 'ArrowUp', 38);
    await sleep(300);
    check('and drives with it', (await E(`token`)) === scout.token && JSON.stringify(scout.cars()) === '[1,5]', scout.cars());

    scout.badPage = true;
    await cdp('Page.navigate', {url: `http://127.0.0.1:${PORT}/`});
    await sleep(1000);
    scout.log = [];
    for (let i = 0; i < 3; i++) { await key('keyDown', 'ArrowUp', 38); await sleep(300); await key('keyUp', 'ArrowUp', 38); await sleep(300); }
    await sleep(2000);
    check('a page that never had a valid token doesn\'t keep reloading', scout.requests(/GET \/$/).length === 0, scout.requests(/GET \/$/));
    scout.badPage = false;
    await load();
    scout.log = [];
    scout.reboot();
    await sleep(3000);
    check('after a restart, an idle page reloads too, when the WebSocket is refused', scout.requests(/GET \/$/).length === 1 &&
          (await E(`token`)) === scout.token, scout.requests(/GET \/$/));
  },

  async dropped() {
    await load();
    await sleep(500);
    scout.log = [];
    scout.drop();
    await sleep(6000);
    check('after the Wi-Fi drops, the page notices, reconnects and restarts the video', scout.requests(/WS closed/).length === 1 &&
          scout.requests(/WS open/).length === 1 && scout.requests(/GET \/stream\?n=1$/).length === 1, scout.log);
    noExceptions();
  },

  async wifi() {
    await load();
    await E(`wifibox.open = true`);
    check('the state says the Scout runs its own network', (await E(`wifistate.textContent`)) === 'Running its own network Scout32 (open).');
    await E(`ssid.value = 'Home Net&=+ é'; pass.value = 'p@ss w+rd&x=1%'; joinNetwork()`);
    await sleep(500);
    check('joining asks first', (await E(`asked.pop()`)) === 'Join Home Net&=+ é at startup?\n\nThe Scout will restart.');
    const post = scout.requests(/POST \/settings/).pop() || '';
    check('joining sends the name and password, encoded', post.endsWith('ssid=Home%20Net%26%3D%2B%20%C3%A9&pass=p%40ss%20w%2Brd%26x%3D1%25'), post);
    check('and says it restarts', (await E(`wifimsg.textContent`)).startsWith('Saved. The Scout is restarting and joining Home Net&=+ é.'));
    await E(`ssid.value = ''; joinNetwork()`);
    check('joining without a name asks for one', (await E(`wifimsg.textContent`)) === 'Enter the network name.');
    await E(`ssid.value = 'toolong'; joinNetwork()`);
    await sleep(500);
    check('the Scout\'s error message is shown', (await E(`wifimsg.textContent`)) === "The network name can't be longer than 32 bytes");
    await E(`appass.value = 'short'; setApPassword()`);
    check('a short password is refused on the page', (await E(`wifimsg.textContent`)) === 'The password needs at least 8 characters.');
    const posts = scout.requests(/POST \/settings/).length;
    await E(`window.answer = false; forgetNetwork()`);
    await sleep(300);
    check('cancelling sends nothing', scout.requests(/POST \/settings/).length === posts);
    await E(`window.answer = true; forgetNetwork()`);
    await sleep(500);
    check('forgetting sends an empty name', (scout.requests(/POST \/settings/).pop() || '').endsWith(' ssid='));
    await load({wifi: 'fallback', ssid: 'Maison "Wi-Fi" <b>'});
    check('the fallback state names the network', (await E(`wifistate.textContent`)) === "Couldn't join Maison \"Wi-Fi\" <b>, running its own network Scout32 (open).");
    check('the network field is filled in', (await E(`ssid.value`)) === 'Maison "Wi-Fi" <b>');
    noExceptions();
  },

  async pagePassword() {
    await load();
    await E(`pagepassbox.open = true`);
    check('the state says there is no password', (await E(`pagepassstate.textContent`)) === "The page doesn't ask for a password.");
    await E(`pagepass.value = 'short'; setPagePassword()`);
    check('a short password is refused', (await E(`pagepassmsg.textContent`)) === 'The password needs at least 8 characters.');
    await E(`pagepass.value = 'longenough'; setPagePassword()`);
    await sleep(500);
    check('setting it sends it', (scout.requests(/POST \/settings/).pop() || '').endsWith(' pagepass=longenough'));
    check('and updates the state', (await E(`pagepassstate.textContent`)) === 'The page asks for a password.');
    noExceptions();
  },

  async ota() {
    await load();
    await E(`fwbox.open = true; updateFirmware()`);
    check('updating without a file asks for one', (await E(`fwmsg.textContent`)) === 'Choose the firmware file.');
    const bin = path.join(os.tmpdir(), `scout-web-tests-${process.pid}.bin`);
    fs.writeFileSync(bin, Buffer.alloc(300000, 0xE9));
    const doc = await cdp('DOM.getDocument');
    const input = await cdp('DOM.querySelector', {nodeId: doc.result.root.nodeId, selector: '#fwfile'});
    await cdp('DOM.setFileInputFiles', {nodeId: input.result.nodeId, files: [bin]});
    await E(`fwpass.value = 'wrong'; updateFirmware()`);
    await sleep(800);
    check('a wrong password shows the Scout\'s message', (await E(`fwmsg.textContent`)) === 'Wrong update password');
    await E(`fwpass.value = 'right'; updateFirmware()`);
    await sleep(800);
    check('the whole file is sent', (scout.requests(/POST \/update/).pop() || '').endsWith('(300000 bytes)'));
    check('success says it restarts', (await E(`fwmsg.textContent`)).startsWith('Updated. The Scout is restarting'));
    fs.rmSync(bin);
    noExceptions();
  },

  async controllers() {
    await load();
    check('without controllers in the firmware, the section is hidden', await E(`controllerbox.hidden`));
    await load({controllers: [{name: 'Pad <b>"1"</b>', rssi: -12}, {name: 'Near', rssi: 0}, {name: 'Unmeasured'}]});
    check('the connected controllers are listed with their signal', (await E(`controllerstate.textContent`)) ===
          'Connected: Pad <b>"1"</b> (signal -12 dB), Near (signal good), Unmeasured.');
    await load({controllers: []});
    await E(`openSettings(); controllerbox.open = true; pairController()`);
    await sleep(1000); // The page asks for the state after half a second
    const pairing = await E(`[controllermsg.textContent, controllerstate.textContent]`);
    check('pairing shows it\'s pairing', pairing[0] === 'Pairing.' && pairing[1].includes('Pairing, '), pairing);
    await sleep(4000); // It asks every 2 seconds
    check('once one connects, it shows', (await E(`controllerstate.textContent`)) === 'Connected: 8BitDo Zero 2 gamepad (signal good).');
    const polls = scout.requests(/GET \/status/).length;
    await sleep(2500);
    check('and the page stops asking', scout.requests(/GET \/status/).length === polls);
    await E(`window.answer = false; forgetControllers()`);
    await sleep(300);
    check('forgetting asks first', (await E(`asked.pop()`)).startsWith('Forget all the paired controllers?') && scout.state.controllers.length === 1);
    await E(`window.answer = true; forgetControllers()`);
    await sleep(800);
    check('forgetting removes them', (await E(`controllerstate.textContent`)) === 'No controller connected.');
    scout.btRunning = false;
    await E(`pairController()`);
    await sleep(500);
    check('without Bluetooth, pairing says so', (await E(`controllermsg.textContent`)) === "Bluetooth isn't running on the Scout.");
    noExceptions();
  },

  async status() {
    await load({controllers: [{name: '8BitDo Zero 2 gamepad', rssi: -42}], uptime: 3723, reset: 'power on', heap: 51200, heapMin: 40960,
                heapBlock: 30720, psram: 4000000, rssi: -67, channel: 6, temp: 61.5, tempMax: 63, cpu: [12, 3], fps: 0, video: 0,
                driving: 'stopped', stops: 2});
    await sleep(1500);
    check('the status isn\'t polled while closed', scout.requests(/GET \/status/).length === 1, scout.requests(/GET \/status/).length);
    await E(`openSettings(); healthbox.open = true`);
    await sleep(3100);
    const polls = scout.requests(/GET \/status/).length - 1;
    check('open, it\'s polled every second', polls >= 3 && polls <= 5, polls);
    const tiles = await E(`[...document.getElementById('tiles').children].map(t => t.hidden ? null :
                            [...t.children].slice(0, 3).map(c => c.textContent).join(' | ') + (t.className.includes('warn') ? ' [warn]' : ''))`);
    check('the tiles show the stats', JSON.stringify(tiles) === JSON.stringify([
      'Chip temperature | 61.5 °C | peak 63.0 °C, rough', 'CPU load | 12 % / 3 % | core 0 / core 1',
      'Free memory | 50 KB | lowest 40 KB, block 30 KB', 'Wi-Fi signal | -67 dBm | fair, channel 6',
      'Bluetooth signal | -42 dB | 8BitDo Zero 2 gamepad', 'Video | 0.0 fps | 0 KB/s']), tiles);
    check('the text lines show the rest', (await E(`health.textContent`)) ===
          'Running for 1 h 2 min, started by: power on.\nPSRAM: 3906 KB free.\nStopped, failsafe stops since boot: 2.');
    Object.assign(scout.state, {temp: 85, heapMin: 10000, rssi: -80});
    await sleep(1200);
    const warned = await E(`[...document.getElementById('tiles').children].filter(t => t.className.includes('warn')).map(t => t.firstChild.textContent)`);
    check('hot, low on memory or weak Wi-Fi turns red', JSON.stringify(warned) === '["Chip temperature","Free memory","Wi-Fi signal"]', warned);
    await E(`healthbox.open = false`);
    await sleep(300);
    const closed = scout.requests(/GET \/status/).length;
    await sleep(2200);
    check('closing stops the polling', scout.requests(/GET \/status/).length === closed);
    await E(`healthbox.open = true; closeSettings()`);
    await sleep(300);
    const hidden = scout.requests(/GET \/status/).length;
    await sleep(2200);
    check('and so does closing the settings with it open (the controller check, every 3 s, asks at most once)',
          scout.requests(/GET \/status/).length - hidden <= 1, scout.requests(/GET \/status/).length - hidden);
    noExceptions();
  },
};

const only = process.argv.slice(2);
for (const name of only) if (!tests[name]) { console.log(`No test named ${name}. Tests: ${Object.keys(tests).join(', ')}`); process.exit(2); }
await new Promise(r => server.listen(PORT, '127.0.0.1', r));
await startChrome();
try {
  for (const [name, test] of Object.entries(tests)) {
    if (only.length && !only.includes(name)) continue;
    console.log(`-- ${name}`);
    await test();
  }
} finally {
  ws.close();
  chrome.kill();
  server.close();
}
console.log(`${checks - fails}/${checks} checks passed`);
process.exit(fails ? 1 : 0);
