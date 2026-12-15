// tests/test_schema.js — schema.js 与 fw 头文件**逐值对拍**（真解析，不是肉眼比对）
//
// 这是「枚举 1:1 对齐」这条验收标准的可执行版本：读 fw/src/*.h|c 原文，用
// 正则抽出枚举体与 #define，与 core/schema.js 的导出值一一相等。头文件改了
// 而前端没跟 → 这里立刻红；反过来前端编造一个值 → 这里也红。
//
// 用法：node tests/test_schema.js

'use strict';

const fs = require('fs');
const path = require('path');
const H = require('./harness.js');
const S = require('../core/schema.js');

const FW = path.resolve(__dirname, '..', '..', 'fw', 'src');

function read(f) { return fs.readFileSync(path.join(FW, f), 'utf8'); }

// 从 typedef enum 块取 NAME = value 映射
function enumMap(text, typeName) {
  const i = text.indexOf('typedef enum');
  if (i < 0) throw new Error('找不到 typedef enum');
  // 找到以 } <typeName>; 结尾的那一块（从后往前找该 typeName）
  const endTag = '} ' + typeName + ';';
  const j = text.indexOf(endTag, i);
  if (j < 0) throw new Error('找不到 ' + typeName);
  const body = text.slice(i, j);
  const map = {};
  const re = /([A-Z][A-Z0-9_]+)\s*=\s*(\d+)/g;
  let m;
  while ((m = re.exec(body)) !== null) map[m[1]] = Number(m[2]);
  return map;
}

// 取全部 #define 数值常量（含 0x 十六进制）
function defineMap(texts) {
  const map = {};
  const re = /^#define\s+([A-Z][A-Z0-9_]+)\s+\(?((?:0[xX])?[0-9a-fA-F]+)[uUlL]*\)?/gm;
  for (const t of texts) {
    let m;
    while ((m = re.exec(t)) !== null) {
      if (!(m[1] in map)) map[m[1]] = Number(m[2]);
    }
  }
  return map;
}

const typesH = read('wd_types.h');
const recordH = read('wd_record.h');
const physicH = read('wd_physic.h');
const escH = read('wd_escalate.h');
const escC = read('wd_escalate.c');
const physicC = read('wd_physic.c');
const anchorH = read('wd_anchor.h');
const sessionH = read('wd_session.h');

const defines = defineMap([typesH, recordH, physicH, escH, anchorH, sessionH]);

// ---- 状态码 ----
const statusMap = enumMap(typesH, 'wd_status_t');
const statusExpect = {
  OK: 'WD_OK',
  ERR_NOT_IMPLEMENTED: 'WD_ERR_NOT_IMPLEMENTED',
  ERR_INVALID_ARG: 'WD_ERR_INVALID_ARG',
  ERR_NO_SPACE: 'WD_ERR_NO_SPACE',
  ERR_IO: 'WD_ERR_IO',
  ERR_CHAIN_BROKEN: 'WD_ERR_CHAIN_BROKEN',
  ERR_ANCHOR_MISMATCH: 'WD_ERR_ANCHOR_MISMATCH',
  ERR_PERMISSION: 'WD_ERR_PERMISSION',
  ERR_APPEND_ONLY: 'WD_ERR_APPEND_ONLY',
  ERR_DEGRADED: 'WD_ERR_DEGRADED',
  ERR_VERSION_MISMATCH: 'WD_ERR_VERSION_MISMATCH',
};
H.eq(Object.keys(statusMap).length, 11, 'wd_status_t 共 11 个状态码');
for (const k of Object.keys(statusExpect)) {
  H.eq(S.STATUS[k], statusMap[statusExpect[k]], 'STATUS.' + k + ' == ' + statusExpect[k]);
}
for (const k of Object.keys(statusExpect)) {
  H.eq(S.STATUS_TEXT[S.STATUS[k]], k, 'STATUS_TEXT[' + k + '] 回文');
}

