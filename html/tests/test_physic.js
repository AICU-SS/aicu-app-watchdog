// tests/test_physic.js — 判决核（对齐 wd_physic.c）：手算值 + 不变式
//
// 手算基准（base θ=60，默认参数）：见每个断言上方注释，读者可拿纸笔复核。
// 浮点比到 1e-3（JS double vs C float 的差异量级远小于此）。

'use strict';

const H = require('./harness.js');
const S = require('../core/schema.js');
const P = require('../core/watchdog-physic.js');

// ---- init：θ 钳制到心率窗口 ----
let r = P.init(60);
H.eq(r.field.threshold, 60, 'θ 初值 = 60');
H.eq(r.ok, true, 'init(60) 成功');
r = P.init(10);
H.eq(r.field.threshold, S.PHYSIC.HR_MIN, 'θ=10 被钳到 HR_MIN(30)');
r = P.init(999);
H.eq(r.field.threshold, S.PHYSIC.HR_MAX, 'θ=999 被钳到 HR_MAX(250)');
H.eq(P.init(NaN).ok, false, 'NaN 初值拒载（NaN 会静默污染全部动力学）');

// ---- 越界样本拒载且不改场状态 ----
const st = P.init(60);
const f = st.field;
P.update(f, 60);
const snap = JSON.stringify(f);
H.eq(P.update(f, 29), false, 'hr=29（<HR_MIN）拒载');
H.eq(P.update(f, 251), false, 'hr=251（>HR_MAX）拒载');
H.eq(P.update(f, -1), false, 'hr=-1（"无数据"哨兵）拒载');
H.eq(JSON.stringify(f), snap, '三次拒载后场状态逐字节未变');

// ---- 手算序列：60 → 90 → 100 ----
// 第 1 帧 hr=60：φ=60, φ1=0 → dot1=60；error=60-60=0 → 积分 0*0.9=0；θ 不变 60
H.eq(f.phi, 60, 'φ=60');
H.near(f.dot1, 60, 1e-6, 'dot1 = 60-0 = 60');
H.near(f.integral, 0, 1e-9, 'error=0 → 积分仍为 0');
H.near(f.threshold, 60, 1e-9, 'θ 不变');

// 第 2 帧 hr=90：dot1=90-60=30, dot2=30-60=-30；error=90-60=30 → 积分 0+30*0.8=24
//               θ=60+0.05*(90-60)=61.5；below_frames: 90>=61.5 → 0
P.update(f, 90);
H.near(f.dot1, 30, 1e-6, 'dot1 = 30');
H.near(f.dot2, -30, 1e-6, 'dot2 = dot1 - dot1_prev = 30-60 = -30');
H.near(f.integral, 24, 1e-6, '积分 = 0 + 30*0.8 = 24');
H.near(f.threshold, 61.5, 1e-6, 'θ = 60 + 0.05*30 = 61.5');
H.eq(f.below_frames, 0, 'φ > θ → below_frames 归零');
H.eq(P.judge(f, st.params), S.PHYSIC.LEVEL_WARN, '积分 24 ∈ (10,25] → 预警 L1');

// 第 3 帧 hr=100：dot1=100-90=10, dot2=10-30=-20；error=100-61.5=38.5
//               积分=24+38.5*0.8=54.8 → 钳到 50；θ=61.5+0.05*38.5=63.425
P.update(f, 100);
H.near(f.integral, 50, 1e-6, '积分钳到 integral_max=50');
H.near(f.threshold, 63.425, 1e-6, 'θ = 63.425');
H.eq(P.judge(f, st.params), S.PHYSIC.LEVEL_DANGER, '积分 50 > 25 → 高危 L2');

// ---- 解除路径①：持续低于阈值 releaseFrames(10) 帧 → 积分清零、等级归零 ----
const st2 = P.init(60);
P.update(st2.field, 200);   // 拉高积分
P.judge(st2.field, st2.params);
H.ok(st2.field.integral > 0, '先制造非零积分');
// 喂 40（低于当前 θ）10 帧：每帧积分 *0.9 且 below_frames++
for (let i = 0; i < 10; i++) P.update(st2.field, 40, st2.params);
H.eq(st2.field.below_frames >= 10, true, 'below_frames 累积到 10');
H.eq(P.judge(st2.field, st2.params), S.PHYSIC.LEVEL_NORMAL, '10 帧后确定性解除 → NORMAL');
H.eq(st2.field.integral, 0, '解除时积分清零（不是慢慢衰减）');
H.eq(st2.field.below_frames, 0, '解除后帧计数归零');

// ---- 解除路径②：φ<θ 且 integral<releaseIntegral(5) → 归零 ----
const st3 = P.init(200);
P.update(st3.field, 100, st3.params);  // 远低于 θ=200 → 负偏差走衰减
P.judge(st3.field, st3.params);
H.eq(st3.field.integral, 0, '负偏差不累积（只累积正向 error）+ 衰减到 0');
H.eq(st3.field.alarm_level, S.PHYSIC.LEVEL_NORMAL, '无积分 → 正常');

// ---- 不变式：积分单调不减当且仅当 error>0 ----
const st4 = P.init(60);
let prev = 0;
let monoViolated = false;
for (const hr of [61, 62, 65, 70, 80, 90]) {
  P.update(st4.field, hr, st4.params);
  if (st4.field.integral < prev) monoViolated = true;
  prev = st4.field.integral;
}
H.eq(monoViolated, false, '持续高于阈值时积分单调不减');
H.ok(st4.field.integral <= st4.params.integralMax, '积分不超过上限');

// ---- θ 只从上方向 φ 收敛（不下穿，指数逼近）----
// 120 → 100，每帧 θ += 0.05*(φ-θ)：50 帧后 120-20*(1-0.95^50) ≈ 101.5
const st5 = P.init(120);
for (let i = 0; i < 50; i++) P.update(st5.field, 100, st5.params);
H.ok(st5.field.threshold >= 100, 'θ 收敛到 φ 但不低于 φ');
H.near(st5.field.threshold, 101.54, 0.1, 'θ 按 0.95^n 逼近：50 帧后 ≈101.54');
for (let i = 0; i < 200; i++) P.update(st5.field, 100, st5.params);
H.near(st5.field.threshold, 100, 0.1, '再 200 帧后 θ 收敛到 100');

// ---- 定点化（线格式纪律：×100 截断 + 饱和）----
H.eq(P.fixed16(1.239), 123, 'fixed16(1.239)=123（截断不四舍五入）');
H.eq(P.fixed16(-1.239), -123, 'fixed16 负数截断');
H.eq(P.fixed16(1e9), 32767, 'fixed16 正向饱和');
H.eq(P.fixed16(-1e9), -32768, 'fixed16 负向饱和');
H.eq(P.fixed32(50), 5000, 'fixed32(50)=5000');
H.eq(P.fixed32(1e12), 2147483647, 'fixed32 正向饱和');

H.done();
