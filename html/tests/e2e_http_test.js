// tests/e2e_http_test.js — 端到端：真 HTTP（同进程起 serve.js，node fetch 打过去）
//
// 验的是「调试台这条路真的通」：静态资源能取到、/api/cmd 走真指令面、
// /api/sample 能喂样本且状态推进、/api/state 能回读链。
//
// 用法：node tests/e2e_http_test.js

'use strict';

const H = require('./harness.js');

const { server } = require('../web/serve.js');

const PORT = 3800 + (process.pid % 100);

function url(p) { return 'http://127.0.0.1:' + PORT + p; }

async function post(p, body) {
  const res = await fetch(url(p), {
    method: 'POST',
    headers: { 'Content-Type': 'application/json' },
    body: JSON.stringify(body || {}),
  });
  return { status: res.status, json: await res.json() };
}

async function main() {
  await new Promise((resolve) => server.listen(PORT, '127.0.0.1', resolve));

  // ---- 静态资源 ----
  const index = await fetch(url('/'));
  H.eq(index.status, 200, 'GET / → 200');
  const html = await index.text();
  H.ok(html.indexOf('watchdog 调试台') >= 0, '首页含标题');
  H.ok(html.indexOf('/core/schema.js') >= 0, '首页引用了 core/schema.js（同一份模块）');
  H.ok((index.headers.get('content-type') || '').indexOf('text/html') >= 0, '首页 Content-Type 是 html');

  const css = await fetch(url('/web/style.css'));
  H.eq(css.status, 200, 'GET /web/style.css → 200');

  const coreJs = await fetch(url('/core/watchdog-fsm.js'));
  H.eq(coreJs.status, 200, 'GET /core/watchdog-fsm.js → 200（core 直接对外，无打包产物）');
  const coreText = await coreJs.text();
  H.ok(coreText.indexOf('class Session') >= 0, 'core 模块内容是源码本体');

  const missing = await fetch(url('/nope.js'));
  H.eq(missing.status, 404, '不存在的资源 → 404');

  const traversal = await fetch(url('/../package.json'));
  H.ok(traversal.status === 403 || traversal.status === 404, '目录穿越被拒（403/404）');

  // ---- /api/cmd：与固件同一指令面 ----
  const ping = await post('/api/cmd', { line: 'PING' });
  H.eq(ping.json.ret, 0, 'POST /api/cmd PING → ret=0');
  H.eq(ping.json.json.head_seq, 0, 'PING 在空链上 head_seq=0');

  const arm = await post('/api/cmd', { line: 'ARM 1' });
  H.eq(arm.json.ret, -2, 'POST /api/cmd ARM 1 → ret=-2（域内无布防语义）');
  H.eq(arm.json.json.error, 'unsupported_in_watchdog_domain', 'ARM 被明确拒绝');

  const bogus = await post('/api/cmd', { line: 'what' });
  H.eq(bogus.json.json.error, 'unknown_cmd', '未知命令 → unknown_cmd');

  // ---- /api/sample：喂样本 → 状态推进 ----
  const s1 = await post('/api/sample', { hr: 90 });
  H.eq(s1.json.out.err, 0, '样本 90 无错');
  H.eq(s1.json.out.telemetrySealed, true, '样本 90 → TELEMETRY 落链');
  H.ok(s1.json.info.head_seq >= 2, '链上至少 TELEMETRY + ALARM 两条');

  const sBad = await post('/api/sample', { hr: 300 });
  H.eq(sBad.json.out.err, 2, '越界样本 → err=2（INVALID_ARG）');

  const state = await fetch(url('/api/state'));
  const st = await state.json();
  H.eq(state.status, 200, 'GET /api/state → 200');
  H.ok(Array.isArray(st.records) && st.records.length > 0, '/api/state 回读得到记录');
  H.ok(Array.isArray(st.log) && st.log.length > 0, '/api/state 回读得到指令日志');
  H.eq(typeof st.info.sealed, 'number', '/api/state 含会话统计');

  // ---- 端到端闭环：STATUS 报的 seq 与 /api/state 一致 ----
  const status = await post('/api/cmd', { line: 'STATUS' });
  H.eq(status.json.json.head_seq, st.info.head_seq, 'STATUS.head_seq 与 /api/state 一致');

  // ---- /api/reset：重置会话 ----
  const reset = await post('/api/reset', {});
  H.eq(reset.json.ok, true, 'POST /api/reset → ok');
  H.eq(reset.json.info.head_seq, 0, '重置后 head_seq 归零');

  // ---- 方法守卫 ----
  const put = await fetch(url('/api/cmd'), { method: 'PUT' });
  H.eq(put.status, 405, 'PUT /api/cmd → 405');

  server.close();
  H.done();
  process.exit(0);
}

main().catch((e) => {
  console.log('E2E 异常: ' + (e && e.stack ? e.stack : e));
  process.exit(1);
});
