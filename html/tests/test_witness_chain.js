// tests/test_witness_chain.js — 记录发射顺序模拟：seal / sync / reclaim / counts 直接面
//
// 对齐 fw/src/wd_vbus.c 的语义口径（前端不产哈希，head 恒 null）：
//   · seal：read_only / init_error 拒写；seq 全局单调；record 带 seq / hash=null / prevHash=null
//   · sync：锚点提交点，只有走到这里 persistedThroughSeq 才前进（帧落了 ≠ 已提交）
//   · reclaim：整区擦除内容、序号不回退；是降级只读的唯一自愈出口
//   · counts：TELEMETRY / ALARM / NOTIFY / ACK 四类计数（ACK = NOTIFY 且带 NOTIFY_FLAG_ACK）

'use strict';

const H = require('./harness.js');
const S = require('../core/schema.js');
const C = require('../core/witness-chain.js');

// ---- createChain：默认口径 ----
{
  const ch = C.createChain();
  H.eq(ch.seq, 0, '新链 seq=0');
  H.eq(ch.head, null, '新链 head=null（前端不产哈希，诚实为不可用）');
  H.eq(ch.records.length, 0, '新链 records 为空');
  H.eq(ch.readOnly, false, '新链默认可写');
  H.eq(ch.initError, S.STATUS.OK, '新链 initError=OK');
  H.eq(ch.persistedThroughSeq, 0, '新链 persistedThroughSeq=0');
}

// ---- createChain：opts 透传（readOnly / initError）----
{
  const ch = C.createChain({ readOnly: true, initError: S.STATUS.ERR_CHAIN_BROKEN });
  H.eq(ch.readOnly, true, 'opts.readOnly 透传');
  H.eq(ch.initError, S.STATUS.ERR_CHAIN_BROKEN, 'opts.initError 透传');
}

// ---- seal：正常路径，seq 单调、字段保留、hash 占位 ----
{
  const ch = C.createChain();
  const r1 = C.seal(ch, { type: S.RECORD.TYPE_TELEMETRY, ts: 1, payload: { hr: 70 } });
  H.eq(r1.ok, true, 'seal TELEMETRY 成功');
  H.eq(r1.seq, 1, '第一条 seal seq=1');
  H.eq(ch.seq, 1, '链 seq 前进到 1');
  H.eq(r1.record.seq, 1, 'record 带 seq=1');
  H.eq(r1.record.hash, null, 'record.hash=null（前端不重算封印）');
  H.eq(r1.record.prevHash, null, 'record.prevHash=null（前端不持有链头）');
  H.eq(r1.record.type, S.RECORD.TYPE_TELEMETRY, 'record 保留 type');
  H.eq(r1.record.payload.hr, 70, 'record 保留 payload');
  H.eq(ch.records.length, 1, 'records 落一条');

  const r2 = C.seal(ch, { type: S.RECORD.TYPE_ALARM, ts: 2, payload: { level: 1 } });
  H.eq(r2.ok, true, '第二条 seal 成功');
  H.eq(r2.seq, 2, '第二条 seq=2（单调不回退）');
  H.eq(ch.seq, 2, '链 seq=2');
  H.eq(ch.records.length, 2, 'records 落两条');
}

// ---- seal：read_only 拒写，状态零改动 ----
{
  const ch = C.createChain({ readOnly: true });
  const r = C.seal(ch, { type: S.RECORD.TYPE_TELEMETRY });
  H.eq(r.ok, false, '只读链 seal 拒写');
  H.eq(r.err, S.STATUS.ERR_DEGRADED, '只读链拒写 err=ERR_DEGRADED(9)');
  H.eq(ch.records.length, 0, '拒写后 records 不变');
  H.eq(ch.seq, 0, '拒写后 seq 不变');
}

// ---- seal：init_error 拒写，透出原错误码 ----
{
  const ch = C.createChain({ initError: S.STATUS.ERR_IO });
  const r = C.seal(ch, { type: S.RECORD.TYPE_TELEMETRY });
  H.eq(r.ok, false, 'init_error 链 seal 拒写');
  H.eq(r.err, S.STATUS.ERR_IO, '拒写 err 透出 initError（不猜码）');
  H.eq(ch.records.length, 0, '拒写后 records 不变');
}