// ---- 时钟三态 ----
const clockMap = enumMap(recordH, 'wd_clock_trust_t');
H.eq(S.CLOCK.UNTRUSTED, clockMap.WD_CLOCK_UNTRUSTED, 'CLOCK.UNTRUSTED');
H.eq(S.CLOCK.EXTRAPOLATED, clockMap.WD_CLOCK_EXTRAPOLATED, 'CLOCK.EXTRAPOLATED');
H.eq(S.CLOCK.SYNCED, clockMap.WD_CLOCK_SYNCED, 'CLOCK.SYNCED');
H.eq(Object.keys(clockMap).length, 3, '时钟只有三态，不多不少');

// ---- 宏常量 ----
H.eq(S.HASH_LEN, defines.WD_HASH_LEN, 'HASH_LEN');
H.eq(S.FRAME.MAGIC, defines.WD_FRAME_MAGIC, 'FRAME.MAGIC');
H.eq(S.FRAME.HEAD_SIZE, defines.WD_FRAME_HEAD_SIZE, 'FRAME.HEAD_SIZE');
H.eq(S.FRAME.OFF_MAGIC, defines.WD_FRAME_OFF_MAGIC, 'FRAME.OFF_MAGIC');
H.eq(S.FRAME.OFF_SEQ, defines.WD_FRAME_OFF_SEQ, 'FRAME.OFF_SEQ');
H.eq(S.FRAME.OFF_LEN, defines.WD_FRAME_OFF_LEN, 'FRAME.OFF_LEN');
H.eq(S.FRAME.OFF_TS, defines.WD_FRAME_OFF_TS, 'FRAME.OFF_TS');
H.eq(S.FRAME.OFF_PREV, defines.WD_FRAME_OFF_PREV, 'FRAME.OFF_PREV');
H.eq(S.FRAME.OFF_SELF, defines.WD_FRAME_OFF_SELF, 'FRAME.OFF_SELF');
H.eq(S.FRAME.OFF_CRC, defines.WD_FRAME_OFF_CRC, 'FRAME.OFF_CRC');
H.eq(S.FRAME.CRC_SIZE, defines.WD_FRAME_CRC_SIZE, 'FRAME.CRC_SIZE');
H.eq(S.ANCHOR.MAGIC, defines.WD_ANCHOR_MAGIC, 'ANCHOR.MAGIC');
H.eq(S.ANCHOR.VERSION, defines.WD_ANCHOR_VERSION, 'ANCHOR.VERSION');
H.eq(S.ANCHOR.SLOT_SIZE, defines.WD_ANCHOR_SLOT_SIZE, 'ANCHOR.SLOT_SIZE');
H.eq(S.RECORD.MAGIC, defines.WD_RECORD_MAGIC, 'RECORD.MAGIC');
H.eq(S.RECORD.VERSION, defines.WD_RECORD_VERSION, 'RECORD.VERSION');
H.eq(S.RECORD.HEAD_SIZE, defines.WD_RECORD_HEAD_SIZE, 'RECORD.HEAD_SIZE');
H.eq(S.RECORD.MAX_PAYLOAD, defines.WD_RECORD_MAX_PAYLOAD, 'RECORD.MAX_PAYLOAD');
H.eq(S.RECORD.TYPE_ALARM, defines.WD_REC_TYPE_ALARM, 'RECORD.TYPE_ALARM');
H.eq(S.RECORD.TYPE_NOTIFY, defines.WD_REC_TYPE_NOTIFY, 'RECORD.TYPE_NOTIFY');
H.eq(S.RECORD.TYPE_TELEMETRY, defines.WD_REC_TYPE_TELEMETRY, 'RECORD.TYPE_TELEMETRY');
H.eq(S.ATTRIB.BASIS_PPG, defines.WD_ATTRIB_BASIS_PPG, 'ATTRIB.BASIS_PPG');
H.eq(S.ATTRIB.BASIS_TEMP, defines.WD_ATTRIB_BASIS_TEMP, 'ATTRIB.BASIS_TEMP');
H.eq(S.ATTRIB.BASIS_TIME, defines.WD_ATTRIB_BASIS_TIME, 'ATTRIB.BASIS_TIME');
H.eq(S.ATTRIB.BASIS_NIGHT, defines.WD_ATTRIB_BASIS_NIGHT, 'ATTRIB.BASIS_NIGHT');
H.eq(S.ATTRIB.RESULT_NORMAL, defines.WD_ATTRIB_RESULT_NORMAL, 'ATTRIB.RESULT_NORMAL');
H.eq(S.ATTRIB.RESULT_WARN, defines.WD_ATTRIB_RESULT_WARN, 'ATTRIB.RESULT_WARN');
H.eq(S.ATTRIB.RESULT_DANGER, defines.WD_ATTRIB_RESULT_DANGER, 'ATTRIB.RESULT_DANGER');
H.eq(S.PHYSIC.LEVEL_NORMAL, defines.WD_PHYSIC_LEVEL_NORMAL, 'PHYSIC.LEVEL_NORMAL');
H.eq(S.PHYSIC.LEVEL_WARN, defines.WD_PHYSIC_LEVEL_WARN, 'PHYSIC.LEVEL_WARN');
H.eq(S.PHYSIC.LEVEL_DANGER, defines.WD_PHYSIC_LEVEL_DANGER, 'PHYSIC.LEVEL_DANGER');
H.eq(S.PHYSIC.HR_MIN, defines.WD_PHYSIC_HR_MIN, 'PHYSIC.HR_MIN');
H.eq(S.PHYSIC.HR_MAX, defines.WD_PHYSIC_HR_MAX, 'PHYSIC.HR_MAX');
H.eq(S.ESC.CHANNEL_APP, defines.WD_ESC_CHANNEL_APP, 'ESC.CHANNEL_APP');
H.eq(S.ESC.CHANNEL_SMS, defines.WD_ESC_CHANNEL_SMS, 'ESC.CHANNEL_SMS');
H.eq(S.ESC.CHANNEL_CALL, defines.WD_ESC_CHANNEL_CALL, 'ESC.CHANNEL_CALL');
H.eq(S.ESC.NOTIFY_FLAG_ACK, defines.WD_NOTIFY_FLAG_ACK, 'ESC.NOTIFY_FLAG_ACK');
H.eq(S.ESC.NOTIFY_SIZE, defines.WD_ESC_NOTIFY_SIZE, 'ESC.NOTIFY_SIZE');
H.eq(S.ESC.ACK_SIZE, defines.WD_ESC_ACK_SIZE, 'ESC.ACK_SIZE');
H.eq(S.SESSION.MAX_LEVEL, defines.WD_SESSION_MAX_LEVEL, 'SESSION.MAX_LEVEL');

