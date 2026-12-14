// ESP32 Remote WebView — HA 前端远程渲染服务（多终端独立会话版）
// 无头 Chromium 打开 Home Assistant（长期令牌注入 localStorage），CDP 截屏 JPEG 经
// WebSocket 二进制帧推给 ESP32-4848S040；面板触摸坐标回传后注入浏览器。
// 多终端：每台面板以 ?role=<终端角色> 接入，服务端为每个角色维护独立浏览器上下文
// （独立 dashboard + 独立 HA 令牌），画面只推给本角色终端、触摸只注入本角色页面。
// 操作权限由该角色 HA 令牌对应用户的 dashboard 可见性/用户组权限在 HA 侧强制。
// 运行形态：① HAOS 本地 Add-on（读 /data/options.json）② 独立 Node（环境变量）。
import fs from 'node:fs';
import path from 'node:path';
import http from 'node:http';
import { WebSocketServer, WebSocket } from 'ws';
import { chromium } from 'playwright-core';

// ---------------- 配置 ----------------
// 会话覆盖文件：/config 网页保存的 sessions 优先于 Add-on 选项/环境变量
const OVR = (fs.existsSync('/data') ? '/data/' : path.dirname(new URL(import.meta.url).pathname) + '/') + 'sessions_override.json';
function loadOverride() {
  try { const a = JSON.parse(fs.readFileSync(OVR, 'utf8')); if (Array.isArray(a)) return a.filter(s => s && typeof s.role === 'string' && s.role); } catch { }
  return null;
}
function loadOptions() {
  let o = {};
  try { o = JSON.parse(fs.readFileSync('/data/options.json', 'utf8')); } catch { /* 独立运行 */ }
  const num = (v, d) => { const n = Number(v); return Number.isFinite(n) && n > 0 ? n : d; };
  let sessions = [];
  try {
    const raw = o.sessions || process.env.SESSIONS || '[]';
    const arr = typeof raw === 'string' ? JSON.parse(raw) : raw;
    if (Array.isArray(arr)) sessions = arr.filter(s => s && typeof s.role === 'string' && s.role);
  } catch { /* 配置非法忽略 */ }
  const ov = loadOverride();
  if (ov) sessions = ov;
  return {
    haUrl: String(o.ha_url || process.env.HA_URL || 'http://192.168.1.100:8123').replace(/\/+$/, ''),
    token: String(o.ha_token || process.env.HA_TOKEN || ''),
    dashboard: String(o.dashboard || process.env.DASHBOARD || '/lovelace'),
    sessions,
    maxSessions: num(o.max_sessions || process.env.MAX_SESSIONS, 8),
    port: num(o.port || process.env.PORT, 8099),
    width: num(o.width || process.env.WIDTH, 480),
    height: num(o.height || process.env.HEIGHT, 480),
    fps: num(o.max_fps || process.env.MAX_FPS, 10),
    quality: num(o.jpeg_quality || process.env.JPEG_QUALITY, 70),
  };
}
const OPT = loadOptions();
if (!OPT.token) { console.error('[CFG] 缺少 ha_token（Add-on 选项或 HA_TOKEN 环境变量）'); process.exit(1); }
const log = (...a) => console.log(new Date().toISOString().slice(11, 19), ...a);

