// tests/test_mock_bus.js — 指令面 1:1 对齐 wd_bus_endpoint.c（含拒绝面）
//
// 三件事必须锁死：
//   ① 四条本地命令（PING / STATUS / ACK / RECLAIM）的字段与返回码；
//   ② 总线五条运营指令只认 PING，其余**明确拒绝**（unsupported_in_watchdog_domain）；
//   ③ 畸形参数不猜（"+1" / "0x1" / 长度错的 hex / 多余 token 一律 -1）。

'use strict';

const H = require('./harness.js');
const S = require('../core/schema.js');
const C = require('../core/witness-chain.js');
const F = require('../core/watchdog-fsm.js');
const M = require('../core/mock-bus.js');

// 本套件只测脚本面（PING/STATUS/ACK/RECLAIM + 拒绝面），所以用 below_frames=0 的
// 表把「判决等级」一维当作通知触发器，一条样本就能造出待应答通知。
// 这不是在验证判据表可达性——那由本仓 test_fsm.js F5 与固件 test_s1_session.c G3e
// 各自用真实默认表锁定。
const T = [
  { level: 1, minAlarm: 1, belowFrames: 0, channelMask: S.ESC.CHANNEL_APP | S.ESC.CHANNEL_SMS, ackTimeoutS: 120 },
  { level: 2, minAlarm: 2, belowFrames: 0, channelMask: S.ESC.CHANNEL_APP | S.ESC.CHANNEL_SMS | S.ESC.CHANNEL_CALL, ackTimeoutS: 60 },
];

function mk() {
  const chain = C.createChain();
  const session = new F.Session({
    baseThreshold: 60,
    chain,
    escTable: T,
    targets: { 1: 'a1'.repeat(32), 2: 'b2'.repeat(32) },
  });
  return { session, bus: new M.MockBus(session), chain };
}

// ---- PING ----
{
  const { bus, session } = mk();
  bus.tick(1500);
  const r = bus.handle('PING');
  H.eq(r.ret, 0, 'PING 返回 0');
  H.eq(r.json.ok, true, 'PING ok=true');
  H.eq(r.json.device_ts_ms, 1500, 'PING 带设备毫秒时钟');
  H.eq(r.json.head_seq, 0, 'PING head_seq=0（空链）');
  H.eq(r.json.read_only, false, 'PING read_only=false');
  H.eq(r.json.head, null, 'PING head=null（前端不产哈希，诚实为不可用）');
  H.eq(r.json.sealed, session.info().sealed, 'PING sealed 与会话一致');
}

// ---- STATUS ----
{
  const { bus, session } = mk();
  M.feedSample(session, 90, { ts: 1 });
  M.feedSample(session, 91, { ts: 2 });
  const r = bus.handle('STATUS');
  const i = session.info();
  H.eq(r.ret, 0, 'STATUS 返回 0');
  H.eq(r.json.head_seq, i.head_seq, 'STATUS head_seq 对齐');
  H.eq(r.json.telemetry, i.telemetry, 'STATUS telemetry 对齐');
  H.eq(r.json.alarm, i.alarm, 'STATUS alarm 对齐');
  H.eq(r.json.notify, i.notify, 'STATUS notify 对齐');
  H.eq(r.json.ack, i.ack, 'STATUS ack 对齐');
  H.eq(typeof r.json.esc_level, 'number', 'STATUS esc_level 是数字');
  H.eq(typeof r.json.pending_notify_seq, 'number', 'STATUS pending_notify_seq 是数字');
  H.ok('head' in r.json === false, 'STATUS **不含** head（与固件 render_status 一致，别自作多情加字段）');
}

// ---- 总线五条：只有 PING 有语义，其余明确拒 ----
for (const bad of ['SET_MODE 1', 'SET_THRESHOLD 60 70', 'ARM 1', 'DISARM']) {
  const { bus } = mk();
  const r = bus.handle(bad);
  H.eq(r.ret, -2, bad + ' → ret=-2');
  H.eq(r.json.error, 'unsupported_in_watchdog_domain', bad + ' → 明确拒绝，不静默接受');
}
// 子串匹配是历史事故来源：'DISARM' 含 'ARM'，但比较必须全等
{
  const { bus } = mk();
  H.eq(bus.handle('PINGX').ret, -1, 'PINGX 不是 PING（全等比较）');
  H.eq(bus.handle('PINGX').json.error, 'unknown_cmd', 'PINGX → unknown_cmd');
  H.eq(bus.handle('ARMX 1').ret, -1, 'ARMX 不在总线表里 → unknown_cmd');
}

