// specs/aicu_neuron_net.h — AICU-SS 宪法 v0.6（SS 网络连接原语 · 含外部输入与分级预留）
//
// 范围声明：本头立最小连接契约（句柄 + 连接 + fire 路由 + fan-in/fan-out
// 上限 + 外部输入通道 + 分级语义预留位）。拓扑级 cert（网络级测试）、跨电源域
// 参考纪律、分级裁定算法留组织期（DEVELOPMENT_PLAN 2.2 / cert v1.0）。
//
// 参考实现：tools/ss-sim/ss_net.c（S7 产物，非宪法）定稿后按本接口收敛；
// 收敛完成前，cert 的 T5e / T7 以弱判据过渡（审计 F4 短期项）。
//
// 修订史：v0.5 新增（2026-10-18 B 批修宪案 C6 落地，拍板 #4：连接原语补实现）；
//         v0.6 扩展（2026-10-18 C6 扩展修宪案）：加 aic_net_input 外部输入通道 +
//         分级语义预留（priority/source_id + authority_health）+ delay 语义定义。

#ifndef AIC_NEURON_NET_H
#define AIC_NEURON_NET_H

#include <stdint.h>
#include "aicu_export.h"
#include "aicu_neuron_interface.h"
#include "aicu_synapse_interface.h"

// 网络内神经元句柄（aic_net_add_neuron 分配；0 = 无效句柄）
typedef uint16_t aic_neuron_id;
#define AIC_NET_INVALID_ID ((aic_neuron_id)0)

// fan-in / fan-out 宪法级上限（对齐 AIC_MAX_INPUTS 的 8 路先例）
#ifndef AIC_MAX_FANIN
#define AIC_MAX_FANIN 8
#endif
#ifndef AIC_MAX_FANOUT
#define AIC_MAX_FANOUT 8
#endif

// 网络句柄（实现方自定义内部状态；多实例）
typedef struct aic_net aic_net;

// 创建 / 销毁网络。
AIC_EXPORT aic_net      *aic_net_create(void);
AIC_EXPORT void          aic_net_destroy(aic_net *net);

// 向网络加入一个神经元（载入 cfg），返回句柄；超过容量返回 AIC_NET_INVALID_ID。
AIC_EXPORT aic_neuron_id aic_net_add_neuron(aic_net *net, const struct aic_neuron_cfg *cfg);

// 建立连接：pre 发放时，经本连接按 weight（钳制 [−7,+7]）注入 post，
// 传播延迟 delay (s)。负权重 = 抑制注入（机制 C 的物质基础）。
// delay 语义（C6 扩展 2026-10-18）：pre 在 step K 发放，经本连接注入 post 的时刻为
//   step K + round(delay / dt)；delay <= 0 退化为同 step（向后兼容既有零延迟连接）。
// 成功返回 1；句柄无效 / 超出 fan-in/fan-out 上限返回 0。
AIC_EXPORT int           aic_net_connect(aic_net *net, aic_neuron_id pre, aic_neuron_id post,
                                         int8_t weight, float delay);

// 查询连接权重（无连接返回 0）。
AIC_EXPORT int8_t        aic_net_get_weight(aic_net *net, aic_neuron_id pre, aic_neuron_id post);

// 推进一个积分步 dt：到期 spike 经连接注入后神经元（突触后电流按 tau 指数
// 衰减——禁每步清零，协作指南坑 #7），随后各神经元执行一次 feed_input 语义
// 的积分。返回本步网络内 spike 总数。
AIC_EXPORT int           aic_net_step(aic_net *net, float dt);

// 外部输入（传感/跨系统刺激）进入网络——闭合缺口 A（输入通道）+ D（分级语义预留）。
// 设计选择：独立累积函数（非改 aic_net_step 签名），向后兼容 v0.5 已落地的 C6 最小原语。
typedef struct aic_net_input {
    aic_neuron_id target;   // 注入目标神经元
    float         voltage;   // 注入电压 (V)（与膜电位同量纲，直接进积分器）
    uint8_t       priority;  // 源优先级：0=佐证(低) 255=权威(主源)；分级裁决依据（#19 定调）
    uint8_t       source_id; // 源身份（跨域参考标注，修宪案 §6 #4）
} aic_net_input;

// 在 aic_net_step 前累积一次外部输入；step 消费后清零。返回 1 成功 / 0 无效。
AIC_EXPORT int  aic_net_set_input(aic_net *net, const aic_net_input *in);

// 权威源健康状态（缺口 D 降级用）：healthy=0 时该权威源视为失效 →
// 系统降级到平权 / 人工升级链（避免纯分级的主源失效全聋，#19 §6.3）。
// 裁定算法（膜电位 + 优先级如何结合判定 spike）留组织期候选判据。
AIC_EXPORT void aic_net_set_authority_health(aic_net *net, uint8_t source_id, int healthy);

#endif // AIC_NEURON_NET_H
