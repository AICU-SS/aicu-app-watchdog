// tests/test_notify_sender.js — 通知投递器（transport 层）
//
// 与固件 fw/tests/test_notify_port.c 同一套口径（N1–N7 对位），刻意逐条对拍：
//   N1 校验拒发（seq=0 / level 越界 / 通道非法）——一次都不发
//   N2 首试成功
//   N3 失败→重试→成功（退避 ×2 的时序可观测）
//   N4 全败（用尽尝试，最后一次的错误如实返回）
//   N5 传输抛异常计入失败（不许吞）
//   N6 无传输 → 不发，报 NO_TRANSPORT
//   N7 **送达 ≠ 应答**：结构上没有 session 引用、结果里没有 ACK 字段
//
// N7 是本套件存在的理由：如果哪天有人给投递器接上 session，「网关回 200 就自动
// 入一条 ACK」这种偷懒就会悄悄发生，把「有人负责」变成「有个服务器回了 200」。

'use strict';

const H = require('./harness.js');
const S = require('../core/schema.js');
const N = require('../core/notify-sender.js');

// 测试里不真等 200ms：sleep 记录时长、立即返回
function mkSender(plan, policy) {
  const transport = new N.FakeTransport(plan);
  const sleeps = [];
  const sender = new N.NotifySender({
    transport,
    policy: policy || {},
    sleep: (ms) => { sleeps.push(ms); return Promise.resolve(); },
  });
  return { sender, transport, sleeps };
}

const MSG = {
  notify_seq: 7, level: 1,
  channel_mask: S.ESC.CHANNEL_APP | S.ESC.CHANNEL_SMS,
  sent_ts: 100, target_hash: 'a1'.repeat(32),
};