// ---------------- Chromium 定位 ----------------
function findChrome() {
  if (process.env.CHROME_PATH && fs.existsSync(process.env.CHROME_PATH)) return process.env.CHROME_PATH;
  try {
    for (const d of fs.readdirSync('/ms-playwright')) {
      if (!d.startsWith('chromium-')) continue;
      for (const rel of ['chrome-linux/chrome', 'chrome-linux/headless_shell']) {
        const p = path.join('/ms-playwright', d, rel);
        if (fs.existsSync(p)) return p;
      }
    }
  } catch { /* 非镜像环境 */ }
  const cacheRoots = [
    process.env.PLAYWRIGHT_BROWSERS_PATH,
    process.env.LOCALAPPDATA && path.join(process.env.LOCALAPPDATA, 'ms-playwright'),
    process.env.HOME && path.join(process.env.HOME, '.cache/ms-playwright'),
  ].filter(Boolean);
  for (const root of cacheRoots) {
    try {
      for (const d of fs.readdirSync(root)) {
        if (!d.startsWith('chromium-')) continue;
        for (const rel of ['chrome-win/chrome.exe', 'chrome-linux/chrome']) {
          const p = path.join(root, d, rel);
          if (fs.existsSync(p)) return p;
        }
      }
    } catch { /* ignore */ }
  }
  for (const p of [
    'C:\\Program Files (x86)\\Microsoft\\Edge\\Application\\msedge.exe',
    'C:\\Program Files\\Microsoft\\Edge\\Application\\msedge.exe',
    'C:\\Program Files\\Google\\Chrome\\Application\\chrome.exe',
    'C:\\Program Files (x86)\\Google\\Chrome\\Application\\chrome.exe',
  ]) if (fs.existsSync(p)) return p;
  return undefined;
}

// ---------------- 会话管理（每角色一个独立浏览器进程） ----------------
// 注意：同一浏览器内多页时后台页合成被节流（screencast 不产帧），故每会话独立 launch。
const sessions = new Map();   // role -> session

function sessionCfg(role) {
  const hit = OPT.sessions.find(s => s.role === role);
  if (hit) return { role, dashboard: String(hit.dashboard || OPT.dashboard), token: String(hit.token || OPT.token) };
  return { role: '', dashboard: OPT.dashboard, token: OPT.token };   // 未配置角色 → 默认会话
}
function getSession(role) {
  const cfg = sessionCfg(role);
  let s = sessions.get(cfg.role);
  if (!s) {
    if (sessions.size >= OPT.maxSessions) { s = sessions.get(''); if (!s) return null; }
    else {
      s = { role: cfg.role, dashboard: cfg.dashboard, token: cfg.token,
            browser: null, context: null, page: null, cdp: null, ready: false, status: 'starting',
            lastFrame: null, lastSentAt: 0, clients: new Set(), restarting: false, restartTimer: null };
      sessions.set(cfg.role, s);
      startSession(s);
    }
  }
  return s;
}
function broadcast(s, buf) {
  for (const ws of s.clients) {
    if (ws.readyState !== 1) continue;
    if (ws.bufferedAmount > 400 * 1024) continue;
    ws.send(buf, { binary: true });
  }
}
function broadcastJson(s, obj) {
  const j = JSON.stringify(obj);
  for (const ws of s.clients) if (ws.readyState === 1) ws.send(j);
}
function scheduleRestart(s, ms) {
  if (s.restartTimer) return;
  s.restartTimer = setTimeout(() => { s.restartTimer = null; startSession(s); }, ms);
}

async function ensureBrowser(s) {
  if (s.browser) return s.browser;
  const exe = findChrome();
  log('[CHROME]', s.role || 'default', '启动', exe || '(playwright 默认)');
  const b = await chromium.launch({
    executablePath: exe, headless: true,
    args: ['--no-sandbox', '--disable-dev-shm-usage', '--disable-gpu',
           '--hide-scrollbars', '--mute-audio', '--no-first-run',
           '--disable-features=Translate', '--force-device-scale-factor=1'],
  });
  b.on('disconnected', () => { s.browser = null; s.ready = false; s.context = null; s.page = null; s.cdp = null; });
  s.browser = b;
  return b;
}

