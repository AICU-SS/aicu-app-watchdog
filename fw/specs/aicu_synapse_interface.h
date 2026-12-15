// specs/aicu_synapse_interface.h — AICU-SS 宪法 v0.5（可编程模拟突触）
//
// 物理原型：Project Tarski 的电流镜可编程突触（Apache 2.0，ETM-Code）。
//   - 权重幅度 0..7 由 ×1/×2/×4 二进制加权匹配 BJT 电流镜实现；
//   - 符号由 PNP/NPN 拓扑决定；
//   - 移位寄存器数字编程权重；
//   - “乘法退化为一个开关”：前神经元脉冲到来时，按权重向“后神经元膜电位积分器”注入电流。
// 印证实现见独立参考仓 aicu-ss-ref-tarski/synapse_ref/（不混入本宪法仓）。
//
// 与神经元接口的关系：突触是连接"前神经元"与"后神经元"的权重化电流源。
// 网络级连接（句柄 / 拓扑 / fan-in-fan-out 上限）见 specs/aicu_neuron_net.h（v0.5）。
// 前神经元发放（预脉冲）时，本 HAL 把 weight×unit_current 注入后神经元的膜电位积分器
// （后神经元侧通过 aic_hal_feed_input / 其膜电位累加器吸收该电流）。

#ifndef AIC_SYNAPSE_INTERFACE_H
#define AIC_SYNAPSE_INTERFACE_H

#include <stdint.h>
#include "aicu_export.h"

// 权重范围（参考 Tarski 电流镜突触）：符号 + 幅度
// 幅度 0..7 由 ×1/×2/×4 二进制加权电流镜覆盖；符号由 PNP/NPN 拓扑决定。
#define AIC_SYN_WEIGHT_MIN (-7)
#define AIC_SYN_WEIGHT_MAX (+7)

// 硅基突触（SS-Syn）：数字编程的模拟电流源。
// 物理模型：移位寄存器载入权重 → 匹配 BJT 电流镜选通 ×1/×2/×4 支路 →
// 前神经元脉冲到来时，向后神经元膜电位积分器注入 weight×unit_current。
struct aic_synapse_cfg {
    int8_t weight;        // 可编程权重，范围 [AIC_SYN_WEIGHT_MIN, AIC_SYN_WEIGHT_MAX]
    float  unit_current;  // 单位权重对应的注入电流 (A)，由电流镜基准决定
};

// 厂商必须实现的 HAL（宪法级）
// 锁存权重到移位寄存器；之后每次 fire 都按该权重注入电流。
AIC_EXPORT void   aic_syn_hal_init(const struct aic_synapse_cfg *cfg);

// 前神经元脉冲事件：向后神经元膜电位积分器注入 weight×unit_current。
// 若 weight=0，则等效开路（无注入）。weight 为负表示反向注入（PNP/NPN 拓扑）。
AIC_EXPORT void   aic_syn_hal_fire(void);

// 读取当前已编程权重。
AIC_EXPORT int8_t aic_syn_hal_get_weight(void);

// 在线重编程权重：写入新权重后需再次调用 aic_syn_hal_init 以重新锁存到移位寄存器。
AIC_EXPORT void   aic_syn_hal_set_weight(int8_t weight);

#endif // AIC_SYNAPSE_INTERFACE_H
