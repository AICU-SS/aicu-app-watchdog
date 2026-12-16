// tests/test_write_arbiter.js — 写权仲裁器（W1/W2）
//
// 与 `doc/🔵-physical/03-资源占用与共享-规约.md` §3/§4/§5 逐条对位：
//   A1–A3  初始态：无人持有时谁也写不了（"连得上"≠"有权写"）
//   A4–A6  同持有者重复申请 = 续租（幂等：不换 token、不刷事件、不涨 claims）
//   A7–A9  同级不回抢：第二个 REMOTE 被拒，且**拒的时候状态一点没动**
//   A10–A13 优先级抢占：LOCAL 抢 REMOTE；SAFETY 抢一切；旧 token 当场失效
//   A14–A16 SAFETY 持有时 REMOTE/LOCAL 全拒（不允许"降级抢占"）
//   A17–A19 过期：EXPIRE 事件只发一次（幂等），过期后 token 全废
//   A20–A22 交还：HANDBACK；用过期 token 交还 = 越权（不许替下一个人交权）
//   A23–A26 事件账：before/after/cause 三方对得上，events 与回调次数一致
//   A27–A30 参数守卫：非法 holder / 非法租约 → 一次都不放行
//
// 本套件的存在理由（A10、A18 两条）：写权失效必须是**即时**的。若旧 token 还能
// 写，一线表现是"值改了但没生效"，而链上什么都看不出来——这正是规约 §3 说的
// "阈值被悄悄改宽，该报没报"。

'use strict';

const H = require('./harness.js');
const S = require('../core/schema.js');
const W = require('../core/write-arbiter.js');

function mk(opts) {
  const seen = [];
  const a = W.createArbiter(Object.assign({ onEvent: (e) => seen.push(e) }, opts || {}));
  return { a, seen };
}

// ---- A1–A3 初始态 ----
{
  const { a } = mk();
  H.eq(a.holder, W.HOLDER.NONE, 'A1 初始无人持有');
  H.eq(W.canWrite(a, 0, 0).reason, 'NO_HOLDER', 'A2 无持有者时写门失败（token=0 也不行）');
  H.eq(W.canWrite(a, 99, 0).reason, 'NO_HOLDER', 'A3 无持有者时任何 token 都失败');
}

// ---- A4–A6 同持有者重复申请 = 续租 ----
{
  const { a, seen } = mk({ leaseMs: 10000 });
  const r1 = W.request(a, W.HOLDER.REMOTE, 1000);
  H.ok(r1.ok && r1.token > 0, 'A4 REMOTE 首次取得写权');
  const t = r1.token;
  const r2 = W.request(a, W.HOLDER.REMOTE, 5000);
  H.eq(r2.token, t, 'A5 重复申请不换 token');
  H.eq(a.claims, 1, 'A6 重复申请不算一次取得（claims 仍为 1）');
  H.eq(seen.length, 1, 'A6b 重复申请不产生新事件');
  H.eq(a.expiresAt, 15000, 'A6c 重复申请顺延租约');
}

// ---- A7–A9 同级不回抢 ----
{
  const { a, seen } = mk();
  const t1 = W.request(a, W.HOLDER.REMOTE, 0, 1).token;
  const before = JSON.stringify(W.peek(a, 100));
  const r = W.request(a, W.HOLDER.REMOTE, 100, 2);
  H.eq(r.reason, 'BUSY', 'A7 两个 REMOTE（两台手机）不许并存');
  H.eq(r.err, S.STATUS.ERR_PERMISSION, 'A8 拒绝用 PERMISSION，不用模糊码');
  H.eq(JSON.stringify(W.peek(a, 100)), before, 'A9 被拒绝时状态一点没动');
  H.eq(seen.length, 1, 'A9b 被拒绝不产生事件');
  H.eq(t1, a.token, 'A9c 被拒绝不影响原持有者 token');
  H.ok(W.request(a, W.HOLDER.REMOTE, 110, 1).renewed === true, 'A9d 同一台手机（同 client）再来 = 续租');
}

// ---- A10–A13 优先级抢占 ----
{
  const { a, seen } = mk();
  const tRemote = W.request(a, W.HOLDER.REMOTE, 0).token;
  const rLocal = W.request(a, W.HOLDER.LOCAL, 10);
  H.eq(rLocal.preempted, W.HOLDER.REMOTE, 'A10 LOCAL 抢占 REMOTE（机器本地动作优先于手机）');
  H.eq(a.holder, W.HOLDER.LOCAL, 'A10b 持有者已切换');
  H.eq(W.canWrite(a, tRemote, 11).reason, 'STALE_TOKEN', 'A11 被抢走的旧 token 立刻失效');
  H.eq(seen[1].cause, W.CAUSE.TAKEOVER, 'A12 抢占记为 TAKEOVER（不是 HANDBACK）');
  const rSafety = W.request(a, W.HOLDER.SAFETY, 20);
  H.ok(rSafety.ok && rSafety.token !== rLocal.token, 'A13 SAFETY 可抢 LOCAL，且换代');
  H.eq(W.canWrite(a, rLocal.token, 21).reason, 'STALE_TOKEN', 'A13b LOCAL 的 token 同时作废');
}