async function startSession(s) {
  if (s.restarting) return;
  s.restarting = true; s.ready = false;
  try {
    await stopSession(s);
    const b = await ensureBrowser(s);
    const context = await b.newContext({
      viewport: { width: OPT.width, height: OPT.height },
      deviceScaleFactor: 1, isMobile: true, hasTouch: true,
      locale: 'zh-CN', timezoneId: 'Asia/Shanghai',
    });
    await context.addInitScript(([url, tok]) => {
      try {
        localStorage.setItem('hassTokens', JSON.stringify({
          hassUrl: url, clientId: null, access_token: tok, token_type: 'Bearer',
          expires_in: 1800, refresh_token: '',
          expires: Date.now() + 10 * 365 * 24 * 3600 * 1000,
        }));
      } catch { /* ignore */ }
    }, [OPT.haUrl, s.token]);
    const page = await context.newPage();
    page.on('crash', () => { log('[CHROME]', s.role || 'default', '页面崩溃，重启'); s.status = 'page-crash'; scheduleRestart(s, 2000); });
    const cdp = await context.newCDPSession(page);
    await cdp.send('Page.enable');
    await cdp.send('Emulation.setDeviceMetricsOverride', {
      width: OPT.width, height: OPT.height, deviceScaleFactor: 1, mobile: true,
      screenWidth: OPT.width, screenHeight: OPT.height,
    });
    await cdp.send('Emulation.setTouchEmulationEnabled', { enabled: true, maxTouchPoints: 1 });
    s.context = context; s.page = page; s.cdp = cdp;
    const url = OPT.haUrl + s.dashboard;
    log('[HA]', s.role || 'default', '打开', url);
    s.status = 'loading';
    await page.goto(url, { waitUntil: 'domcontentloaded', timeout: 60000 });
    try {
      await page.waitForSelector('home-assistant-main', { timeout: 90000 });
      s.ready = true; s.status = 'ok';
      log('[HA]', s.role || 'default', '前端就绪');
    } catch {
      s.status = 'auth-or-load-failed';
      log('[HA]', s.role || 'default', '未进入主界面（令牌无效或加载失败），60s 后重试');
      scheduleRestart(s, 60000);
    }
    await cdp.send('Page.startScreencast', {
      format: 'jpeg', quality: OPT.quality,
      maxWidth: OPT.width, maxHeight: OPT.height, everyNthFrame: 1,
    });
    cdp.on('Page.screencastFrame', async (ev) => {
      try { await cdp.send('Page.screencastFrameAck', { sessionId: ev.sessionId }); } catch { return; }
      const now = Date.now();
      if (now - s.lastSentAt < 1000 / OPT.fps) return;
      s.lastSentAt = now;
      s.lastFrame = Buffer.from(ev.data, 'base64');
      broadcast(s, s.lastFrame);
    });
    // 静止页面 screencast 不产首帧：主动截一帧兜底，保证新终端立即有画面
    try {
      const shot = await cdp.send('Page.captureScreenshot', { format: 'jpeg', quality: OPT.quality });
      s.lastFrame = Buffer.from(shot.data, 'base64');
      broadcast(s, s.lastFrame);
    } catch { /* ignore */ }
    broadcastJson(s, { type: 'hb', ready: s.ready, status: s.status });
  } catch (e) {
    s.status = 'browser-error';
    log('[CHROME]', s.role || 'default', '启动失败:', e.message);
    scheduleRestart(s, 15000);
  } finally { s.restarting = false; }
}
async function stopSession(s) {
  try { if (s.context) await s.context.close(); } catch { /* ignore */ }
  try { if (s.browser) await s.browser.close(); } catch { /* ignore */ }
  s.browser = null; s.context = null; s.page = null; s.cdp = null; s.ready = false;
}

// ---------------- 触摸注入（每会话串行，避免 CDP 乱序） ----------------
function enqueueTouch(s, fn) {
  s.touchChain = (s.touchChain || Promise.resolve()).then(fn).catch(e => log('[TOUCH]', s.role || 'default', '注入失败:', e.message));
}
function handleTouch(s, m) {
  if (!s.cdp || !s.ready) { log('[TOUCH]', s.role || 'default', '忽略（未就绪）', m.t); return; }
  const x = Math.max(0, Math.min(OPT.width - 1, Number(m.x) || 0));
  const y = Math.max(0, Math.min(OPT.height - 1, Number(m.y) || 0));
  const a = m.t;
  enqueueTouch(s, async () => {
    if (a === 'd' || a === 'm') {
      await s.cdp.send('Input.dispatchTouchEvent', {
        type: a === 'd' ? 'touchStart' : 'touchMove', touchPoints: [{ x, y, id: 1 }],
      });
    } else if (a === 'u') {
      await s.cdp.send('Input.dispatchTouchEvent', { type: 'touchEnd', touchPoints: [] });
    } else if (a === 'back') {
      await s.page.goBack().catch(() => {});
    } else if (a === 'reload') {
      await s.page.reload({ waitUntil: 'domcontentloaded' }).catch(() => {});
    }
  });
}

