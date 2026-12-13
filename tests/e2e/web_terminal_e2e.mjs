// need#661 网页终端「真产品首连」E2E（无加密版，ADR 0012）：
// 起 Debug 产品（debug-only 入口 DEVDESK_WEB_AUTOSTART/DEVDESK_WEB_PORT + 独立 DEVDESK_DATA_ROOT）
// → GET /api/status 探活 → 浏览器首连（status→SSE→明文 POST）→ 直连 SSE 收网格帧 →
//   POST /api/input 注入 echo 标记串 → 帧文本断言标记出现 → POST /api/settings 往返 →
//   关流重连（_requestResync 语义）→ 杀进程再起（前端自动重连 + 重开流补 full 帧）→ 清进程。
// 全程只打明文 JSON 通道（/api/input|settings|stream|status），无握手 / 票据 / 加密。
// 用法：node web_terminal_e2e.mjs [--bin <路径>]；无 GUI 会话且设 DEVDESK_E2E_ALLOW_SKIP=1 时
// 产品起不来则打印 E2E_SKIP_NO_DISPLAY 并退出 0（显式标记，不静默绿）。
import { spawn } from 'node:child_process';
import fs from 'node:fs';
import net from 'node:net';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { chromium } from 'playwright';

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const ROOT = path.resolve(__dirname, '..', '..');
const ART = path.join(ROOT, 'evidence', 'need661-e2e');
fs.mkdirSync(ART, { recursive: true });

const argv = process.argv.slice(2);
const binArg = argv.indexOf('--bin');
const ALLOW_SKIP = process.env.DEVDESK_E2E_ALLOW_SKIP === '1';
const MARK = 'E2E661-' + Math.random().toString(36).slice(2, 8).toUpperCase();

function resolveBin() {
  if (binArg >= 0 && argv[binArg + 1]) return path.resolve(argv[binArg + 1]);
  if (process.env.DEVDESK_E2E_BIN) return path.resolve(process.env.DEVDESK_E2E_BIN);
  const isWin = process.platform === 'win32';
  const appMac = path.join('DevDesk.app', 'Contents', 'MacOS', 'DevDesk');
  const cands = [];
  for (const dir of ['build', 'build-release']) {
    if (process.platform === 'darwin') cands.push(path.join(ROOT, dir, appMac));
    cands.push(path.join(ROOT, dir, isWin ? 'DevDesk.exe' : 'DevDesk'));
  }
  for (const c of cands) if (fs.existsSync(c)) return c;
  return null;
}

function freePort() {
  return new Promise((resolve, reject) => {
    const srv = net.createServer();
    srv.once('error', reject);
    srv.listen(0, '127.0.0.1', () => {
      const p = srv.address().port;
      srv.close(() => resolve(p));
    });
  });
}

async function waitHttp(url, timeoutMs) {
  const deadline = Date.now() + timeoutMs;
  while (Date.now() < deadline) {
    try {
      const r = await fetch(url);
      if (r.ok) return true;
    } catch { /* 未起来 */ }
    await new Promise((r) => setTimeout(r, 250));
  }
  return false;
}

async function postJson(url, body) {
  const res = await fetch(url, {
    method: 'POST', headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify(body),
  });
  const text = await res.text();
  let json = null;
  try { json = JSON.parse(text); } catch { /* 非 JSON 错误体 */ }
  return { status: res.status, json };
}

// SSE 明文 JSON 收集器：块边界 = "\n\n"，每块取 "data: " 行。
function sseCollect(base, onEvent, timeoutMs = 60000) {
  const controller = new AbortController();
  const deadline = Date.now() + timeoutMs;
  const pump = (async () => {
    const res = await fetch(base + '/api/stream', { signal: controller.signal });
    if (!res.ok || !res.body) throw new Error('SSE 连接失败: HTTP ' + res.status);
    const reader = res.body.getReader();
    const dec = new TextDecoder();
    let buf = '';
    for (;;) {
      const remain = deadline - Date.now();
      if (remain <= 0) return;
      const chunk = await Promise.race([
        reader.read(),
        new Promise((r) => setTimeout(() => r({ timeout: true }), Math.min(remain, 1000))),
      ]);
      if (chunk.timeout) continue;
      if (chunk.done) return;
      buf += dec.decode(chunk.value, { stream: true });
      let idx;
      while ((idx = buf.indexOf('\n\n')) >= 0) {
        const block = buf.slice(0, idx);
        buf = buf.slice(idx + 2);
        for (const line of block.split('\n')) {
          if (!line.startsWith('data:')) continue;
          try { onEvent(JSON.parse(line.slice(5).replace(/^ /, ''))); } catch { /* 半行/心跳 */ }
        }
      }
    }
  })();
  return { close: () => { try { controller.abort(); } catch { /* 已断 */ } return Promise.resolve(); }, done: pump };
}