// ---- A14–A16 SAFETY 持有时全拒 ----
{
  const { a } = mk();
  const tSafety = W.request(a, W.HOLDER.SAFETY, 0).token;
  H.eq(W.request(a, W.HOLDER.REMOTE, 10).reason, 'SAFETY_HELD', 'A14 SAFETY 在写时 REMOTE 被拒');
  H.eq(W.request(a, W.HOLDER.LOCAL, 10).reason, 'SAFETY_HELD', 'A15 SAFETY 在写时 LOCAL 也被拒（无降级抢占）');
  H.ok(W.canWrite(a, tSafety, 11).ok, 'A16 SAFETY 自己照常可写');
}

// ---- A17–A19 过期 ----
{
  const { a, seen } = mk({ leaseMs: 1000 });
  const tOld = W.request(a, W.HOLDER.REMOTE, 0).token;
  H.eq(W.canWrite(a, tOld, 999).ok, true, 'A17 租约内可写');
  H.eq(W.canWrite(a, tOld, 1001).reason, 'NO_HOLDER', 'A18 过期即失效（不留缓冲）');
  H.eq(a.holder, W.HOLDER.NONE, 'A18b 过期后回到无人持有');
  const n1 = seen.length;
  W.canWrite(a, tOld, 2000);
  W.peek(a, 2000);
  H.eq(seen.length, n1, 'A19 EXPIRE 事件只发一次（幂等）');
  H.eq(seen[n1 - 1].cause, W.CAUSE.EXPIRE, 'A19b 过期记为 EXPIRE');
  const rNew = W.request(a, W.HOLDER.LOCAL, 3000);
  H.ok(rNew.ok && rNew.token !== tOld, 'A19c 过期后他人可接，代际已前进');
  H.eq(W.canWrite(a, tOld, 3001).reason, 'STALE_TOKEN', 'A19d 旧 token 在别人接手后依旧无效');
}

// ---- A20–A22 交还 ----
{
  const { a, seen } = mk({ leaseMs: 1000 });
  const t = W.request(a, W.HOLDER.LOCAL, 0).token;
  H.ok(W.release(a, t, 10).ok, 'A20 正常交还');
  H.eq(a.holder, W.HOLDER.NONE, 'A20b 交还后无人持有');
  H.eq(seen[seen.length - 1].cause, W.CAUSE.HANDBACK, 'A21 交还记为 HANDBACK');
  H.eq(W.release(a, t, 11).reason, 'NO_HOLDER', 'A22 重复交还被拒（不静默成功）');
  H.eq(W.release(a, t + 7, 12).reason, 'NO_HOLDER', 'A22b 拿错 token 交还同样被拒');
}

// 过期后再用旧 token 交还 = 替下一个人交权 → 必须拒
{
  const { a } = mk({ leaseMs: 1000 });
  const tOld = W.request(a, W.HOLDER.REMOTE, 0).token;
  W.canWrite(a, tOld, 2000); // 触发过期
  W.request(a, W.HOLDER.LOCAL, 2100);
  const r = W.release(a, tOld, 2200);
  H.eq(r.reason, 'STALE_TOKEN', 'A22c 过期/被顶替的 token 不能用来交还');
  H.eq(a.holder, W.HOLDER.LOCAL, 'A22d 现持有者没被误伤');
}

// ---- A23–A26 事件账 ----
{
  const { a, seen } = mk({ leaseMs: 1000 });
  const t1 = W.request(a, W.HOLDER.REMOTE, 0).token;
  W.request(a, W.HOLDER.SAFETY, 10);      // TAKEOVER
  W.release(a, a.token, 20);              // HANDBACK
  W.request(a, W.HOLDER.LOCAL, 30);       // TAKEOVER
  W.canWrite(a, t1, 9999);                // EXPIRE
  H.eq(a.events.length, seen.length, 'A23 events 与 onEvent 回调次数一致');
  H.eq(a.events.map((e) => e.cause), [1, 1, 2, 1, 3], 'A24 事件序列 cause 对得上（抢/抢/还/抢/过期）');
  H.eq(a.events.map((e) => [e.holder_before, e.holder_after]),
    [[0, 1], [1, 3], [3, 0], [0, 2], [2, 0]], 'A25 before/after 逐条闭合（可对账）');
  H.eq(a.events.map((e) => e.at), [0, 10, 20, 30, 9999], 'A26 事件时刻单调，无回溯');
}

// ---- A27–A30 参数守卫 ----
{
  H.eq(W.createArbiter({ leaseMs: 10 }).err, S.STATUS.ERR_INVALID_ARG, 'A27 租约过短拒建');
  H.eq(W.createArbiter({ leaseMs: 999999 }).err, S.STATUS.ERR_INVALID_ARG, 'A27b 租约过长拒建');
  const { a, seen } = mk();
  H.eq(W.request(a, 0, 0).reason, 'BAD_HOLDER', 'A28 holder=NONE 不是可申请值');
  H.eq(W.request(a, 4, 0).reason, 'BAD_HOLDER', 'A28b 越界 holder 拒');
  H.eq(seen.length, 0, 'A29 非法申请不产生事件');
  H.eq(a.holder, W.HOLDER.NONE, 'A29b 非法申请不改状态');
  H.eq(W.createArbiter().leaseMs, W.LEASE_DEFAULT_MS, 'A30 默认租约 30s（断链察觉级）');
}

H.done();