// ---------------- HTTP / WebSocket ----------------
function roleOf(req) {
  try { return decodeURIComponent(new URL(req.url, 'http://x').searchParams.get('role') || ''); }
  catch { return ''; }
}
// ---------------- 会话 UI 配置 ----------------
async function haDashboards() {
  const out = [{ url_path: '/lovelace', title: '默认仪表盘' }];
  try {
    const wsUrl = OPT.haUrl.replace(/^http/, 'ws') + '/api/websocket';
    const got = await new Promise((resolve) => {
      const w = new WebSocket(wsUrl);
      const res = { dash: null, views: null };
      let id = 0; const pend = new Map();
      const send = (obj) => new Promise(r => { const mid = ++id; pend.set(mid, r); w.send(JSON.stringify({ id: mid, ...obj })); });
      const done = () => { try { w.close(); } catch { } resolve(res); };
      const tmo = setTimeout(done, 6000);
      w.onmessage = async (ev) => {
        const m = JSON.parse(ev.data);
        if (m.type === 'auth_required') { w.send(JSON.stringify({ type: 'auth', access_token: OPT.token })); return; }
        if (m.type === 'auth_ok') {
          send({ type: 'lovelace/dashboards/list' }).then(r => { res.dash = r.result; });
          send({ type: 'lovelace/config' }).then(r => { res.views = r.result; setTimeout(done, 300); });
          return;
        }
        if (m.id && pend.has(m.id)) { const r = pend.get(m.id); pend.delete(m.id); r(m); }
        if (m.type === 'auth_invalid') { clearTimeout(tmo); done(); }
      };
      w.onerror = () => { clearTimeout(tmo); done(); };
    });
    for (const d of (got.dash || [])) if (d && d.url_path) out.push({ url_path: '/' + String(d.url_path).replace(/^\/+/, ''), title: d.title || d.url_path });
    for (const v of ((got.views && got.views.views) || [])) if (v && v.path) out.push({ url_path: '/lovelace/' + v.path, title: (v.title || v.path) + '（视图）' });
  } catch { }
  return out;
}
async function applySessions(arr) {
  OPT.sessions = arr;
  for (const s of [...sessions.values()]) await stopSession(s);
  sessions.clear();
  log('[CFG] 会话已应用：', arr.map(x => x.role).join(',') || '(仅默认)');
}
function configPage() {
  return `<!doctype html><html><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>ESP32 Remote WebView 会话配置</title><style>
body{font-family:system-ui,'Microsoft YaHei',sans-serif;background:#0d1420;color:#dfe8f5;margin:0;padding:18px}
h1{font-size:19px;color:#4fc3f7}table{border-collapse:collapse;width:100%;max-width:900px}
td,th{padding:6px;border-bottom:1px solid #22304a;font-size:14px;text-align:left}
input,select{background:#12203a;color:#dfe8f5;border:1px solid #2c3e5c;border-radius:6px;padding:6px;width:100%;box-sizing:border-box}
button{background:#1e88e5;color:#fff;border:0;border-radius:6px;padding:8px 14px;margin:6px 6px 0 0;cursor:pointer}
small{color:#8fa3bf}code{background:#12203a;padding:1px 5px;border-radius:4px}</style></head><body>
<h1>远程终端会话配置（role → dashboard / 令牌）</h1>
<p><small>每行一个终端角色：dashboard 下拉来自 HA 已有仪表盘；令牌填该角色对应用户的长期令牌（决定可见/可操作范围）。保存后立即生效（重建各角色浏览器）。</small></p>
<table id="t"><tr><th>终端角色</th><th>dashboard</th><th>HA 长期令牌</th><th></th></tr></table>
<button onclick="addRow()">＋ 添加角色</button><button onclick="save()">保存并应用</button><span id="m"></span>
<p><small>示例：1号面板角色 <code>light</code>→灯 dashboard；2号 <code>plug</code>→插座 dashboard；3号 <code>all</code>→全局 dashboard（管理员令牌）。面板侧「终端角色」下拉选同名角色。</small></p>
<script>
var DS=[];
function row(s){var tr=document.createElement('tr');
tr.innerHTML='<td><input class="r" value="'+(s.role||'')+'" placeholder="light"></td>'+
'<td><select class="d"></select></td>'+
'<td><input class="k" type="password" value="'+(s.token||'')+'" placeholder="留空=用全局令牌"></td>'+
'<td><button onclick="this.closest(\\'tr\\').remove()">删</button></td>';
document.getElementById('t').appendChild(tr);fillSel(tr.querySelector('.d'),s.dashboard);}
function fillSel(sel,cur){sel.innerHTML='';DS.forEach(function(d){var o=document.createElement('option');o.value=d.url_path;o.textContent=d.title+' ('+d.url_path+')';sel.appendChild(o);});
if(cur&&!DS.some(function(d){return d.url_path===cur;})){var o=document.createElement('option');o.value=cur;o.textContent=cur;sel.appendChild(o);}sel.value=cur||'/lovelace';}
function addRow(){row({});}
function collect(){var a=[];document.querySelectorAll('#t tr').forEach(function(tr,i){if(i===0)return;var r=tr.querySelector('.r').value.trim();if(!r)return;
a.push({role:r,dashboard:tr.querySelector('.d').value,token:tr.querySelector('.k').value.trim()});});return a;}
function save(){fetch('/config',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({sessions:collect()})})
.then(r=>r.json()).then(j=>{document.getElementById('m').textContent=j.ok?'已保存并应用':'失败';}).catch(e=>{document.getElementById('m').textContent='失败';});}
fetch('/ha_dashboards').then(r=>r.json()).then(a=>{DS=a;return fetch('/config_data');}).then(r=>r.json()).then(j=>{
(j.sessions||[]).forEach(row);if(!(j.sessions||[]).length)addRow();});
</script></body></html>`;
}
const httpSrv = http.createServer((req, res) => {
  const u = new URL(req.url, 'http://x');
  if (u.pathname === '/roles') {
    res.writeHead(200, { 'Content-Type': 'application/json' });
    res.end(JSON.stringify({ roles: OPT.sessions.map(s => s.role) }));
  } else if (u.pathname === '/ha_dashboards') {
    haDashboards().then(a => { res.writeHead(200, { 'Content-Type': 'application/json' }); res.end(JSON.stringify(a)); });
  } else if (u.pathname === '/config_data') {
    res.writeHead(200, { 'Content-Type': 'application/json' });
    res.end(JSON.stringify({ sessions: OPT.sessions }));
  } else if (u.pathname === '/config' && req.method === 'POST') {
    let b = ''; req.on('data', c => b += c); req.on('end', async () => {
      try {
        const j = JSON.parse(b); const arr = (j.sessions || []).filter(s => s && s.role);
        fs.writeFileSync(OVR, JSON.stringify(arr, null, 2));
        await applySessions(arr);
        res.writeHead(200, { 'Content-Type': 'application/json' }); res.end('{"ok":true}');
      } catch (e) { res.writeHead(400, { 'Content-Type': 'application/json' }); res.end('{"ok":false}'); }
    });
  } else if (u.pathname === '/config') {
    res.writeHead(200, { 'Content-Type': 'text/html; charset=utf-8' }); res.end(configPage());
  } else if (u.pathname === '/health') {
    const list = [...sessions.values()].map(s => ({ role: s.role || '(default)', ready: s.ready, status: s.status, clients: s.clients.size, dashboard: s.dashboard }));
    res.writeHead(200, { 'Content-Type': 'application/json' });
    res.end(JSON.stringify({ ok: list.some(x => x.ready), sessions: list, size: [OPT.width, OPT.height] }));
  } else if (u.pathname === '/frame') {
    const s = sessions.get(sessionCfg(roleOf(req)).role);
    if (s && s.lastFrame) { res.writeHead(200, { 'Content-Type': 'image/jpeg' }); res.end(s.lastFrame); }
    else { res.writeHead(404); res.end('no frame'); }
  } else {
    res.writeHead(200, { 'Content-Type': 'text/plain; charset=utf-8' });
    res.end('ESP32 Remote WebView (multi-session)\n/health 状态\n/frame?role= 当前画面\nWS /?role= 推流与触摸\n');
  }
});
const wss = new WebSocketServer({ server: httpSrv, maxPayload: 64 * 1024 });
wss.on('connection', async (ws, req) => {
  const role = roleOf(req);
  const s = getSession(role);
  if (!s) { ws.close(); return; }
  log('[WS] 面板接入', req.socket.remoteAddress, 'role=', s.role || '(default)');
  s.clients.add(ws); ws.sess = s; ws.isAlive = true;
  ws.on('pong', () => { ws.isAlive = true; });
  ws.send(JSON.stringify({ type: 'hello', w: OPT.width, h: OPT.height, ready: s.ready, role: s.role }));
  if (s.lastFrame) ws.send(s.lastFrame, { binary: true });
  else if (s.cdp && s.ready) {
    try {
      const shot = await s.cdp.send('Page.captureScreenshot', { format: 'jpeg', quality: OPT.quality });
      s.lastFrame = Buffer.from(shot.data, 'base64');
      ws.send(s.lastFrame, { binary: true });
    } catch { /* ignore */ }
  }
  ws.on('message', (data, isBinary) => {
    if (isBinary) return;
    let m; try { m = JSON.parse(data.toString()); } catch { return; }
    if (m && typeof m.t === 'string') handleTouch(ws.sess, m);
  });
  const bye = () => { if (ws.sess) ws.sess.clients.delete(ws); log('[WS] 面板断开 role=', s.role || '(default)'); };
  ws.on('close', bye); ws.on('error', bye);
});

