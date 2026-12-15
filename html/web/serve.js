// web/serve.js — 零依赖本地服务器：静态文件 + 调试 API
//
// 用法：node web/serve.js [port]        （默认 3000）
//   GET  /                 → web/index.html（调试台）
//   GET  /core/*.js        → 浏览器端同一份 core/ 模块（不打包、不转译）
//   POST /api/cmd   {line} → {ret, json}   与固件同一指令面（PING/STATUS/ACK/RECLAIM）
//   POST /api/sample {hr}  → 喂一个样本（固件里由 .ino 主循环做，不走总线）
//   POST /api/reset         → 重建会话（清链、清投递记录）
//   POST /api/degrade       → 演示用：把链置只读（注入降级）
//   GET  /api/state        → 会话统计 + 最近记录
//
//   —— 通知投递（webhook 收件端，模拟「家属网关」）——
//   POST /api/webhook      {notify_seq,level,channel_mask,target_hash,sent_ts}
//                          → 200 {ok:true, notify_seq, received_ts}（sinkMode=fail 时 500）
//   POST /api/sink-mode    {mode:'ok'|'fail'} → 切换收件端行为（演示失败路径）
//   GET  /api/deliveries   → 收件记录（最近 50 条，含每次投递的体）
//   POST /api/inbox/ack    {method} → 家属在网关端点确认 → 真 ACK 入链（不是 200 自动）
//
// ⚠️ 语义分界（别在这里偷懒）：
//   收件端回 200 只是「网关收下了」= 送达；**绝不自动 ACK**。
//   真正的应答由人在 /api/inbox/ack 点确认产生——那是责任事实，必须有人。
//
// 设计取舍：**不引入打包器**。core/ 模块写成「node 用 module.exports、浏览器
// 挂 window.Wd*」的双出口，同一份文件两边都用——调试台看到的状态机就是测试
// 里跑的那一份，不存在「打包产物与源码不一致」。

'use strict';

const http = require('http');
const fs = require('fs');
const path = require('path');

const ROOT_REPO = path.resolve(__dirname, '..');       // html/
const ROOT_WEB = __dirname;

const WdSchema = require('../core/schema.js');
const WdEscalate = require('../core/watchdog-escalate.js');
const WdFsm = require('../core/watchdog-fsm.js');
const WdMockBus = require('../core/mock-bus.js');

const PORT = parseInt(process.argv[2] || process.env.PORT || '3000', 10);

const MIME = {
  '.html': 'text/html; charset=utf-8',
  '.js': 'text/javascript; charset=utf-8',
  '.css': 'text/css; charset=utf-8',
  '.json': 'application/json; charset=utf-8',
  '.md': 'text/markdown; charset=utf-8',
  '.svg': 'image/svg+xml',
};

// ---- 服务器侧会话（每个进程一份，够调试台用）----------------------------
function newStack() {
  const chain = (function () {
    const c = require('../core/witness-chain.js');
    return c.createChain();
  })();
  const session = new WdFsm.Session({
    baseThreshold: 60,
    chain,
    targets: {
      // 演示用目标哈希（真实产品由角色名哈希而来，明文身份不入链）
      1: 'a1'.repeat(32),
      2: 'b2'.repeat(32),
    },
  });
  const bus = new WdMockBus.MockBus(session);
  return { session, bus, chain };
}

let stack = newStack();

// 收件端（家属网关）**独立于会话**：会话重置不该把网关的可用性/收件台账一起清掉。
// 这是被实测抓到过的错：把 sinkMode 塞进 newStack 后，点「重置会话」会把
// 「收件端故障」悄悄变回「可用」，失败路径就演示不出来了。
const sink = { mode: 'ok', deliveries: [] };

function send(res, code, body, type) {
  res.writeHead(code, { 'Content-Type': type || 'application/json; charset=utf-8' });
  res.end(typeof body === 'string' || Buffer.isBuffer(body) ? body : JSON.stringify(body));
}

function readJson(req) {
  return new Promise((resolve) => {
    let raw = '';
    req.on('data', (c) => { raw += c; if (raw.length > 1e6) req.destroy(); });
    req.on('end', () => {
      try { resolve(raw ? JSON.parse(raw) : {}); } catch (e) { resolve({}); }
    });
  });
}

function serveStatic(res, urlPath) {
  const rel = urlPath === '/' ? 'web/index.html' : urlPath.replace(/^\/+/, '');
  const file = path.normalize(path.join(ROOT_REPO, rel));
  if (!file.startsWith(ROOT_REPO)) { send(res, 403, 'forbidden', 'text/plain'); return; }
  fs.readFile(file, (err, data) => {
    if (err) { send(res, 404, 'not found', 'text/plain'); return; }
    send(res, 200, data, MIME[path.extname(file)] || 'application/octet-stream');
  });
}