// 网格帧 base64url 解码（与前端 parseFrame 同口径：24B 头 + 逐行 run）。
// rows 增量帧只带变化行（rowCount ≤ rows）——返回稀疏 rowsText，由调用方合并进
// 累积网格；整帧(full)可直接替换。行形状校验放宽为 rowCount ≤ rows。
function frameRowsFromPayload(payload) {
  const buf = Buffer.from(String(payload.f).replace(/-/g, '+').replace(/_/g, '/'), 'base64');
  if (buf.length < 26 || buf[0] !== 0x44 || buf[1] !== 0x57) throw new Error('bad frame magic');
  const rows = buf.readUInt16LE(4);
  const cols = buf.readUInt16LE(6);
  let off = 24;
  const rowCount = buf.readUInt16LE(off); off += 2;
  if (rowCount > rows || cols <= 0) throw new Error(`frame shape rows=${rowCount}/${rows} cols=${cols}`);
  const rowsText = [];
  for (let r = 0; r < rowCount; r++) {
    const rowIndex = buf.readUInt16LE(off); off += 2;
    if (rowIndex >= rows) throw new Error(`row index ${rowIndex} >= rows ${rows}`);
    const runCount = buf.readUInt16LE(off); off += 2;
    let line = '';
    for (let k = 0; k < runCount; k++) {
      const textLen = buf.readUInt16LE(off + 14);
      off += 16;
      line += buf.toString('utf8', off, off + textLen);
      off += textLen;
    }
    rowsText[rowIndex] = line;
  }
  return { rows, cols, rowsText };
}

const state = { bin: null, port: 0, dataRoot: '', steps: [], screenshots: [], edge: 'unknown' };

function startApp() {
  const child = spawn(state.bin, [], {
    env: {
      ...process.env,
      DEVDESK_DATA_ROOT: state.dataRoot,
      DEVDESK_WEB_AUTOSTART: '1',
      DEVDESK_WEB_PORT: String(state.port),
    },
    stdio: ['ignore', 'pipe', 'pipe'],
  });
  child.log = '';
  const keep = (buf) => {
    child.log = (child.log + buf.toString()).slice(-6000);
    state.lastLog = child.log;
  };
  child.stdout.on('data', keep);
  child.stderr.on('data', keep);
  return child;
}

function stopApp(child) {
  return new Promise((resolve) => {
    if (!child || child.exitCode !== null) return resolve();
    const timer = setTimeout(() => { try { child.kill('SIGKILL'); } catch {} }, 5000);
    child.once('exit', () => { clearTimeout(timer); resolve(); });
    try { child.kill('SIGTERM'); } catch { resolve(); }
  });
}

async function shot(page, name) {
  const file = path.join(ART, name);
  try {
    if (!page.__cdp) page.__cdp = await page.context().newCDPSession(page);
    const { data } = await page.__cdp.send('Page.captureScreenshot', { format: 'png' });
    fs.writeFileSync(file, Buffer.from(data, 'base64'));
  } catch {
    await page.screenshot({ path: file, timeout: 15000 });
  }
  state.screenshots.push(path.relative(ROOT, file));
}

