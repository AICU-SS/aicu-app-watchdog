// specs/aicu_neuron_interface.h — AICU-SS 宪法 v0.5（神经元膜电位原语）
//
// 物理原型：硅基种子（SS） = 模拟 RC 积分器（Leaky Integrate-and-Fire）。
//   dv/dt = (v_rest - v)/tau + I_input / C
//   当 v >= threshold → spike → v = reset_level（瞬时值，非持续地板）
// 其中 tau = R*C（膜电位时间常数），由硬件 RC 决定；I_input 由传感器信号转来。
//
// 本文件是 AICU-SS 宪法的核心原语之一（决策 D2）。v0.1 为单启动种子模型
// （唯一强制阈值 threshold）；v0.5 引入停止机制可枚举框架：
//   - 机制 A（电压域）：threshold_low 施密特滞回，跌落后重新武装；
//   - 机制 B（时间域）：refractory_period 绝对不应期；
//   - 机制 C（网络域）：委托复位，无新字段，依赖有符号突触权重 + aic_hal_reset()。
// 厂商至少实现一种、可组合；全部 <= 0 时退化为 legacy 单启动种子
// （版本退化出口，按 v0.1 cert 判据 T1–T4 + T5f 验收）。
// 任何实现 AICU-SS 的硬件 / 软件都必须实现下方 aic_hal_* 五个 HAL 函数，
// 才算 "AICU-Ready"。
//
// 与突触原语的关系：突触（specs/aicu_synapse_interface.h）是连接"前神经元"
// 与"后神经元"的权重化电流源；神经元是膜电位积分 / 发放单元。两者共同构成
// AICU-SS 的"神经元 + 突触"双原语基础；网络级连接原语见 specs/aicu_neuron_net.h。
//
// 修订史：
//   v0.1（b8d2e36）单启动种子；v0.5（2026-10-18 B 批修宪案 C1/C2/C3/C4/C5/C9 落地）
//   ——check_spike 语义消歧（F1）/ 停止机制枚举 + legacy 出口 / reset_level
//   瞬时化 + v_rest 地板（F3+F7）/ 配置合法性分级（F8）/ 比例式阈值可选字段
//   rail_voltage（F5+F6，C5 方案 A）/ hysteresis 层间声明（F12）。

#ifndef AIC_NEURON_INTERFACE_H
#define AIC_NEURON_INTERFACE_H

#include <stdint.h>
#include "aicu_export.h"

// SS 神经元配置（物理参数，由硬件 RC 确定）
struct aic_neuron_cfg {
    float tau;                // 膜电位时间常数 (s)，tau = R * C
    float threshold;          // 【强制】启动线 VT+ (V)——宪法唯一强制的阈值
    float reset_level;        // 复位电平 (V)：spike 后的瞬时复位值，非持续地板
    float dt;                 // 积分步长 (s)，<= 0 时实现取默认值（建议 0.001）
    float v_rest;             // 静息电位 (V)：漏电衰减目标 = 膜电位持续地板
    float threshold_low;      // 机制 A：重新武装线 VT− (V)；<= 0 = 未启用
    float refractory_period;  // 机制 B：绝对不应期 (s)；<= 0 = 未启用
    float rail_voltage;       // 供电轨电压 (V)；<= 0 = 绝对电压模式（v0.1 语义，参考电压照填值生效）；
                              // > 0 = 比例式模式（修宪案 C5 方案 A / 审计 F5+F6）：参考电压
                              // （threshold / reset_level / v_rest / threshold_low）按名义轨
                              // 3.3V 表达，实际生效值随 rail_voltage 同比例缩放
                              // （effective = nominal × rail_voltage / 3.3）——同轨分压链的
                              // 免疫性由此成为可认证属性（cert T6 以 rail ±10% 变体验证）
    // 机制 C：网络委托复位——无新字段；依赖突触有符号权重 [−7,+7]
    //   （specs/aicu_synapse_interface.h）+ aic_hal_reset() + specs/aicu_neuron_net.h
};

// ---- 配置合法性分级（审计 F8；cert T4 出具配置诊断报告）----
//   合法-legacy ：threshold > 0 且 reset_level < threshold，停止机制全 <= 0
//   合法-机制 A ：0 < threshold_low < threshold 且 reset_level >= threshold_low
//   合法-机制 B ：refractory_period > 0
//   非法（痉挛） ：reset_level >= threshold——每积分步都会 spike，属配置错误

// ---- HAL 调用语义（审计 F1 / 拍板 #1：统一到硬件语义）----
// aic_hal_feed_input：完成 积分 → 发放 → 复位 一步（与硬件天然行为一致：
//   ss-balance 硬件上发放由 LM358 比较器自主完成，软件侧无独立"发放调用"）。
// aic_hal_check_spike：纯查询，返回"上一次积分步是否发放"（1/0），不产生副作用。
// 典型驱动循环：feed_input → check_spike → 由应用层决定是否调 aic_hal_reset。

// 厂商必须实现的 HAL（宪法级）
AIC_EXPORT void   aic_hal_init(const struct aic_neuron_cfg *cfg); // 载入配置，复位膜电位
AIC_EXPORT void   aic_hal_feed_input(float voltage);   // 积分 → 越阈发放 → 复位到 reset_level
AIC_EXPORT int    aic_hal_check_spike(void);           // 纯查询：上一次积分步是否发放（1/0）
AIC_EXPORT void   aic_hal_reset(void);                 // 复位到 reset_level
AIC_EXPORT float  aic_hal_read_membrane(void);         // （推荐）观测当前膜电位 (V)

// ---- 与 v_rest / reset_level 的层间关系（审计 F12 / 拍板 #5）----
// 三层迟滞构造：硬件滞回（比较器正反馈）+ 应用层 hysteresis（应用容错）
// + 本宪法机制 A（threshold_low，电压域迟回的宪法表达）。reset_level 是
// "事后的去处"（事件后瞬时值），threshold_low 是"再来的门槛"，v_rest 是
// "持续的底板"——三者职责不重叠（v2 §3.3）。

#endif // AIC_NEURON_INTERFACE_H