const server = http.createServer(async (req, res) => {
  const urlPath = decodeURIComponent((req.url || '/').split('?')[0]);

  if (req.method === 'POST' && urlPath === '/api/cmd') {
    const body = await readJson(req);
    const r = stack.bus.handle(String(body.line || ''));
    send(res, 200, { ret: r.ret, json: r.json });
    return;
  }

  if (req.method === 'POST' && urlPath === '/api/sample') {
    const body = await readJson(req);
    const ts = body.ts === undefined ? (stack.bus.deviceTsMs / 1000) >>> 0 : body.ts >>> 0;
    stack.bus.tick(1000);
    const out = WdMockBus.feedSample(stack.session, Number(body.hr), {
      ts: ts || 1,
      clockTrust: body.clockTrust === undefined ? WdSchema.CLOCK.EXTRAPOLATED : body.clockTrust,
      noTraj: !!body.noTraj,
    });
    send(res, 200, { out, info: stack.session.info() });
    return;
  }

  if (req.method === 'POST' && urlPath === '/api/reset') {
    stack = newStack();
    send(res, 200, { ok: true, info: stack.session.info() });
    return;
  }

  // 演示用：把链置为只读（模拟「锚点被擦、有帧无提交点」→ 之后写入一律 DEGRADED）
  if (req.method === 'POST' && urlPath === '/api/degrade') {
    stack.chain.readOnly = true;
    send(res, 200, { ok: true, read_only: true, info: stack.session.info() });
    return;
  }

  if (req.method === 'GET' && urlPath === '/api/state') {
    send(res, 200, {
      info: stack.session.info(),
      field: stack.session.field,
      records: stack.chain.records.slice(-40),
      log: stack.bus.log.slice(-40),
    });
    return;
  }

  // ---- 通知投递：webhook 收件端（模拟家属网关）--------------------------
  if (req.method === 'POST' && urlPath === '/api/webhook') {
    const body = await readJson(req);
    const seq = Number(body.notify_seq) || 0;
    if (!seq) {
      // 没有配对键的投递无法回溯到链上哪条通知 → 直接拒
      send(res, 400, { ok: false, error: 'notify_seq_required' });
      return;
    }
    if (sink.mode === 'fail') {
      // 演示失败路径：收件端不可用（固件侧应重试、最终记 FAILED 并报警）
      sink.deliveries.push({ received_ts: Math.floor(Date.now() / 1000), body, rejected: true });
      if (sink.deliveries.length > 50) sink.deliveries.shift();
      send(res, 500, { ok: false, error: 'sink_unavailable' });
      return;
    }
    sink.deliveries.push({ received_ts: Math.floor(Date.now() / 1000), body, rejected: false });
    if (sink.deliveries.length > 50) sink.deliveries.shift();
    // 只确认「收下」，不含任何应答语义
    send(res, 200, { ok: true, notify_seq: seq, received_ts: Math.floor(Date.now() / 1000) });
    return;
  }

  if (req.method === 'POST' && urlPath === '/api/sink-mode') {
    const body = await readJson(req);
    sink.mode = body.mode === 'fail' ? 'fail' : 'ok';
    send(res, 200, { ok: true, mode: sink.mode });
    return;
  }

  if (req.method === 'GET' && urlPath === '/api/deliveries') {
    send(res, 200, { mode: sink.mode, count: sink.deliveries.length, deliveries: sink.deliveries.slice(-20) });
    return;
  }

  // 家属在网关端「点确认」→ 这才是真 ACK（有配对、有方法、有身份哈希）
  if (req.method === 'POST' && urlPath === '/api/inbox/ack') {
    const body = await readJson(req);
    const s = stack.session;
    if (!s || s.pendingSeq === 0) {
      send(res, 409, { ok: false, error: 'no_pending_notify' });
      return;
    }
    const level = s.escLevel || 1;
    const method = Number(body.method) || WdSchema.ESC.ACK_METHOD_APP;
    const r = s.ack({
      ts: (stack.bus.deviceTsMs / 1000) >>> 0,
      clockTrust: WdSchema.CLOCK.EXTRAPOLATED,
      ackBy: body.ackBy || (s.targets && s.targets[level]) || '',
      method,
    });
    if (!r.ok) {
      send(res, 400, { ok: false, error: r.err });
      return;
    }
    send(res, 200, { ok: true, seq: r.seq, head_seq: s.info().head_seq, ack: s.info().ack });
    return;
  }

  if (req.method === 'GET') { serveStatic(res, urlPath); return; }
  send(res, 405, 'method not allowed', 'text/plain');
});

if (require.main === module) {
  server.listen(PORT, '127.0.0.1', () => {
    console.log('watchdog 调试台: http://127.0.0.1:' + PORT + '/  (Ctrl-C 停止)');
  });
}

module.exports = { server, newStack };