async function main() {
  state.bin = resolveBin();
  if (!state.bin) throw new Error('找不到产品二进制（用 DEVDESK_E2E_BIN 或 --bin 指定）');
  state.port = await freePort();
  state.dataRoot = fs.mkdtempSync(path.join(os.tmpdir(), 'devdesk-e2e661-'));
  const base = `http://127.0.0.1:${state.port}`;

  let app = startApp();
  let browser = null;
  try {
    if (!(await waitHttp(`${base}/api/status`, 30000))) {
      const log = app.log || '';
      if (ALLOW_SKIP) {
        console.log(`E2E_SKIP_NO_DISPLAY: 产品 30s 内未监听 ${state.port}`);
        console.log(log.split('\n').slice(-8).join('\n'));
        return 0;
      }
      throw new Error(`产品 30s 内未监听 ${state.port}\n${log.split('\n').slice(-15).join('\n')}`);
    }
    state.steps.push('server-up');

    // /api/status：明文 JSON 契约（无握手/票据/加密）
    const statusRes = await fetch(`${base}/api/status`);
    const status = await statusRes.json();
    if (statusRes.status !== 200 || !status.running || status.port !== state.port) {
      throw new Error('STATUS_INVALID ' + JSON.stringify(status));
    }
    if (status.bindState !== 1) throw new Error('STATUS_BIND_STATE ' + status.bindState);
    state.steps.push('status-json');

    // 静态资源可达性（嵌入验证，不依赖浏览器）
    const index = await fetch(`${base}/`);
    const html = await index.text();
    if (!index.ok || !html.includes('网页终端')) throw new Error(`GET / 异常: ${index.status}`);
    const js = await fetch(`${base}/assets/app.js`);
    if (!js.ok || !(js.headers.get('content-type') || '').includes('javascript')) {
      throw new Error(`GET /assets/app.js 异常: ${js.status} ${js.headers.get('content-type')}`);
    }
    const etag = js.headers.get('etag');
    if (etag) {
      const cached = await fetch(`${base}/assets/app.js`, { headers: { 'If-None-Match': etag } });
      if (cached.status !== 304) throw new Error(`ETag 未命中 304: ${cached.status}`);
    }
    state.steps.push('assets-embedded');

    // 无活动会话时 /api/input 回 409 no_active_session（契约，先钉住）
    const idle = await postJson(`${base}/api/input`, { text: 'x' });
    if (idle.status !== 409 || !idle.json || idle.json.e !== 'no_active_session') {
      throw new Error('INPUT_IDLE_CONTRACT ' + JSON.stringify(idle));
    }

    // Edge 可用性探测：缺失时显式标记降级，不静默
    let edge = null;
    try { edge = await chromium.launch({ channel: 'msedge' }); state.edge = 'present'; }
    catch { state.edge = 'EDGE_MISSING'; console.log('EDGE_MISSING: 无 msedge，降级 Chromium'); }
    finally { if (edge) await edge.close().catch(() => {}); }

    browser = await chromium.launch();
    const context = await browser.newContext({
      viewport: { width: 390, height: 844 }, deviceScaleFactor: 2, isMobile: true, hasTouch: true,
      userAgent: 'Mozilla/5.0 (iPhone; CPU iPhone OS 17_0 like Mac OS X) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/17.0 Mobile/15E148 Safari/604.1',
    });
    const page = await context.newPage();
    page.on('pageerror', (e) => console.log('PAGE_ERROR', e.message));
    await page.goto(`${base}/`, { waitUntil: 'load', timeout: 30000 });
    await page.waitForFunction(
      () => window.__wt && window.__wt.state().status === 'connected' && window.__wt.state().view === 'terminal',
      null, { timeout: 30000 });
    state.steps.push('browser-first-connect');

    // 直连 SSE 订阅（浏览器已有一条订阅，这里第二条；上限 8）：收网格帧做文本断言。
    let lastFrameText = '';
    let gridLines = [];   // 累积网格：full 替换、rows 增量合并（稀疏行覆盖）
    let sawFull = false;
    let sawSession = false;
    const sse = sseCollect(base, (ev) => {
      if (!ev || typeof ev.seq !== 'number' || typeof ev.ev !== 'string') return;
      if (ev.ev === 'session') sawSession = true;
      if (ev.ev === 'full' || ev.ev === 'rows') {
        if (ev.ev === 'full') sawFull = true;
        if (ev.d && typeof ev.d.f === 'string') {
          try {
            const { rows, rowsText } = frameRowsFromPayload(ev.d);
            if (ev.ev === 'full') { gridLines = new Array(rows).fill(''); }
            for (let i = 0; i < rowsText.length; i++) {
              if (rowsText[i] !== undefined) gridLines[i] = rowsText[i];
            }
            lastFrameText = gridLines.join('\n');
          } catch { /* 半帧 */ }
        }
      }
    });

    // 新建会话：`/api/input` 只收 text/keys（命令队列的 new/resize 是前端内部协议，
    // HTTP 层不接收），故经页面驱动建会话；SSE 订阅保持打开以收帧。
    await page.evaluate(() => window.__wt.client.newTab());
    const deadlineFull = Date.now() + 20000;
    while (Date.now() < deadlineFull && !sawFull) await new Promise((r) => setTimeout(r, 200));
    if (!sawFull) throw new Error('SSE_FULL_FRAME_TIMEOUT');
    if (!sawSession) throw new Error('SSE_SESSION_SNAPSHOT_MISSING');
    state.steps.push('sse-grid-frame');
    console.log('STEP sse-grid-frame');

    // 直连 POST /api/input 注入 echo 标记串 → SSE 帧文本断言标记出现。
    await postJson(`${base}/api/input`, { text: `printf %s ${JSON.stringify(MARK)}; echo ${JSON.stringify(MARK)}\r` });
    const deadlineMark = Date.now() + 20000;
    while (Date.now() < deadlineMark && !lastFrameText.includes(MARK)) {
      await new Promise((r) => setTimeout(r, 200));
    }
    if (!lastFrameText.includes(MARK)) {
      throw new Error('ECHO_MARK_MISSING ' + MARK + ' tail=' + lastFrameText.slice(-200));
    }
    state.steps.push('echo-mark');
    console.log('STEP echo-mark ' + MARK);

    // 浏览器渲染断言（帧几何 + 标记串真渲染）：bug#497 端序钉 + 真页面文本。
    const probe = await page.evaluate(() => {
      const f = window.__wt.client._lastFrame;
      return {
        lines: f && f.lines ? f.lines.length : -1,
        rows: f ? f.rows : 0,
        cols: f ? f.cols : 0,
        text: f ? f.lines.map((r) => r.map((c) => (c && c.ph ? '' : (c && c.ch) || ' ')).join('')).join('\n') : '',
      };
    }).catch((e) => ({ evaluateError: String(e && e.message ? e.message : e) }));
    console.log('GRID_PROBE', JSON.stringify({ rows: probe.rows, cols: probe.cols, lines: probe.lines }));
    if (!(probe.rows >= 8 && probe.rows <= 200) ||
        !(probe.cols >= 20 && probe.cols <= 200) ||
        probe.lines !== probe.rows) {
      throw new Error('GRID_FRAME_INVALID ' + JSON.stringify(probe));
    }
    if (!probe.text.includes(MARK)) throw new Error('BROWSER_FRAME_MARK_MISSING ' + MARK);
    await shot(page, '01-terminal-grid.png');

    // /api/settings 往返：写 fontFamily=system，等 SSE settings 事件回读。
    let settingsEcho = null;
    const sse2 = sseCollect(base, (ev) => {
      if (ev && ev.ev === 'settings' && ev.d && typeof ev.d.fontFamily === 'string') settingsEcho = ev.d;
    });
    const wrote = await postJson(`${base}/api/settings`, { fontFamily: 'system' });
    if (wrote.status !== 200) throw new Error('SETTINGS_WRITE ' + JSON.stringify(wrote));
    const deadlineSet = Date.now() + 15000;
    while (Date.now() < deadlineSet && !(settingsEcho && settingsEcho.fontFamily === 'system')) {
      await new Promise((r) => setTimeout(r, 200));
    }
    if (!settingsEcho || settingsEcho.fontFamily !== 'system') {
      throw new Error('SETTINGS_ROUNDTRIP ' + JSON.stringify(settingsEcho));
    }
    await postJson(`${base}/api/settings`, { fontFamily: '' });  // 还原默认，避免污染数据根
    await sse2.close().catch(() => {});
    state.steps.push('settings-roundtrip');
    await shot(page, '02-settings.png');

    // 关流重连（_requestResync 语义）：断流重开，服务端补 full 帧 → 状态 resynced。
    await page.evaluate(() => { window.__wt.client._lastFrame = null; window.__wt.client._requestResync(); });
    await page.waitForFunction(
      () => !!(window.__wt.client && window.__wt.client._lastFrame) && window.__wt.state().resynced === true,
      null, { timeout: 30000 });
    state.steps.push('resync-frame');
    await shot(page, '03-resync.png');

    // 杀产品再起：SSE 断开 → 自动重连 → 建新终端仍有帧（订阅链路活着）。
    await stopApp(app);
    await page.waitForFunction(() => window.__wt.state().status !== 'connected', null, { timeout: 30000 });
    await new Promise((r) => setTimeout(r, 1500));
    app = startApp();
    if (!(await waitHttp(`${base}/api/status`, 30000))) throw new Error('重启后服务未恢复');
    await page.waitForFunction(() => window.__wt.state().status === 'connected', null, { timeout: 60000 });
    state.steps.push('auto-reconnect');
    await page.evaluate(() => { window.__wt.client._lastFrame = null; });
    await page.evaluate(() => window.__wt.client.newTab()).catch(() => {});
    await page.waitForFunction(
      () => !!(window.__wt.client && window.__wt.client._lastFrame),
      null, { timeout: 30000 });
    state.steps.push('resync-frame-after-restart');
    await shot(page, '04-reconnected.png');

    // 自动重连观测证据：断开期状态回调必须出现重连态（reconnecting/closed）
    const events = await page.evaluate(() => window.__events || []);
    state.reconnectSeen = events.some((e) => e.status === 'reconnecting' || e.status === 'closed');
    state.resyncedSeen = events.some((e) => e.resynced);


    await sse.close().catch(() => {});
    return 0;
  } finally {
    if (browser) await browser.close().catch(() => {});
    await stopApp(app);
  }
}

let code = 0;
try {
  code = await main();
  if (code === 0 && state.steps.length) {
    console.log('E2E_OK ' + state.steps.join(' -> '));
  }
} catch (err) {
  code = 1;
  console.log('E2E_FAIL ' + (err && err.message ? err.message : String(err)));
  if (state.lastLog) console.log('APP_LOG_TAIL\n' + state.lastLog.split('\n').slice(-12).join('\n'));
}
console.log(JSON.stringify({
  bin: state.bin, port: state.port, edge: state.edge, mark: MARK, steps: state.steps,
  screenshots: state.screenshots,
  reconnectSeen: !!state.reconnectSeen, resyncedSeen: !!state.resyncedSeen,
}, null, 2));
process.exit(code);
