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

  // ================= 通知真实送达：三段闭环 =================
  // ① 喂一段「静息 → 抬升 → 回落」的波形（与调试台按钮同一份脚本），走到出 NOTIFY
  await post('/api/reset', {});
  const RAMP = [62, 62, 63, 64, 66, 70, 78, 88, 96, 99, 99, 98, 92, 84, 76, 70, 66, 63, 62, 61];
  let notifyState = null;
  let notifyLevel = 0;
  for (const hr of RAMP) {
    const s = await post('/api/sample', { hr });
    if (s.json.info.pending_notify_seq) {
      // 一出现就停：后面再喂只会多封 TELEMETRY，head_seq 会漂，断言就不可复现了
      notifyState = s.json.info;
      notifyLevel = s.json.out.notifyLevel;
      break;
    }
  }
  H.ok(!!notifyState, 'E1 波形走到出 NOTIFY（pending_notify_seq 非 0）');
  const nSeq = notifyState ? notifyState.pending_notify_seq : 0;
  H.ok(nSeq > 0, 'E1 待应答通知有链上 seq：' + nSeq);
  H.ok(notifyLevel >= 1, 'E1 通知带等级：L' + notifyLevel);
  const headBefore = notifyState.head_seq;

  // ② 投递 → 收件端收下（200）；关键是**投递不写链**
  const wh = await post('/api/webhook', {
    notify_seq: nSeq, level: notifyLevel, channel_mask: 3,
    sent_ts: 111, target_hash: 'a1'.repeat(32),
  });
  H.eq(wh.status, 200, 'E2 POST /api/webhook → 200（收下）');
  H.eq(wh.json.ok, true, 'E2 回执 ok');
  H.eq(wh.json.notify_seq, nSeq, 'E2 回执带回 notify_seq');
  const stAfterWh = await (await fetch(url('/api/state'))).json();
  H.eq(stAfterWh.info.head_seq, headBefore, 'E2 **投递不入链**（head_seq 不变）');
  H.eq(stAfterWh.info.pending_notify_seq, nSeq, 'E2 送达后仍在等应答（200 ≠ ACK）');
  H.eq(stAfterWh.info.ack, 0, 'E2 收件端 200 没有产生 ACK');

  const dl = await (await fetch(url('/api/deliveries'))).json();
  H.eq(dl.count, 1, 'E3 /api/deliveries 记到 1 条投递');
  H.eq(dl.deliveries[0].body.notify_seq, nSeq, 'E3 投递记录带配对键');
  H.eq(dl.mode, 'ok', 'E3 收件端当前可用');

  // ③ 收件端故障 → 500（失败必须走到调用方，不许静默）
  await post('/api/sink-mode', { mode: 'fail' });
  const bad = await post('/api/webhook', { notify_seq: nSeq, level: 1, channel_mask: 3 });
  H.eq(bad.status, 500, 'E4 收件端故障 → 500');
  H.eq(bad.json.ok, false, 'E4 明确失败');
  const dl2 = await (await fetch(url('/api/deliveries'))).json();
  H.eq(dl2.count, 2, 'E4 失败投递也留痕');
  H.eq(dl2.deliveries[1].rejected, true, 'E4 失败记录标记 rejected');
  await post('/api/sink-mode', { mode: 'ok' });

  // ④ 家属在网关端点确认 → 真 ACK 入链（配对上 nSeq）
  const ack = await post('/api/inbox/ack', { method: 1 });
  H.eq(ack.json.ok, true, 'E5 家属确认成功');
  H.eq(ack.json.seq, headBefore + 1, 'E5 ACK 紧接在 NOTIFY 之后入链');
  H.eq(ack.json.head_seq, headBefore + 1, 'E5 head_seq 前进 1');
  H.eq(ack.json.ack, 1, 'E5 ack 计数 1');
  const stAck = await (await fetch(url('/api/state'))).json();
  H.eq(stAck.info.pending_notify_seq, 0, 'E5 应答后 pending 归零');

  // ⑤ 没了待应答，再点确认必须被拒（不许凭空造 ACK）
  const ack2 = await post('/api/inbox/ack', { method: 1 });
  H.eq(ack2.status, 409, 'E6 无待应答再确认 → 409');
  H.eq(ack2.json.error, 'no_pending_notify', 'E6 错误码 no_pending_notify');

  // ⑥ 降级注入：链置只读后写入被拒（调试台按钮真的改的是同一份链）
  await post('/api/degrade', {});
  const stRo = await (await fetch(url('/api/state'))).json();
  H.eq(stRo.info.read_only, true, 'E7 注入降级后 read_only=true');
  H.eq((await post('/api/sample', { hr: 70 })).json.out.err, 9, 'E7 降级后样本写入被拒（err=9 ERR_DEGRADED）');

  // ⑦ 收件端是网关属性，不随会话重置而回滚（实测踩过：重置后故障被悄悄改回可用）
  await post('/api/sink-mode', { mode: 'fail' });
  await post('/api/reset', {});
  H.eq((await (await fetch(url('/api/deliveries'))).json()).mode, 'fail', 'E8 重置会话后收件端仍是故障');
  await post('/api/sink-mode', { mode: 'ok' });
  await post('/api/reset', {});

  server.close();
  H.done();
  process.exit(0);
}

main().catch((e) => {
  console.log('E2E 异常: ' + (e && e.stack ? e.stack : e));
  process.exit(1);
});