setInterval(() => {
  for (const s of sessions.values()) {
    broadcastJson(s, { type: 'hb', ready: s.ready, status: s.status });
    for (const ws of s.clients) {
      if (!ws.isAlive) { ws.terminate(); s.clients.delete(ws); continue; }
      ws.isAlive = false;
      try { ws.ping(); } catch { /* ignore */ }
    }
  }
}, 10000);

// 健康巡检：页面假死/被登出 → 重启该会话
setInterval(async () => {
  for (const s of sessions.values()) {
    if (s.restarting || !s.page || !s.ready) continue;
    try {
      await Promise.race([
        s.page.evaluate('1'),
        new Promise((_, rej) => setTimeout(() => rej(new Error('eval-timeout')), 15000)),
      ]);
    } catch {
      log('[HA]', s.role || 'default', '页面无响应，重启会话');
      s.status = 'watchdog-restart';
      scheduleRestart(s, 1000);
    }
  }
}, 60000);
// 例行重启防内存泄漏/输入管道退化（曾出现长运行后触摸失效）：6h 全量重启
setInterval(() => {
  log('[MAINT] 例行重启全部会话');
  for (const s of sessions.values()) scheduleRestart(s, 1000);
}, 6 * 3600 * 1000);

httpSrv.listen(OPT.port, () => {
  log(`[WS] 监听 :${OPT.port}，画面 ${OPT.width}x${OPT.height} q${OPT.quality} ≤${OPT.fps}fps，配置角色 ${OPT.sessions.map(s => s.role).join(',') || '(仅默认)'}`);
  getSession('');   // 预启默认会话
});
process.on('SIGTERM', async () => { for (const s of sessions.values()) await stopSession(s); process.exit(0); });
process.on('SIGINT', async () => { for (const s of sessions.values()) await stopSession(s); process.exit(0); });