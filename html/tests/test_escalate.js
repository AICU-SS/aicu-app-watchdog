// tests/test_escalate.js — 判据表求值 + 超时判定（对齐 wd_escalate.c 语义）
//
// 与 C 侧 test_s1_escalate.c（175 断言）的重心一致，但只取前端需要的那部分：
// 求值矩阵 / 与表顺序解耦 / 0 级跳过 / 超时边界的四个刻面。

'use strict';

const H = require('./harness.js');
const S = require('../core/schema.js');
const E = require('../core/watchdog-escalate.js');

const T = S.DEFAULT_ESC_TABLE;

// ---- evaluate：默认表（2026-12-15 重定后 L1=6 帧 / L2=3 帧）----
let s = E.evaluate(T, 0, 0);
H.eq(s.level, 0, 'alarm=0 below=0 → 不升级');
s = E.evaluate(T, 1, 5);
H.eq(s.level, 0, 'alarm=1 below=5（差 1 帧）→ 不升级');
s = E.evaluate(T, 1, 6);
H.eq(s.level, 1, 'alarm=1 below=6 → L1');
s = E.evaluate(T, 2, 3);
H.eq(s.level, 2, 'alarm=2 below=3 → L2（L1 与 L2 同时满足时取高）');
s = E.evaluate(T, 2, 2);
H.eq(s.level, 0, 'alarm=2 但只持续 2 帧 → 不够 L2，也不够 L1（L1 要 6 帧）');
s = E.evaluate(T, 1, 100);
H.eq(s.level, 1, 'alarm=1 持续很久 → 只到 L1（L2 要 alarm=2）');
H.eq(s.channelMask, S.ESC.CHANNEL_APP | S.ESC.CHANNEL_SMS, 'L1 通道 = APP|SMS');
H.eq(s.ackTimeoutS, 120, 'L1 超时 120s');
s = E.evaluate(T, 2, 3);
H.eq(s.channelMask, S.ESC.CHANNEL_APP | S.ESC.CHANNEL_SMS | S.ESC.CHANNEL_CALL, 'L2 通道含 CALL');

// ---- 与数组顺序解耦（乱序表取 level 最大者）----
const shuffled = [T[1], T[0]];
s = E.evaluate(shuffled, 2, 20);
H.eq(s.level, 2, '表乱序仍取 level 最大者');

// ---- 0 级条目跳过（0 = 不升级，不是业务级）----
const withZero = [{ level: 0, minAlarm: 0, belowFrames: 0, channelMask: 0xff, ackTimeoutS: 0 }, T[0]];
s = E.evaluate(withZero, 1, 20);
H.eq(s.level, 1, 'level=0 的条目即使全满足也跳过');
s = E.evaluate(withZero, 0, 0);
H.eq(s.level, 0, 'level=0 条目不被当作命中档');

// ---- 自定义表（临床调参）----
const custom = [{ level: 3, minAlarm: 2, belowFrames: 5, channelMask: 4, ackTimeoutS: 30 }];
s = E.evaluate(custom, 2, 5);
H.eq(s.level, 3, '自定义表：级号可到 3');
H.eq(s.ackTimeoutS, 30, '自定义表：超时随表');

// ---- 参数错 ----
H.eq(E.evaluate(null, 1, 20), null, '表非数组 → null（对应 INVALID_ARG）');

// ---- ackOverdue ----
H.eq(E.ackOverdue(100, 0, 100000), false, 'ack_timeout=0：本级不等应答，永不超时');
H.eq(E.ackOverdue(100, 120, 219), false, '差 119s < 120s → 未超时');
H.eq(E.ackOverdue(100, 120, 220), true, '差 120s 恰好等于超时 → 已超时');
H.eq(E.ackOverdue(100, 120, 500), true, '差 400s → 已超时');
H.eq(E.ackOverdue(500, 120, 100), false, '时钟回退（now < sent）→ 保守判未超时');
H.eq(E.ackOverdue(4294967290, 120, 5), false, 'uint32 回绕表现为 now<sent → 同样保守');

// ---- 通道名 ----
H.eq(E.channelNames(3).join('+'), 'APP+SMS', '通道名 APP+SMS');
H.eq(E.channelNames(7).join('+'), 'APP+SMS+CALL', '通道名三段');
H.eq(E.channelNames(0).length, 0, '掩码 0 → 无通道');

// ---- 应答方式守卫（对应 wd_esc_ack_build 的 method 已知位检查）----
H.eq(E.validAckMethod(1), true, 'APP 合法');
H.eq(E.validAckMethod(2), true, 'SMS 合法');
H.eq(E.validAckMethod(4), true, 'CALL 合法');
H.eq(E.validAckMethod(3), true, 'APP|SMS 合法');
H.eq(E.validAckMethod(0), false, 'method=0 拒（无所指）');
H.eq(E.validAckMethod(8), false, 'method=8（未知位）拒');

H.done();