// ---- ACK ----
{
  const { bus, session } = mk();
  // 没有待应答 → 域执行失败（-2），错误码透出
  const r0 = bus.handle('ACK ' + 'a1'.repeat(32) + ' 1');
  H.eq(r0.ret, -2, 'ACK 无待应答 → ret=-2');
  H.eq(r0.json.ok, false, 'ACK 无待应答 → ok=false');
  H.ok(typeof r0.json.error === 'number', 'ACK 失败透出状态码（不是字符串）');

  // 造一个待应答（喂 hr=90 → 积分 24 → WARN → L1 通知）
  M.feedSample(session, 90, { ts: 1 });
  H.ok(session.pendingSeq !== 0, '已产生待应答通知');

  const r1 = bus.handle('ACK ' + 'a1'.repeat(32) + ' 1');
  H.eq(r1.ret, 0, 'ACK 成功返回 0');
  H.eq(r1.json.ok, true, 'ACK 成功 ok=true');
  H.eq(r1.json.ack >= 1, true, 'ACK 后 ack 计数 >= 1');
  H.eq(r1.json.pending_notify_seq, 0, 'ACK 后 pending 归零');

  // 参数畸形一律 -1（不猜）
  H.eq(bus.handle('ACK').ret, -1, 'ACK 缺参 → -1');
  H.eq(bus.handle('ACK ' + 'a1'.repeat(31) + ' 1').ret, -1, 'ACK hex 只有 62 字符 → -1');
  H.eq(bus.handle('ACK ' + 'zz'.repeat(32) + ' 1').ret, -1, 'ACK hex 含非法字符 → -1');
  H.eq(bus.handle('ACK ' + 'a1'.repeat(32) + ' +1').ret, -1, 'method="+1" → -1（不猜意图）');
  H.eq(bus.handle('ACK ' + 'a1'.repeat(32) + ' 0x1').ret, -1, 'method="0x1" → -1');
  H.eq(bus.handle('ACK ' + 'a1'.repeat(32) + ' 70000').ret, -1, 'method=70000 超 uint16 → -1');
}

// ---- RECLAIM ----
{
  const { bus, session, chain } = mk();
  M.feedSample(session, 90, { ts: 1 });
  const before = chain.seq;
  H.ok(before > 0, 'reclaim 前已有记录');

  // upto_seq 小于当前 seq → 拒（回收不能抹掉「还没读完」的段）
  const rBad = bus.handle('RECLAIM 0');
  H.eq(rBad.ret, -2, 'RECLAIM 0（小于当前 seq）→ ret=-2');

  // 降级只读 → RECLAIM 是唯一自愈出口
  chain.readOnly = true;
  const rDeg = bus.handle('RECLAIM ' + before);
  H.eq(rDeg.ret, 0, 'RECLAIM upto=当前 seq → 成功');
  H.eq(rDeg.json.read_only, false, 'RECLAIM 后恢复可写（降级自愈）');
  H.eq(rDeg.json.head_seq, before, 'RECLAIM 后 seq 不回退（序号全局单调）');
  H.eq(rDeg.json.sealed, 0, 'RECLAIM 后链内容清空');

  H.eq(bus.handle('RECLAIM').ret, -1, 'RECLAIM 缺参 → -1');
  H.eq(bus.handle('RECLAIM -1').ret, -1, 'RECLAIM 负数 → -1');
}

// ---- 未知/畸形 ----
{
  const { bus } = mk();
  H.eq(bus.handle('').ret, -1, '空行 → -1');
  H.eq(bus.handle('   ').ret, -1, '全空白 → -1');
  H.eq(bus.handle('FOO').json.error, 'unknown_cmd', '未知命令 → unknown_cmd');
  H.eq(bus.handle('a b c d e').ret, -1, '超过 4 段 → -1（不悄悄截断参数）');
  H.eq(bus.handle('STATUS EXTRA').ret, -1, 'STATUS 带多余参数 → -1');
  H.eq(bus.handle('  PING  ').ret, 0, '前后空白被容忍（串口常有 \\r\\n）');
  H.eq(bus.handle('PING\r\n').ret, 0, 'CRLF 结尾被容忍');
}

// ---- 日志可回放（调试台需要）----
{
  const { bus } = mk();
  bus.handle('PING');
  bus.handle('STATUS');
  H.eq(bus.log.length, 2, 'bus.log 记录两次调用');
  H.eq(bus.log[0].line, 'PING', 'log 保留原始行');
}

// ---- parseU32 边界 ----
H.eq(M.parseU32('0'), 0, 'parseU32("0")=0');
H.eq(M.parseU32('4294967295'), 4294967295, 'parseU32(uint32 上限)');
H.eq(M.parseU32('4294967296'), null, 'parseU32(溢出)=null');
H.eq(M.parseU32('1 '), null, 'parseU32 带空格=null');
H.eq(M.parseU32(''), null, 'parseU32 空串=null');

H.done();
