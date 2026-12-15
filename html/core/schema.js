// core/schema.js — 枚举与常量：**逐字抄自 fw 头文件，禁止编造**
//
// 纪律（治理方案 Part VI 坑 #8）：前端枚举最容易凭印象写，一编造就与固件
// 对不上，且测试也按编造的写 → 双向错。故本文件每个常量都在 PROVENANCE 里
// 标了来源文件，`tests/test_schema.js` 会**真的去解析 fw 头文件**逐个对拍。
// 头文件改了而这里没跟 → 测试立刻红。
//
// 抄写口径：只抄「值」，不抄注释；名字保留 C 里的写法（WD_ERR_* → ERR_*），
// 便于人工比对时一眼看出对应关系。派生量（如 CHANNEL_NAME）本文件不定义，
// 放 watchdog-escalate.js。

'use strict';

// 浏览器里 classic script 共享全局作用域：用 IIFE 把模块内的 const 关起来，
// 否则多个文件都写 const S 会直接 SyntaxError（Identifier 'S' has already been declared）。
(function () {

const PROVENANCE = {
  STATUS: 'fw/src/wd_types.h',
  FRAME: 'fw/src/wd_types.h',
  ANCHOR: 'fw/src/wd_types.h',
  RECORD: 'fw/src/wd_record.h',
  CLOCK: 'fw/src/wd_record.h',
  ATTRIB: 'fw/src/wd_record.h',
  PHYSIC: 'fw/src/wd_physic.h',
  ESC: 'fw/src/wd_escalate.h',
  ESC_TABLE: 'fw/src/wd_escalate.c',
  PHYSIC_PARAMS: 'fw/src/wd_physic.c',
  SESSION: 'fw/src/wd_session.h',
  ANCHOR_DEF: 'fw/src/wd_anchor.h',
  TRAJ: 'fw/src/wd_handover.h',
  SOURCE: 'fw/specs/aicu_bus_protocol.h',  // 2026-12-15 新增：source 渠道分区枚举
};

// wd_status_t（wd_types.h:24）
const STATUS = {
  OK: 0,
  ERR_NOT_IMPLEMENTED: 1,
  ERR_INVALID_ARG: 2,
  ERR_NO_SPACE: 3,
  ERR_IO: 4,
  ERR_CHAIN_BROKEN: 5,
  ERR_ANCHOR_MISMATCH: 6,
  ERR_PERMISSION: 7,
  ERR_APPEND_ONLY: 8,
  ERR_DEGRADED: 9,
  ERR_VERSION_MISMATCH: 10,
};

const STATUS_TEXT = {
  0: 'OK',
  1: 'ERR_NOT_IMPLEMENTED',
  2: 'ERR_INVALID_ARG',
  3: 'ERR_NO_SPACE',
  4: 'ERR_IO',
  5: 'ERR_CHAIN_BROKEN',
  6: 'ERR_ANCHOR_MISMATCH',
  7: 'ERR_PERMISSION',
  8: 'ERR_APPEND_ONLY',
  9: 'ERR_DEGRADED',
  10: 'ERR_VERSION_MISMATCH',
};

const HASH_LEN = 32;

// 帧（wd_types.h:43）
const FRAME = {
  MAGIC: 0x57443100,
  HEAD_SIZE: 84,
  OFF_MAGIC: 0,
  OFF_SEQ: 4,
  OFF_LEN: 8,
  OFF_TS: 12,
  OFF_PREV: 16,
  OFF_SELF: 48,
  OFF_CRC: 80,
  CRC_SIZE: 4,
};

// 锚点（wd_types.h:76 magic / wd_anchor.h:48,53 版本与槽宽）
const ANCHOR = {
  MAGIC: 0x57444100,
  VERSION: 1,
  SLOT_SIZE: 52,
};

// 记录（wd_record.h:38）
const RECORD = {
  MAGIC: 0x57445200,
  VERSION: 1,
  HEAD_SIZE: 56,
  MAX_PAYLOAD: 900,
  TYPE_ALARM: 1,
  TYPE_NOTIFY: 2,
  TYPE_TELEMETRY: 3,
};

const REC_TYPE_TEXT = { 1: 'ALARM', 2: 'NOTIFY', 3: 'TELEMETRY' };

// 时钟可信度三态（wd_record.h:62）
const CLOCK = {
  UNTRUSTED: 0,
  EXTRAPOLATED: 1,
  SYNCED: 2,
};

const CLOCK_TEXT = { 0: 'UNTRUSTED', 1: 'EXTRAPOLATED', 2: 'SYNCED' };

// 算力归因（wd_record.h:69）
const ATTRIB = {
  BASIS_PPG: 0x01,
  BASIS_TEMP: 0x02,
  BASIS_TIME: 0x04,
  BASIS_NIGHT: 0x08,
  RESULT_NORMAL: 0,
  RESULT_WARN: 1,
  RESULT_DANGER: 2,
};

// 判决等级与心率窗口（wd_physic.h:32）
const PHYSIC = {
  LEVEL_NORMAL: 0,
  LEVEL_WARN: 1,
  LEVEL_DANGER: 2,
  HR_MIN: 30,
  HR_MAX: 250,
};

const ALARM_TEXT = { 0: 'NORMAL', 1: 'WARN', 2: 'DANGER' };

// 升级阶梯（wd_escalate.h:52）
const ESC = {
  CHANNEL_APP: 0x01,
  CHANNEL_SMS: 0x02,
  CHANNEL_CALL: 0x04,
  ACK_METHOD_APP: 0x01,
  ACK_METHOD_SMS: 0x02,
  ACK_METHOD_CALL: 0x04,
  NOTIFY_FLAG_ACK: 0x01,
  NOTIFY_SIZE: 44,
  ACK_SIZE: 44,
};

// 默认判据表（wd_escalate.c k_default_table）——逐级收紧：
// L2 相对 L1：min_alarm 更高、below_frames 更少、超时更短、通道更多。
// 2026-12-15 重定：帧门限必须落在判决核可观测区间内（below_frames 到
// release_frames(10) 就解除清零 → 只能观测 0..9；L2 另受积分 0.9/帧衰减
// 约束，实际 <=6）。原表 20/8 属永不可达，已废弃。
const DEFAULT_ESC_TABLE = [
  { level: 1, minAlarm: 1, belowFrames: 6, channelMask: ESC.CHANNEL_APP | ESC.CHANNEL_SMS, ackTimeoutS: 120 },
  { level: 2, minAlarm: 2, belowFrames: 3, channelMask: ESC.CHANNEL_APP | ESC.CHANNEL_SMS | ESC.CHANNEL_CALL, ackTimeoutS: 60 },
];

// 判决核默认参数（wd_physic.c:22 wd_physic_default_params）
const DEFAULT_PHYSIC_PARAMS = {
  integralK: 0.8,
  thetaLearn: 0.05,
  integralMax: 50.0,
  integralDecay: 0.9,
  warnThr: 10.0,
  dangerThr: 25.0,
  releaseIntegral: 5.0,
  releaseFrames: 10,
};

// 会话（wd_session.h:78）
const SESSION = {
  MAX_LEVEL: 8,
};

// source 渠道分区（aicu_bus_protocol.h — 2026-12-15 扩）
//   0x01-0x0F  硬件渠道·基本
//   0x10-0x1F  硬件渠道·扩展
//   0x20-0x2F  通信渠道（同量纲异源）
// 纪律：前端只抄值，不写 switch-case；判决层按渠道加权。
const SOURCE = {
  // 硬件·基本
  TOUCH: 0x01,
  MIC: 0x02,
  PIR: 0x03,
  BUTTON: 0x04,
  // 硬件·扩展
  GPIO_N: 0x10,
  DHT: 0x11,
  HRS: 0x12,
  PLX: 0x13,
  // 通信渠道
  WIFI_API: 0x20,
  BLE_PROXY: 0x21,
  CLOUD_PUSH: 0x22,
  CALIBRATION: 0x23,
};

const SOURCE_NAME = {
  0x01: 'TOUCH', 0x02: 'MIC', 0x03: 'PIR', 0x04: 'BUTTON',
  0x10: 'GPIO_N', 0x11: 'DHT', 0x12: 'HRS', 0x13: 'PLX',
  0x20: 'WIFI_API', 0x21: 'BLE_PROXY', 0x22: 'CLOUD_PUSH', 0x23: 'CALIBRATION',
};

const schema = {
  PROVENANCE,
  STATUS,
  STATUS_TEXT,
  HASH_LEN,
  FRAME,
  ANCHOR,
  RECORD,
  REC_TYPE_TEXT,
  CLOCK,
  CLOCK_TEXT,
  ATTRIB,
  PHYSIC,
  ALARM_TEXT,
  ESC,
  DEFAULT_ESC_TABLE,
  DEFAULT_PHYSIC_PARAMS,
  SESSION,
  SOURCE,
  SOURCE_NAME,
};

if (typeof module !== 'undefined' && module.exports) {
  module.exports = schema;
}
if (typeof window !== 'undefined') {
  window.WdSchema = schema;
}
})();
