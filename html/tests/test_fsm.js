// tests/test_fsm.js — 见证会话状态机（对齐 wd_session.c 的发射政策）
//
// 与 C 侧 test_s1_session.c（841 断言）同重心，但没有真介质与线格式：
// 前端只锁「什么时候发哪一类记录」。四组：
//   F1 判决核接线 + TELEMETRY 节律
//   F2 ALARM 沿迹去重（跃迁才发）
//   F3 升级阶梯推进（超时是计时门、不抢跑、不降级已发通知）
//   F4 应答配对 + 拒载面 + 降级只读

'use strict';

const H = require('./harness.js');
const S = require('../core/schema.js');
const C = require('../core/witness-chain.js');
const F = require('../core/watchdog-fsm.js');

const ST = S.STATUS;

// 便于观察的判据表：below_frames 门限置 0（F1–F4 只驱动「判决等级」这一维，
// below_frames 的抑制/解除由判决核负责；F5 另用真实默认表做可达性回归）
const T = [
  { level: 1, minAlarm: 1, belowFrames: 0, channelMask: S.ESC.CHANNEL_APP | S.ESC.CHANNEL_SMS, ackTimeoutS: 120 },
  { level: 2, minAlarm: 2, belowFrames: 0, channelMask: S.ESC.CHANNEL_APP | S.ESC.CHANNEL_SMS | S.ESC.CHANNEL_CALL, ackTimeoutS: 60 },
];

function mk(opts) {
  const o = opts || {};
  return new F.Session({
    baseThreshold: o.base || 60,
    chain: o.chain,
    escTable: o.table === undefined ? T : o.table,
    targets: o.targets === undefined
      ? { 1: 'a1'.repeat(32), 2: 'b2'.repeat(32) }
      : o.targets,
  });
}

const types = (s) => s.chain.records.map((r) => {
  if (r.type === S.RECORD.TYPE_NOTIFY) return (r.flags & S.ESC.NOTIFY_FLAG_ACK) ? 'ACK' : 'NOTIFY';
  return S.REC_TYPE_TEXT[r.type];
});

// =========================================================================
// F1 判决核接线 + TELEMETRY 节律
// =========================================================================
{
  const s = mk();
  const out1 = s.update({ hr: 62, ts: 1, clockTrust: S.CLOCK.EXTRAPOLATED, traj: [{ ts: 1, hr: 62 }] });
  H.eq(out1.err, ST.OK, 'F1 首个样本无错');
  H.eq(out1.telemetrySealed, true, 'F1 带轨迹点 → TELEMETRY 落链');
  H.eq(s.chain.seq, 2, 'F1 seq 前进到 2（TELEMETRY + ALARM 基线）');
  H.eq(s.chain.records[0].type, S.RECORD.TYPE_TELEMETRY, 'F1 第 1 条是 TELEMETRY');
  H.eq(s.chain.records[1].type, S.RECORD.TYPE_ALARM, 'F1 第 2 条是 ALARM');
  H.eq(out1.alarmSealed, true, 'F1 首条等级基线 → ALARM 也落链（首条基线必须记）');
  H.eq(s.chain.records[1].snap.alarm_level, S.PHYSIC.LEVEL_NORMAL, 'F1 基线等级 = NORMAL');
  // 不带轨迹点 → 不发 TELEMETRY（语义同 wd_session_update：traj 非空才进那一段）
  const s2 = mk();
  const out2 = s2.update({ hr: 62, ts: 1, clockTrust: S.CLOCK.EXTRAPOLATED, traj: null });
  H.eq(out2.telemetrySealed, false, 'F1 无轨迹点 → 不发 TELEMETRY');
  H.eq(s2.chain.records.length, 1, 'F1 只留下 ALARM 基线一条');

  // 越界样本：场状态不变、不落链
  const s3 = mk();
  const before = JSON.stringify(s3.field);
  const out3 = s3.update({ hr: 300, ts: 1, clockTrust: S.CLOCK.EXTRAPOLATED, traj: [{ ts: 1, hr: 300 }] });
  H.eq(out3.err, ST.ERR_INVALID_ARG, 'F1 hr=300 越界 → INVALID_ARG');
  H.eq(s3.chain.records.length, 0, 'F1 越界样本不落链');
  H.eq(JSON.stringify(s3.field), before, 'F1 越界样本不改判决场');

  // clock_trust 三态之外 → 拒
  const out4 = s3.update({ hr: 62, ts: 1, clockTrust: 3, traj: null });
  H.eq(out4.err, ST.ERR_INVALID_ARG, 'F1 clockTrust=3 → INVALID_ARG');

  // 快照定点化：integral_x100 是 ×100 整数（线格式不出现 float）
  const s5 = mk();
  s5.update({ hr: 90, ts: 1, clockTrust: S.CLOCK.EXTRAPOLATED, traj: [{ ts: 1, hr: 90 }] });
  s5.update({ hr: 100, ts: 2, clockTrust: S.CLOCK.EXTRAPOLATED, traj: [{ ts: 2, hr: 100 }] });
  const last = s5.chain.records[s5.chain.records.length - 1];
  H.eq(Number.isInteger(last.snap.integral_x100), true, 'F1 integral_x100 是整数');
  H.eq(last.snap.integral_x100, 5000, 'F1 积分 50 → 5000（×100 钳到上限）');
  H.eq(last.attrib.result, S.PHYSIC.LEVEL_DANGER, 'F1 attrib_result 与判决等级同域');
}