// ---- sync：提交点；persistedThroughSeq 只在 sync 后前进 ----
{
  const ch = C.createChain();
  C.seal(ch, { type: S.RECORD.TYPE_TELEMETRY });
  H.eq(ch.persistedThroughSeq, 0, 'seal 本身不推进持久位点（帧落了≠已提交）');
  const sy = C.sync(ch);
  H.eq(sy.ok, true, 'sync 成功');
  H.eq(sy.seq, 1, 'sync 回带当前 seq=1');
  H.eq(ch.persistedThroughSeq, 1, 'sync 后 persistedThroughSeq=1');

  C.seal(ch, { type: S.RECORD.TYPE_ALARM });
  H.eq(ch.persistedThroughSeq, 1, '第二条 seal 后位点仍停在 1（未提交）');
  C.sync(ch);
  H.eq(ch.persistedThroughSeq, 2, '再次 sync 后位点=2');
}

// ---- sync：read_only / init_error 同样拒 ----
{
  const ro = C.createChain({ readOnly: true });
  H.eq(C.sync(ro).err, S.STATUS.ERR_DEGRADED, '只读链 sync 拒（ERR_DEGRADED）');
  const ie = C.createChain({ initError: S.STATUS.ERR_CHAIN_BROKEN });
  H.eq(C.sync(ie).err, S.STATUS.ERR_CHAIN_BROKEN, 'init_error 链 sync 拒（透出原码）');
}

// ---- reclaim：内容清空、序号不回退；降级自愈 ----
{
  const ch = C.createChain();
  C.seal(ch, { type: S.RECORD.TYPE_TELEMETRY });
  C.seal(ch, { type: S.RECORD.TYPE_ALARM });
  C.sync(ch);
  H.eq(ch.seq, 2, '回收前 seq=2');

  // uptoSeq < 当前 seq → 拒（不能抹掉还没读完的段）
  const bad = C.reclaim(ch, 1);
  H.eq(bad.ok, false, 'reclaim upto=1 < seq=2 拒');
  H.eq(bad.err, S.STATUS.ERR_INVALID_ARG, 'reclaim 越界 err=ERR_INVALID_ARG(2)');
  H.eq(ch.records.length, 2, '拒后 records 不变');

  const ok = C.reclaim(ch, ch.seq);
  H.eq(ok.ok, true, 'reclaim upto=当前 seq 成功');
  H.eq(ok.seq, 2, 'reclaim 后 seq 不回退（全局单调）');
  H.eq(ch.records.length, 0, 'reclaim 后内容清空');
  H.eq(ch.persistedThroughSeq, 2, 'reclaim 后位点对齐当前 seq');

  // 回收后继续写，序号从 2+1 起
  const r = C.seal(ch, { type: S.RECORD.TYPE_TELEMETRY });
  H.eq(r.seq, 3, '回收后新记录 seq=3（接续号段）');
}

// ---- reclaim：只读自愈出口；init_error 仍拒 ----
{
  const ch = C.createChain();
  C.seal(ch, { type: S.RECORD.TYPE_TELEMETRY });
  ch.readOnly = true;
  H.eq(C.reclaim(ch, ch.seq).ok, true, '只读链 reclaim 成功（唯一自愈出口）');
  H.eq(ch.readOnly, false, 'reclaim 后 readOnly 复位');

  const ie = C.createChain({ initError: S.STATUS.ERR_IO });
  H.eq(C.reclaim(ie, 0).ok, false, 'init_error 链 reclaim 拒');
  H.eq(C.reclaim(ie, 0).err, S.STATUS.ERR_IO, 'init_error 链 reclaim 透出原码');
}

// ---- counts：四类计数（ACK = NOTIFY 带 ACK 位）----
{
  const ch = C.createChain();
  C.seal(ch, { type: S.RECORD.TYPE_TELEMETRY });
  C.seal(ch, { type: S.RECORD.TYPE_TELEMETRY });
  C.seal(ch, { type: S.RECORD.TYPE_ALARM });
  C.seal(ch, { type: S.RECORD.TYPE_NOTIFY, flags: 0 });
  C.seal(ch, { type: S.RECORD.TYPE_NOTIFY, flags: S.ESC.NOTIFY_FLAG_ACK });
  const n = C.counts(ch);
  H.eq(n.total, 5, 'counts.total=5');
  H.eq(n.telemetry, 2, 'counts.telemetry=2');
  H.eq(n.alarm, 1, 'counts.alarm=1');
  H.eq(n.notify, 1, 'counts.notify=1（无 ACK 位的 NOTIFY）');
  H.eq(n.ack, 1, 'counts.ack=1（带 NOTIFY_FLAG_ACK 的 NOTIFY）');
  // counts 不改动链
  H.eq(ch.records.length, 5, 'counts 不 mutate 链');
}

// ---- counts：空链四类全 0 ----
{
  const n = C.counts(C.createChain());
  H.eq(n.total, 0, '空链 total=0');
  H.eq(n.telemetry + n.alarm + n.notify + n.ack, 0, '空链四类全 0');
}

H.done();
