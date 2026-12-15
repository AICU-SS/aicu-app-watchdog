// specs/aicu_hal.h — AICU-SS 宪法 HAL 总入口（v0.6）
//
// 本头是 AICU-SS 标准的统一入口：包含全部宪法级原语接口（神经元 + 突触 +
// 网络连接）与平台无关宏。硬件厂商 / 实现者只需 #include 本文件即可获得完整标准契约。
//
// 宪法原语：
//   - 神经元：specs/aicu_neuron_interface.h（aic_hal_* 五函数，单启动种子 + 停止机制可枚举）
//   - 突触：  specs/aicu_synapse_interface.h（aic_syn_hal_*，可编程模拟突触）
//   - 网络：  specs/aicu_neuron_net.h（aic_net_*，SS 互连最小连接契约，v0.5 新增）
// 任何实现都必须实现上述 HAL，才算 "AICU-Ready"（见 ADR-001 / STRATEGIC_ROADMAP）。
//
// 修订史：v0.1 → v0.5（2026-10-18 B 批修宪案 C5/C6/C7 落地）——版本宏 +
// 运行期版本查询（F9）/ 网络原语入口（F4）/ 比例式设计纪律注释（F5）。

#ifndef AIC_HAL_H
#define AIC_HAL_H

#include <stdint.h>
#include "aicu_export.h"
#include "aicu_neuron_interface.h"
#include "aicu_synapse_interface.h"
#include "aicu_neuron_net.h"

// ---- 平台无关宏（宪法级，实现者可直接使用）----
#define AIC_SS_SPECS_VERSION_MAJOR 0
#define AIC_SS_SPECS_VERSION_MINOR 5
#define AICU_SPEC_VERSION 0x0600   // v0.6：编译期版本（运行期查询见 aic_ss_specs_version；C6 扩展修宪案 bump）

// 单神经元支持的最大并行输入通道数（参考 ss-balance-v1 的 8 路传感器）
#ifndef AIC_MAX_INPUTS
#define AIC_MAX_INPUTS 8
#endif

// 膜电位物理上下限 (V)，供实现者做数值保护 / 饱和。
// 比例式设计纪律（审计 F5 / 修宪案 C5 方案 A）：绝对参考系是简化假设——
// 实现方应按同轨分压比例式设计（免疫性推理链见 doc/B16-SchematicDiagram.md §2.1）。
// v0.5 起 aic_neuron_cfg 增加可选 rail_voltage 字段（> 0 = 比例式模式，
// 参考电压按 rail/3.3V 缩放）；cert T6 以 rail ±10% 变体验证行为不变。
#define AIC_MEMBRANE_MIN 0.0f
#define AIC_MEMBRANE_MAX 3.3f

// 运行期版本查询（审计 F9）：cert 启动时 dlsym 本符号校验，不符即拒测——
// v0.5 起 struct aic_neuron_cfg 追加字段破坏 ABI，旧 .so 必须按源码重编译。
AIC_EXPORT uint32_t aic_ss_specs_version(void);

#endif // AIC_HAL_H