// =========================================================================
// F2 ALARM 沿迹去重（链上沿迹 = 跃迁序列，不是采样序列）
// =========================================================================
{
  const s = mk({ table: null }); // 用默认表：本组只看沿迹（默认表门限高，不会发通知）
  const lv = [];
  for (let i = 0; i < 12; i++) {
    // 0,0,0,1,1,2,2,2... 的等级序列由判决核真算出来
    const hr = [62, 62, 63, 66, 72, 80, 88, 96, 100, 100, 100, 101][i];
    const o = s.update({ hr, ts: i + 1, clockTrust: S.CLOCK.EXTRAPOLATED, traj: null });
    lv.push(s.field.alarm_level);
    H.eq(o.err, ST.OK, 'F2 第 ' + (i + 1) + ' 帧无错');
  }
  const alarmRecords = s.chain.records.filter((r) => r.type === S.RECORD.TYPE_ALARM);
  const edges = lv.filter((v, i) => i === 0 || v !== lv[i - 1]);
  H.eq(alarmRecords.length, edges.length, 'F2 ALARM 条数 == 等级跃迁次数（去重成立）');
  H.ok(alarmRecords.length < lv.length, 'F2 ALARM 明显少于样本数（没有逐样本刷屏）');
  for (let i = 0; i < alarmRecords.length; i++) {
    H.eq(alarmRecords[i].snap.alarm_level, edges[i], 'F2 第 ' + i + ' 条 ALARM 记的是跃迁后的等级');
  }
}

