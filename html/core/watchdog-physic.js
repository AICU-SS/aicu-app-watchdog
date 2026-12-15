// core/watchdog-physic.js — 判决核：一阶/二阶差分 + 偏差积分 + 自适应阈值 + 分级 + 解除
//
// 对齐 fw/src/wd_physic.c（逐行对照，不是重新设计）。要点：
//   · 越界样本（含"无数据"哨兵）**拒载且不改场状态**——假值进动力学会污染积分/导数；
//   · 积分只累积正向偏差（error = φ - θ），负偏差走阻尼衰减（滞回，防抖动误报）；
//   · 阈值指数逼近 φ（只从上方向收敛，不会下穿）；
//   · 解除两条路并存、先到先生效：① 持续低于阈值 releaseFrames 帧 → 积分清零等级归零；
//     ② φ<θ 且 integral<releaseIntegral → 归零。
// 浮点用 JS double，与 C float 有 1e-6 量级差异，测试按 1e-3 容差比（不追求逐位相同，
// 前端只做调试台展示，真理在 fw/：链上字节由 C 产出）。

'use strict';

// 浏览器里 classic script 共享全局作用域：用 IIFE 把模块内的 const 关起来，
// 否则多个文件都写 const S 会直接 SyntaxError（Identifier 'S' has already been declared）。
(function () {

const S = (typeof require !== 'undefined' && typeof module !== 'undefined')
  ? require('./schema.js')
  : window.WdSchema;

const HR_MIN = S.PHYSIC.HR_MIN;
const HR_MAX = S.PHYSIC.HR_MAX;
const LEVEL_NORMAL = S.PHYSIC.LEVEL_NORMAL;

function defaultParams() {
  return { ...S.DEFAULT_PHYSIC_PARAMS };
}

function init(baseThreshold) {
  const p = defaultParams();
  const field = {
    phi: 0, phi_1: 0, phi_2: 0,
    dot1: 0, dot1_prev: 0, dot2: 0,
    integral: 0,
    threshold: 0,
    alarm_level: LEVEL_NORMAL,
    below_frames: 0,
  };
  if (!Number.isFinite(baseThreshold)) return { ok: false, field: null, params: p };
  let t = baseThreshold;
  if (t < HR_MIN) t = HR_MIN;
  else if (t > HR_MAX) t = HR_MAX;
  field.threshold = t;
  return { ok: true, field, params: p };
}

// 喂一帧。返回 true = 接受；false = 越界拒载（场状态不变，与 C 的 INVALID_ARG 同义）
function update(field, hr, params) {
  const p = params || defaultParams();
  const v = typeof hr === 'number' ? hr : NaN;
  if (!Number.isFinite(v) || v < HR_MIN || v > HR_MAX) return false;

  field.phi_2 = field.phi_1;
  field.phi_1 = field.phi;
  field.phi = v;

  field.dot1_prev = field.dot1;
  field.dot1 = field.phi - field.phi_1;
  field.dot2 = field.dot1 - field.dot1_prev;

  const error = field.phi - field.threshold;
  if (error > 0) {
    field.integral += error * p.integralK;
    if (field.integral > p.integralMax) field.integral = p.integralMax;
  } else {
    field.integral *= p.integralDecay;
    if (field.integral < 0) field.integral = 0;
  }

  field.threshold += p.thetaLearn * (field.phi - field.threshold);

  if (field.phi < field.threshold) {
    if (field.below_frames < 65535) field.below_frames++;
  } else {
    field.below_frames = 0;
  }
  return true;
}

// 分级判决（写 field.alarm_level）
function judge(field, params) {
  const p = params || defaultParams();
  const releaseFrames = p.releaseFrames < 1 ? 1 : p.releaseFrames;

  if (field.below_frames >= releaseFrames) {
    field.integral = 0;
    field.below_frames = 0;
    field.alarm_level = LEVEL_NORMAL;
    return field.alarm_level;
  }

  field.alarm_level = LEVEL_NORMAL;
  if (field.integral > p.dangerThr) field.alarm_level = S.PHYSIC.LEVEL_DANGER;
  else if (field.integral > p.warnThr) field.alarm_level = S.PHYSIC.LEVEL_WARN;

  if (field.phi < field.threshold && field.integral < p.releaseIntegral) {
    field.alarm_level = LEVEL_NORMAL;
  }
  return field.alarm_level;
}

// 定点化（与 wd_record_fixed16/32 同口径：×100 截断取整 + 饱和）
function fixed16(v) {
  if (v >= 32767) return 32767;
  if (v <= -32768) return -32768;
  return (v * 100) | 0;
}
function fixed32(v) {
  const x = Math.trunc(v * 100);
  if (x > 2147483647) return 2147483647;
  if (x < -2147483648) return -2147483648;
  return x;
}

const api = { defaultParams, init, update, judge, fixed16, fixed32 };

if (typeof module !== 'undefined' && module.exports) module.exports = api;
if (typeof window !== 'undefined') window.WdPhysic = api;
})();
