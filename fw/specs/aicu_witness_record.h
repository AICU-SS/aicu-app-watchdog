// specs/aicu_witness_record.h — AICU-SS 宪法 v0.9（见证内核记录层）
//
// 见证链（链式哈希 / append-only / 锚点恢复 / 双视图）不属于现有任一宪法原语
// （神经元=判决、突触=连接、HAL=入口），是新的规范域。本文件为其首规范：
// 「记录封套（envelope）」——数据产生瞬间就地封印的字节布局，使其可被链式哈希
// 串联、可被锚点恢复、可被归因到具体实现。
//
// 域中立硬约束：本文件仅定义「技术层封套骨架」（固定头 + 判决核状态字段布局
// + 算力归因 + 链式哈希布局 + 锚点），不定义任何应用域 payload 语义
// （一笔支付 / 一次心率判定代表什么）。payload 由各域参考实现自有。
//
// 与宪法解耦：本文件与 specs/ 现有神经元 / 突触 / HAL 契约零耦合；新增此章节
// 不改任何现有头文件，零回归风险（不影响 cert 7/7 / 单测 310/310 / 基线）。
//
// 来源：doc/AICU-SS-记录格式规范草案-方向A-2026-10-19.md §3 字段级定义升格。
// 修宪案：doc/AICU-SS-记录格式规范方向A升specs修宪案-2026-10-19.md
//
// 修订史：
//   v0.9（2026-10-19 方向 A 升 specs）：新增见证内核记录层（本文件）。
//   2026-11-15 补遗：impl_id 枚举增补 AIC_IMPL_VEHICLE=4（载具域归因键）。
//     纯枚举扩展，不改变封套字节布局 / 链式哈希输入域，零回归风险。
//     ⚠️ 载具域的"模式切换事件 / 硬开启事件 / EVT_MODE_SWITCH / EVT_ARM /
//        user_class / 复杂模式·简单模式"属**应用域 payload 语义**，按 v0.9
//        域中立硬约束**不进本文件**，由 aicu-app-cane-fw 代码仓自有定义
//        （见该仓 vehicle payload schema，按本封套封装）。

#ifndef AIC_WITNESS_RECORD_H
#define AIC_WITNESS_RECORD_H

#include <stdint.h>
#include "aicu_export.h"

// ---- 记录格式版本（封套 version 字段取值）----
#define AIC_RECORD_FORMAT_VERSION 1   // 本规范版本 = 1

// ---- 哈希算法占位 ----
// 雏形用 SHA-256（cane C6 已用 SHA-256 密钥化哈希模拟）；真机启用国密 SM3/SM2
// 签名后替换为合规算法（诚实声明：当前非真 SM2）。
#define AIC_RECORD_HASH_LEN        32 // SHA-256 / SM3 输出 32B
#define AIC_RECORD_BUILD_TAG_LEN   16 // impl_build_tag 长度
#define AIC_RECORD_CONFIG_HASH_LEN 8  // config_hash 截断长度

// ---- 时钟可信度枚举（clock_trust 字段；进入链式哈希）----
#define AIC_CLOCK_STALE   0 // 未校时
#define AIC_CLOCK_SYNCED  1 // 已校时窗内
#define AIC_CLOCK_DRIFTED 2 // 校时偏差超阈

// ---- 实现标识枚举（impl_id；精度链最小归因键之一）----
#define AIC_IMPL_SS_SIM        0 // ss-sim (ss_neuron.c)
#define AIC_IMPL_FIRMWARE      1 // firmware (neuron_lif.c)
#define AIC_IMPL_CANE_CLOUD    2 // cane 云端
#define AIC_IMPL_BIZFLOW_CLOUD 3 // bizflow 云端
#define AIC_IMPL_VEHICLE       4 // 盲杖×三轮车载具域（aicu-app-cane-fw 固件/仿真）
// 保留扩展位 5..255