// =========================================================================
// F3 升级阶梯推进
// =========================================================================
{
  const s = mk();
  // 手算：base θ=60，第 1 帧 hr=90 → 积分 24 → WARN（>10, ≤25）
  //       L1 判据（minAlarm=1, below=0）当场满足 → 同一帧内 TELEMETRY/ALARM 之后发 NOTIFY
  const o1 = s.update({ hr: 90, ts: 1, clockTrust: S.CLOCK.EXTRAPOLATED, traj: null });
  H.near(s.field.integral, 24, 1e-6, 'F3 积分 = 24（手算）');
  H.eq(s.field.alarm_level, S.PHYSIC.LEVEL_WARN, 'F3 当前等级 WARN');
  H.eq(o1.notifyLevel, 1, 'F3 首帧即发 L1 通知');
  H.eq(o1.err, ST.OK, 'F3 无错');

  const notify1 = s.chain.records.filter((r) => r.type === S.RECORD.TYPE_NOTIFY && !(r.flags & S.ESC.NOTIFY_FLAG_ACK));
  H.eq(notify1.length, 1, 'F3 链上恰好一条通知');
  H.eq(notify1[0].payload.level, 1, 'F3 第一条通知是 L1');
  H.eq(notify1[0].payload.channel_mask, 3, 'F3 L1 通道 = APP|SMS');
  H.eq(notify1[0].payload.notify_seq, notify1[0].seq, 'F3 notify_seq == 该记录的链 seq（配对键可定位帧位）');
  H.eq(notify1[0].payload.target_hash, 'a1'.repeat(32), 'F3 通知对象哈希入链（明文身份不入链）');
  H.eq(s.escLevel, 1, 'F3 升级运行态 = 1');
  H.eq(s.pendingSeq, notify1[0].payload.notify_seq, 'F3 pending 指向该通知');

  const notifyCountBefore = notify1.length;

  // 升到 DANGER 但**未超时** → 不抢跑（pending 还在等应答）
  s.update({ hr: 100, ts: 10, clockTrust: S.CLOCK.EXTRAPOLATED, traj: null });
  H.eq(s.field.alarm_level, S.PHYSIC.LEVEL_DANGER, 'F3 等级升到 DANGER');
  const afterNotOverdue = s.chain.records.filter((r) => r.type === S.RECORD.TYPE_NOTIFY && !(r.flags & S.ESC.NOTIFY_FLAG_ACK)).length;
  H.eq(afterNotOverdue, notifyCountBefore, 'F3 未超时 → 不抢跑，不新增通知');

  // 超时（ts 前进 200 > 120）+ 更严重 → 升级到 L2
  const o3 = s.update({ hr: 101, ts: 210, clockTrust: S.CLOCK.EXTRAPOLATED, traj: null });
  H.eq(o3.notifyLevel, 2, 'F3 超时 + 更严重 → 发 L2 通知');
  H.eq(o3.notifyChannels, 7, 'F3 L2 通道含 CALL');
  H.eq(s.escLevel, 2, 'F3 升级运行态 = 2');
  const notify2 = s.chain.records.filter((r) => r.type === S.RECORD.TYPE_NOTIFY && !(r.flags & S.ESC.NOTIFY_FLAG_ACK));
  H.eq(notify2.length, notifyCountBefore + 1, 'F3 只多一条通知');

  // L2 未应答期间同级不再重发（重复通知 = 对家属的骚扰）
  const before3 = notify2.length;
  s.update({ hr: 102, ts: 215, clockTrust: S.CLOCK.EXTRAPOLATED, traj: null });
  const after3 = s.chain.records.filter((r) => r.type === S.RECORD.TYPE_NOTIFY && !(r.flags & S.ESC.NOTIFY_FLAG_ACK)).length;
  H.eq(after3, before3, 'F3 同级不重发');
}

// =========================================================================
// F3b 「通知了谁必须可回答」：没设目标的级不许触发通知
// =========================================================================
{
  const s = mk({ targets: { 1: 'a1'.repeat(32) } }); // 只设了 L1，没设 L2
  s.update({ hr: 90, ts: 1, clockTrust: S.CLOCK.EXTRAPOLATED, traj: null });
  s.update({ hr: 92, ts: 2, clockTrust: S.CLOCK.EXTRAPOLATED, traj: null }); // L1 通知
  H.eq(s.escLevel, 1, 'F3b L1 已通知');
  // 推到 DANGER 并超时 → 想升 L2，但 L2 无目标 → 拒，且运行态与链都不变
  const seqBefore = s.chain.seq;
  s.update({ hr: 100, ts: 10, clockTrust: S.CLOCK.EXTRAPOLATED, traj: null });
  const o = s.update({ hr: 101, ts: 400, clockTrust: S.CLOCK.EXTRAPOLATED, traj: null });
  H.eq(o.err, ST.ERR_INVALID_ARG, 'F3b L2 无目标 → INVALID_ARG');
  H.eq(s.escLevel, 1, 'F3b 运行态不推进（没住链等于没发）');
  H.ok(s.chain.seq >= seqBefore, 'F3b 链没有多出 NOTIFY（只可能有 TELEMETRY/ALARM）');
  const l2 = s.chain.records.filter((r) => r.type === S.RECORD.TYPE_NOTIFY && r.payload && r.payload.level === 2);
  H.eq(l2.length, 0, 'F3b 链上无 L2 通知记录');
}