(async function main() {
  // ---- N1 校验拒发：不合法→一次都不发 ----
  {
    const { sender, transport } = mkSender([]);
    const bad = [
      [{ notify_seq: 0, level: 1, channel_mask: 1 }, 'NOTIFY_SEQ_REQUIRED'],
      [{ notify_seq: 7, level: 0, channel_mask: 1 }, 'LEVEL_OUT_OF_RANGE'],
      [{ notify_seq: 7, level: S.SESSION.MAX_LEVEL + 1, channel_mask: 1 }, 'LEVEL_OUT_OF_RANGE'],
      [{ notify_seq: 7, level: 1, channel_mask: 0 }, 'CHANNEL_INVALID'],
      [{ notify_seq: 7, level: 1, channel_mask: 0x08 }, 'CHANNEL_INVALID'],  // 已知位以外的位
    ];
    for (const [m, want] of bad) {
      const r = await sender.deliver(m);
      H.eq(r.delivered, false, 'N1 不合法不送达');
      H.eq(r.attempts, 0, 'N1 不合法不发一次');
      H.eq(r.lastError, want, 'N1 错误码 ' + want);
    }
    H.eq(transport.calls.length, 0, 'N1 传输层零调用');
    // 合法边界值必须放行（level=MAX / 只含 APP）
    H.eq(N.NotifySender.validate({ notify_seq: 1, level: S.SESSION.MAX_LEVEL, channel_mask: S.ESC.CHANNEL_APP }), null, 'N1 边界放行');
  }

  // ---- N2 首试成功 ----
  {
    const { sender, transport, sleeps } = mkSender([{ ok: true, status: 200 }]);
    const r = await sender.deliver(MSG);
    H.eq(r.delivered, true, 'N2 送达');
    H.eq(r.attempts, 1, 'N2 一发成功');
    H.eq(sleeps.length, 0, 'N2 成功不睡眠');
    H.eq(transport.calls.length, 1, 'N2 只发一次');
    H.eq(transport.calls[0].msg.notify_seq, 7, 'N2 投的是同一条通知');
  }

  // ---- N3 失败→重试→成功（退避时序 200 / 400） ----
  {
    const { sender, sleeps } = mkSender([{ ok: false, status: 500 }, { ok: true, status: 200 }]);
    const r = await sender.deliver(MSG);
    H.eq(r.delivered, true, 'N3 二试送达');
    H.eq(r.attempts, 2, 'N3 试了两次');
    H.eq(sleeps.length, 1, 'N3 只睡眠一次');
    H.eq(sleeps[0], N.DEFAULT_POLICY.backoffMs, 'N3 首退避 = 200ms');
    H.eq(r.events.length, 2, 'N3 两次事件留痕');
    H.eq(r.events[0].ok, false, 'N3 第一次失败留痕');
    H.eq(r.events[0].status, 500, 'N3 记录 500');
  }

  // ---- N4 全败 ----
  {
    const { sender, sleeps } = mkSender([
      { ok: false, status: 500 }, { ok: false, status: 503 }, { ok: false, status: 504 },
    ]);
    const r = await sender.deliver(MSG);
    H.eq(r.delivered, false, 'N4 全败不送达');
    H.eq(r.attempts, N.DEFAULT_POLICY.maxAttempts, 'N4 用尽 3 次');
    H.eq(sleeps.join(','), '200,400', 'N4 退避 ×2：200,400');
    H.eq(r.lastError, 504, 'N4 报最后一次错误');
    H.eq(r.events.length, 3, 'N4 三次都留痕（失败不许静默）');
    // 第 4 次不再尝试
    const before = r.attempts;
    const r2 = await sender.deliver({ notify_seq: 0, level: 1, channel_mask: 1 });
    H.eq(r2.attempts, 0, 'N4 下一次仍从 0 计数（实例不自带状态机残留）');
    H.eq(before, 3, 'N4 上一条记录不变量');
  }

  // ---- N5 传输抛异常计入失败 ----
  {
    const { sender, sleeps } = mkSender([new Error('ECONNREFUSED'), new Error('ECONNREFUSED'), new Error('ECONNREFUSED')]);
    const r = await sender.deliver(MSG);
    H.eq(r.delivered, false, 'N5 抛异常不算送达');
    H.eq(r.attempts, 3, 'N5 异常也重试（网络抖一下不该直接放弃）');
    H.eq(r.events[0].ok, false, 'N5 异常留痕');
    H.ok(/ECONNREFUSED/.test(String(r.events[0].error)), 'N5 异常信息保留');
    H.eq(sleeps.join(','), '200,400', 'N5 异常后退避同样生效');
  }

  // ---- N6 无传输 ----
  {
    const sender = new N.NotifySender({ transport: null, sleep: () => Promise.resolve() });
    const r = await sender.deliver(MSG);
    H.eq(r.delivered, false, 'N6 无传输不送达');
    H.eq(r.attempts, 0, 'N6 不发');
    H.eq(r.lastError, 'NO_TRANSPORT', 'N6 报 NO_TRANSPORT');
  }

  // ---- N7 送达 ≠ 应答（结构级） ----
  {
    const { sender } = mkSender([{ ok: true, status: 200, body: { ok: true, notify_seq: 7 } }]);
    H.eq(sender.session, undefined, 'N7 投递器不持有 session');
    H.eq(sender.ack, undefined, 'N7 投递器没有 ack 方法');
    const r = await sender.deliver(MSG);
    const keys = Object.keys(r).sort().join(',');
    H.eq(keys, 'attempts,delivered,events,lastError', 'N7 结果里没有应答态字段');
    H.ok(!('ack' in r), 'N7 结果无 ack');
    // 收件端 200 也不改变这一点：delivered 只是通道事实
    H.eq(r.events[0].ok, true, 'N7 200 = 收下');
    // 源码级：模块不引用 fsm/session（防以后有人偷偷接上）
    const src = require('fs').readFileSync(require('path').join(__dirname, '..', 'core', 'notify-sender.js'), 'utf8');
    H.ok(src.indexOf("watchdog-fsm") === -1, 'N7 notify-sender 不 require watchdog-fsm');
    H.ok(!/\.ack\s*\(/.test(src), 'N7 notify-sender 不调用 ack()');
  }

  H.done();
})();