// 应答方式与通道位同域复用（wd_escalate.h 用 ((uint16_t)WD_ESC_CHANNEL_*) 定义）
H.eq(S.ESC.ACK_METHOD_APP, S.ESC.CHANNEL_APP, 'ACK_METHOD_APP 与 CHANNEL_APP 同域');
H.eq(S.ESC.ACK_METHOD_SMS, S.ESC.CHANNEL_SMS, 'ACK_METHOD_SMS 与 CHANNEL_SMS 同域');
H.eq(S.ESC.ACK_METHOD_CALL, S.ESC.CHANNEL_CALL, 'ACK_METHOD_CALL 与 CHANNEL_CALL 同域');

// ---- 默认判据表（解析 k_default_table）----
const tblStart = escC.indexOf('k_default_table[] = {');
const tblEnd = escC.indexOf('};', tblStart);
const tblBody = escC.slice(tblStart, tblEnd).replace(/\/\*[\s\S]*?\*\//g, '');
const entries = tblBody.split('},').filter((s) => s.indexOf('{') >= 0);
const parsed = entries.map((e) => {
  const nums = (e.match(/\d+u?/g) || []).map((x) => parseInt(x, 10));
  let ch = 0;
  if (/WD_ESC_CHANNEL_APP/.test(e)) ch |= 1;
  if (/WD_ESC_CHANNEL_SMS/.test(e)) ch |= 2;
  if (/WD_ESC_CHANNEL_CALL/.test(e)) ch |= 4;
  // nums = [level, min_alarm, below_frames, ack_timeout_s]
  return { level: nums[0], minAlarm: nums[1], belowFrames: nums[2], channelMask: ch, ackTimeoutS: nums[3] };
});
H.eq(parsed.length, S.DEFAULT_ESC_TABLE.length, '默认判据表条数一致');
for (let i = 0; i < parsed.length; i++) {
  H.eq(S.DEFAULT_ESC_TABLE[i], parsed[i], 'DEFAULT_ESC_TABLE[' + i + '] 与 k_default_table 一致');
}
// 逐级收紧的量化事实（方案里写死的那四条）
const [L1, L2] = S.DEFAULT_ESC_TABLE;
H.ok(L2.minAlarm > L1.minAlarm, 'L2 min_alarm 更高（2 > 1）');
H.ok(L2.belowFrames < L1.belowFrames, 'L2 持续帧门限更低（' + L2.belowFrames + ' < ' + L1.belowFrames + '）');
H.ok(L2.ackTimeoutS < L1.ackTimeoutS, 'L2 应答超时更短（60 < 120）');
H.ok(L2.channelMask > L1.channelMask, 'L2 通道更多（含 CALL）');

// ---- 判决核默认参数（解析 wd_physic_default_params）----
const pStart = physicC.indexOf('wd_physic_default_params = {');
const pEnd = physicC.indexOf('};', pStart);
const pBody = physicC.slice(pStart, pEnd).replace(/\/\*[\s\S]*?\*\//g, ''); // 去注释，避免注释里的数字混入
const expectParams = (pBody.match(/-?\d+(?:\.\d+)?/g) || []).map(Number);
H.eq(expectParams.length, 8, '默认参数 8 项');
const P = S.DEFAULT_PHYSIC_PARAMS;
H.near(P.integralK, expectParams[0], 1e-6, 'params.integralK');
H.near(P.thetaLearn, expectParams[1], 1e-9, 'params.thetaLearn');
H.near(P.integralMax, expectParams[2], 1e-6, 'params.integralMax');
H.near(P.integralDecay, expectParams[3], 1e-9, 'params.integralDecay');
H.near(P.warnThr, expectParams[4], 1e-6, 'params.warnThr');
H.near(P.dangerThr, expectParams[5], 1e-6, 'params.dangerThr');
H.near(P.releaseIntegral, expectParams[6], 1e-6, 'params.releaseIntegral');
H.near(P.releaseFrames, expectParams[7], 1e-9, 'params.releaseFrames');

// ---- 默认表可达性（配置层的自洽约束，2026-12-15 重定默认表时立）----
// 判决核到 release_frames 就解除清零 → below_frames 只能观测到 release_frames-1
// 任何 >= 它的门限都永远发不出通知（原默认表 20 帧即此坑）
H.ok(L1.belowFrames < P.releaseFrames, '默认表 L1 帧门限 < release_frames（可达）');
H.ok(L2.belowFrames < P.releaseFrames, '默认表 L2 帧门限 < release_frames（可达）');
// L2 还要同时满足 integral > dangerThr，而阈下积分每帧 ×integralDecay：
// 从 integralMax 起算，只有 n <= log(dangerThr/integralMax)/log(decay) 帧内才可能
{
  const maxFrames = Math.floor(Math.log(P.dangerThr / P.integralMax) / Math.log(P.integralDecay));
  H.ok(L2.belowFrames <= maxFrames,
    '默认表 L2 帧门限 <= 积分衰减容许上界（' + L2.belowFrames + ' <= ' + maxFrames + '）');
}

// ---- PROVENANCE 不许指向不存在的文件 ----
const REPO = path.resolve(__dirname, '..', '..');
for (const k of Object.keys(S.PROVENANCE)) {
  H.ok(fs.existsSync(path.join(REPO, S.PROVENANCE[k])), 'PROVENANCE.' + k + ' 指向的文件存在');
}

H.done();
