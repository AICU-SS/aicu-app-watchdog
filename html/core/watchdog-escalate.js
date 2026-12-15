// core/watchdog-escalate.js — 升级阶梯：判据表求值 + 超时判定
//
// 对齐 fw/src/wd_escalate.c 的语义（不是「仿个大概」）：
//   · evaluate：取「满足 alarm>=min_alarm && below>=below_frames」中
//     **level 最大**的一档；表里 level==0 的条目跳过（0 = 不升级，不是业务级）；
//     无匹配 → level 0。**与数组顺序无关**——表和实现各自演进时不互相绑死。
//   · ackOverdue：ack_timeout_s==0 → 永不超过；now < sent（时钟回退/未同步）
//     → 保守判未超时（宁可慢一级，不可错一级）；恰好等于超时值 → 已超时。
//   · 通道位/应答方式同域复用（APP=1/SMS=2/CALL=4）。

'use strict';

// 浏览器里 classic script 共享全局作用域：用 IIFE 把模块内的 const 关起来，
// 否则多个文件都写 const S 会直接 SyntaxError（Identifier 'S' has already been declared）。
(function () {

const S = (typeof require !== 'undefined' && typeof module !== 'undefined')
  ? require('./schema.js')
  : window.WdSchema;

const CHANNEL = S.ESC;

// 一条阶梯档的字段名（JS 侧）：level / minAlarm / belowFrames / channelMask / ackTimeoutS
function normalizeStep(s) {
  return {
    level: s.level | 0,
    minAlarm: s.minAlarm | 0,
    belowFrames: s.belowFrames | 0,
    channelMask: s.channelMask | 0,
    ackTimeoutS: s.ackTimeoutS >>> 0,
  };
}

const NO_STEP = Object.freeze({
  level: 0, minAlarm: 0, belowFrames: 0, channelMask: 0, ackTimeoutS: 0,
});

// 求值：返回命中的最高档（未命中返回 NO_STEP，level=0）
function evaluate(table, alarmLevel, belowFrames) {
  if (!Array.isArray(table)) {
    return null; // 参数错（对应 C 的 INVALID_ARG：表为 NULL 却给了长度）
  }
  let best = null;
  for (let i = 0; i < table.length; i++) {
    const s = normalizeStep(table[i]);
    if (s.level === 0) continue;               // 0 级 = 不升级，不参与
    if (alarmLevel >= s.minAlarm && (belowFrames >>> 0) >= s.belowFrames) {
      if (best === null || s.level > best.level) best = s;
    }
  }
  return best === null ? { ...NO_STEP } : best;
}

// 时间维度升级：返回 true = 已超时应升级
function ackOverdue(sentTs, ackTimeoutS, nowTs) {
  if ((ackTimeoutS >>> 0) === 0) return false;   // 本级不等应答
  if ((nowTs >>> 0) < (sentTs >>> 0)) return false; // 时钟回退：保守
  return ((nowTs >>> 0) - (sentTs >>> 0)) >= (ackTimeoutS >>> 0);
}

// 通道位 → 名字数组（仅诊断/展示用，不参与判决）
function channelNames(mask) {
  const out = [];
  if (mask & CHANNEL.CHANNEL_APP) out.push('APP');
  if (mask & CHANNEL.CHANNEL_SMS) out.push('SMS');
  if (mask & CHANNEL.CHANNEL_CALL) out.push('CALL');
  return out;
}

// 应答方式合法位（对应 wd_esc_ack_build 的 method 守卫：只认三个已知位）
function validAckMethod(method) {
  const m = method & 0xffff;
  const known = CHANNEL.ACK_METHOD_APP | CHANNEL.ACK_METHOD_SMS | CHANNEL.ACK_METHOD_CALL;
  return m !== 0 && (m & ~known) === 0;
}

const api = {
  NO_STEP,
  normalizeStep,
  evaluate,
  ackOverdue,
  channelNames,
  validAckMethod,
};

if (typeof module !== 'undefined' && module.exports) module.exports = api;
if (typeof window !== 'undefined') window.WdEscalate = api;
})();