// =========================================================================
// F4 应答配对 / 拒载面 / 降级只读
// =========================================================================
{
  const s = mk();
  // 无待应答就应答 → 拒（无依无据的应答 = 伪造的责任事实）
  H.eq(s.ack({ ts: 1, ackBy: 'c3'.repeat(32), method: 1 }).err, ST.ERR_INVALID_ARG, 'F4 无待应答 → 拒');

  s.update({ hr: 90, ts: 1, clockTrust: S.CLOCK.EXTRAPOLATED, traj: null });
  s.update({ hr: 91, ts: 2, clockTrust: S.CLOCK.EXTRAPOLATED, traj: null });
  H.ok(s.pendingSeq !== 0, 'F4 已有待应答通知');
  const pending = s.pendingSeq;

  // method 非法 / 应答人哈希为零 → 拒，且 pending 不动
  H.eq(s.ack({ ts: 3, ackBy: 'c3'.repeat(32), method: 0 }).err, ST.ERR_INVALID_ARG, 'F4 method=0 → 拒');
  H.eq(s.ack({ ts: 3, ackBy: 'c3'.repeat(32), method: 8 }).err, ST.ERR_INVALID_ARG, 'F4 method=8 未知位 → 拒');
  H.eq(s.ack({ ts: 3, ackBy: '', method: 1 }).err, ST.ERR_INVALID_ARG, 'F4 应答人哈希为零 → 拒');
  H.eq(s.pendingSeq, pending, 'F4 三次拒载后 pending 未变');

  // 正常应答：append-only 新记录，配对键回指
  const r = s.ack({ ts: 4, clockTrust: S.CLOCK.EXTRAPOLATED, ackBy: 'c3'.repeat(32), method: 1 });
  H.eq(r.ok, true, 'F4 应答成功');
  const ackRec = s.chain.records[s.chain.records.length - 1];
  H.eq(!!(ackRec.flags & S.ESC.NOTIFY_FLAG_ACK), true, 'F4 新记录带 ACK 标志（不改旧记录）');
  H.eq(ackRec.payload.notify_seq, pending, 'F4 配对键回指被应答的通知');
  H.eq(ackRec.attrib.tokens, 0, 'F4 ACK 不携带算力归因（应答不是一次计算）');
  H.eq(s.pendingSeq, 0, 'F4 应答后 pending 清零');
  H.eq(s.escLevel, 1, 'F4 esc_level 保留在案（更严重才再通知）');

  // 应答后：**更严重**时要再通知（设计，不是漏发）
  const nBefore = s.chain.records.filter((x) => x.type === S.RECORD.TYPE_NOTIFY && !(x.flags & S.ESC.NOTIFY_FLAG_ACK)).length;
  const oWorse = s.update({ hr: 100, ts: 5, clockTrust: S.CLOCK.EXTRAPOLATED, traj: null }); // 升到 DANGER
  H.eq(s.field.alarm_level, S.PHYSIC.LEVEL_DANGER, 'F4 等级升到 DANGER');
  H.eq(oWorse.notifyLevel, 2, 'F4 应答后更严重 → 重新通知（L2）');
  H.eq(s.pendingSeq !== 0, true, 'F4 新的待应答已挂起');

  // 再应答 L2，然后同级样本不得重发（重复通知 = 对家属的骚扰）
  H.eq(s.ack({ ts: 9, clockTrust: S.CLOCK.EXTRAPOLATED, ackBy: 'c3'.repeat(32), method: 1 }).ok, true, 'F4 L2 也能应答');
  H.eq(s.escLevel, 2, 'F4 esc_level 保持在 2');
  const nAfterAck = s.chain.records.filter((x) => x.type === S.RECORD.TYPE_NOTIFY && !(x.flags & S.ESC.NOTIFY_FLAG_ACK)).length;
  const oSame = s.update({ hr: 101, ts: 10, clockTrust: S.CLOCK.EXTRAPOLATED, traj: null }); // 仍 DANGER
  const nSame = s.chain.records.filter((x) => x.type === S.RECORD.TYPE_NOTIFY && !(x.flags & S.ESC.NOTIFY_FLAG_ACK)).length;
  H.eq(s.field.alarm_level, S.PHYSIC.LEVEL_DANGER, 'F4 仍是 DANGER');
  H.eq(oSame.notifyLevel, 0, 'F4 同级样本不再通知');
  H.eq(nSame, nAfterAck, 'F4 链上通知条数不变');
}

