// web/serve.js — 零依赖本地服务器：静态文件 + 调试 API
//
// 用法：node web/serve.js [port]        （默认 3000）
//   GET  /                 → web/index.html（调试台）
//   GET  /core/*.js        → 浏览器端同一份 core/ 模块（不打包、不转译）
//   POST /api/cmd   {line} → {ret, json}   与固件同一指令面（PING/STATUS/ACK/RECLAIM）
//   POST /api/sample {hr}  → 喂一个样本（固件里由 .ino 主循环做，不走总线）
//   GET  /api/state        → 会话统计 + 最近记录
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

  if (req.method === 'GET' && urlPath === '/api/state') {
    send(res, 200, {
      info: stack.session.info(),
      field: stack.session.field,
      records: stack.chain.records.slice(-40),
      log: stack.bus.log.slice(-40),
    });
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