// §3.1 固定头（链式哈希封套）——定长布局，append 时自动盖戳
struct aic_record_envelope {
    uint8_t  version;                          // 记录格式版本（= AIC_RECORD_FORMAT_VERSION）
    uint32_t seq;                              // 单调自增序号；续链判定之一
    uint64_t ts_uptime_ms;                     // 设备开机时长（单调，抗墙钟回拨）
    int64_t  ts_utc;                           // 墙钟 UTC 毫秒（校时后填，未校时置 0）
    uint8_t  clock_trust;                      // 时钟可信度（见枚举）；【进链式哈希】
    uint32_t len;                              // 本条记录总长（含头 + 状态 + 归因 + payload）
    uint8_t  prev_hash[AIC_RECORD_HASH_LEN];   // 上一条记录哈希（链首全 0）
    uint8_t  hash[AIC_RECORD_HASH_LEN];        // 本条哈希（见 §3.4 算法）
};
// 约束：seq 必须单调；prev_hash 必须等于链尾哈希；clock_trust 进入哈希输入（翻标记 = 断链）。

// §3.2 判决核内部状态字段（决策快照）——字段布局共享，是否填充各域自选
// 非神经元域（如支付）：本段整体置 0 长度 + spec_version=0 标记「非判决域记录」。
struct aic_neuron_state_snapshot {
    uint16_t spec_version;       // 产生该记录的宪法版本（AICU_SPEC_VERSION），年检精度链溯源
    float    membrane;           // 当前膜电位 (V)
    float    threshold;          // 发放阈值 (V)
    float    v_rest;             // 静息电位 (V)
    float    threshold_low;      // 机制 A 重新武装线 (V)
    float    reset_level;        // 复位值 (V)
    float    dt;                 // 离散步长 (s)
    float    tau;                // 膜时间常数 (s)
    float    refractory_period;  // 不应期 (s)
    float    rail_voltage;       // 供电轨 (V，比例式阈值免疫基准)
    int8_t   armed;              // 机制 A：1=已武装 0=未武装
    int16_t  refractory_left;    // 机制 B：剩余不应期步数
    int8_t   spiked;             // 上一步是否发放（观测）
    uint64_t seal_ts_uptime_ms;  // 状态快照对应 ts_uptime_ms
};

// §3.3 算力归因字段（compute attribution）
struct aic_compute_attribution {
    uint8_t impl_id;                                 // 实现标识（见枚举）
    char    impl_build_tag[AIC_RECORD_BUILD_TAG_LEN];// 实现构建标签（git short / 构建号）
    uint8_t config_hash[AIC_RECORD_CONFIG_HASH_LEN]; // 配置指纹（cfg 哈希截断）
};
// 约束：双实现（impl_id 0 vs 1）在同 config_hash 下应产出数学等价结果
// （AICU-SS 现有纪律：双 HAL 数学等价）；impl_id + config_hash 是精度链最小归因键。

// §3.5 锚点（anchor）——独立原子写区域（真机 FRAM；PC 雏形独立二进制模拟）
struct aic_record_anchor {
    uint64_t write_pointer;                       // 当前写指针
    uint8_t  chain_tail_hash[AIC_RECORD_HASH_LEN];// 链尾哈希
    uint32_t chain_tail_seq;                      // 链尾序号
};

// §3.4 链式哈希布局（chained hash）——算法占位，本文件只定义输入域与续链语义
// 哈希输入域：
//   H( prev_hash ‖ 固定头(version..len) ‖ 判决核状态段 ‖ 算力归因段 ‖ payload ‖ clock_trust )
//   clock_trust 显式入参，翻标记即断链。
// 续链判定（双实现共遵，同构 cane C5）：
//   prev_hash == 链尾哈希 且 seq == chain_tail_seq + 1；任一不符 → 断链。
// 断链语义：判为「污染」（可检测，append 异常）而非篡改；续链校验失败 verdict<0，
//   对账 / 年检终止绝不放行（对标 cane C5、bizflow T4 断链进 PENDING 绝不放行）。
// 恢复语义：掉电 = 进程被杀；重启只认锚点之后的记录；锚点之前视为已封印可信。
//   写到一半被杀 → 重启时该半条记录判污染而非篡改（与断链语义一致）。
//
// 注意：本文件不提供哈希函数实现（算法占位见上）；各实现须按上述输入域与续链
// 语义落地，保证跨实现对拍一致。跨实现若需对齐具体 padding / 字节序，以本文件
// 结构体布局为唯一基准（C 编译器自然对齐，单实现内部一致即可；跨实现对拍时由
// 序列化层按字段逐一写入字节流，避免结构体 padding 差异）。

#endif // AIC_WITNESS_RECORD_H