// ---- 降级只读：写入被拒、状态不推进、统计不变 ----
{
  const chain = C.createChain();
  chain.readOnly = true;
  const s = mk({ chain });
  const o = s.update({ hr: 90, ts: 1, clockTrust: S.CLOCK.EXTRAPOLATED, traj: [{ ts: 1, hr: 90 }] });
  H.eq(o.err, ST.ERR_DEGRADED, 'F4 降级只读 → 写入返 DEGRADED');
  H.eq(s.chain.records.length, 0, 'F4 降级时不落链');
  H.eq(s.hasAlarmBaseline, false, 'F4 降级时运行态不推进（沿迹基线未置）');
  const i = s.info();
  H.eq(i.read_only, true, 'F4 info.read_only = true');
  H.eq(i.sealed, 0, 'F4 sealed 仍为 0');

  // reclaim 是降级唯一自愈出口
  const rc = s.reclaim(0);
  H.eq(rc.ok, true, 'F4 RECLAIM 成功');
  H.eq(s.info().read_only, false, 'F4 自愈后恢复可写');
  const o2 = s.update({ hr: 90, ts: 2, clockTrust: S.CLOCK.EXTRAPOLATED, traj: [{ ts: 2, hr: 90 }] });
  H.eq(o2.err, ST.OK, 'F4 自愈后可写');
}

// ---- 锁死态（init_error）：所有写入原样返错，reclaim 也拒 ----
{
  const chain = C.createChain({ initError: ST.ERR_CHAIN_BROKEN });
  const s = mk({ chain });
  const o = s.update({ hr: 90, ts: 1, clockTrust: S.CLOCK.EXTRAPOLATED, traj: [{ ts: 1, hr: 90 }] });
  H.eq(o.err, ST.ERR_CHAIN_BROKEN, 'F4 锁死态 → 写入返 CHAIN_BROKEN');
  H.eq(s.reclaim(0).ok, false, 'F4 锁死态 reclaim 也拒（断链是取证对象）');
}

// =========================================================================
// F5 默认判据表 × 真实判决核：可达性回归（2026-12-15 重定默认表）
// =========================================================================
// 历史：默认表原写 L1=20 帧 / L2=8 帧，但判决核在 below_frames 到
// release_frames(10) 就确定性解除并清零，且阈下积分每帧 ×0.9（L2 还要
// integral>25 才够 alarm=2）→ 两条门限与可观测区间互斥，默认表一帧都
// 发不出 NOTIFY。重定为 L1=6 / L2=3 后本用例锁死「真的发得出」。
{
  const s = mk({ table: null }); // 用默认表
  H.eq(s.table[0].belowFrames, 6, 'F5 默认表 L1 门限 = 6 帧');
  H.eq(s.table[1].belowFrames, 3, 'F5 默认表 L2 门限 = 3 帧');
  H.ok(s.table[0].belowFrames < s.params.releaseFrames,
    'F5 L1 门限落在可观测区间（< release_frames）');
  const l2max = Math.floor(
    Math.log(s.params.dangerThr / s.params.integralMax) / Math.log(s.params.integralDecay));
  H.ok(s.table[1].belowFrames <= l2max, 'F5 L2 门限 <= 积分衰减容许上界（' + l2max + ' 帧）');

  // 冲高 6 帧 HR=160：积分撞上限、等级 2，且阈上期间 below_frames 恒 0
  let ts = 1;
  for (let i = 0; i < 6; i++) {
    s.update({ hr: 160, ts: ts, clockTrust: S.CLOCK.EXTRAPOLATED, traj: [{ ts: ts, hr: 160 }] });
    ts += 1;
  }
  H.eq(s.field.alarm_level, S.PHYSIC.LEVEL_DANGER, 'F5 冲高后等级 = 2');
  H.eq(s.field.below_frames, 0, 'F5 阈上期 below_frames 恒 0（不算「低于阈值」）');

  // 回落 HR=80：8 帧内应真的发出 L2 通知（旧表此处恒 0 条）
  let got = null;
  for (let i = 0; i < 8 && got === null; i++) {
    const o = s.update({ hr: 80, ts: ts, clockTrust: S.CLOCK.EXTRAPOLATED, traj: [{ ts: ts, hr: 80 }] });
    ts += 1;
    if (o.notifyLevel === 2) got = o;
  }
  H.ok(got !== null, 'F5 默认表：回落 3 帧内真的有 L2 通知（回归：旧 20/8 表一帧都发不出）');
  if (got !== null) {
    H.eq(s.field.below_frames, 3, 'F5 发出时 below_frames = 默认表 L2 门限 3');
    H.eq(got.notifyChannels,
      S.ESC.CHANNEL_APP | S.ESC.CHANNEL_SMS | S.ESC.CHANNEL_CALL,
      'F5 L2 通知通道 = APP|SMS|CALL');
  }
  H.ok(s.field.below_frames <= s.params.releaseFrames,
    'F5 below_frames 上界仍受 release_frames 钳制');
}

H.done();
