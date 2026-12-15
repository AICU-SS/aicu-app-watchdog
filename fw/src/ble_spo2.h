/*
 * ble_spo2.h - BLE 血氧测量（PLX Continuous Measurement）数据解析
 *
 * 职责：按 Bluetooth SIG Pulse Oximeter Service 1.0.1 规范解析特征 0x2A5E
 *       的值（通知）。与 ble_heart_data 同一条纪律——只解析"已经是该特征
 *       值"的字节流，判断某条 BLE 数据是不是 0x2A5E 是连接层（GATT 订阅）
 *       的职责，不在此猜。
 *
 * 数据源（2026-12-15 起）：自制 DIY 生命体征设备（ESP32 + MAX30102），
 *       规格见 doc/🔵-physical/01-硬件规格与协议.md §3.2 / §4.2。
 *
 * 0x2A5E 值布局：
 *   Byte 0  Flags：
 *     bit0 SpO2PR-Normal 存在       bit1 SpO2PR-Fast 存在
 *     bit2 SpO2PR-Slow 存在         bit3 Measurement Status 存在
 *     bit4 Device and Sensor Status 存在   bit5 Pulse Amplitude Index 存在
 *     bit6-7 保留
 *   之后按位序依次：SpO2PR-Normal / Fast / Slow（各 2×SFLOAT）
 *                  → Measurement Status（u16）→ Device and Sensor Status（u24）
 *                  → Pulse Amplitude Index（SFLOAT）
 *
 * SFLOAT（IEEE-11073 16-bit）：
 *   高 4 位有符号指数（-8..7），低 12 位有符号尾数（-2048..2047）
 *   值 = 尾数 × 10^指数；0x07FF=NaN，0x0800=NRes，0x07FE=+∞，0x0802=-∞
 */

#ifndef BLE_SPO2_H
#define BLE_SPO2_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "wd_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Measured SpO2 的合法上限。SIG 规范里上限未强制，各厂商步进不一
 * （0.1% 或 1%），解析后统一归一到百分比整数，避免同一份血氧在两台
 * 设备上差 10 倍。超出此范围视为畸形包，整包拒收。 */
#define BLE_SPO2_MAX_PERCENT 100

/* 判定"可用样本"的两个状态位（规范位序，见 §4.2） */
#define BLE_SPO2_MS_MEASUREMENT_UNAVAILABLE (1u << 8)
#define BLE_SPO2_MS_INVALID_DETECTED        (1u << 10)
#define BLE_SPO2_DS_LOW_PERFUSION           (1u << 5)
#define BLE_SPO2_DS_SENSOR_UNCONNECTED      (1u << 11)
#define BLE_SPO2_DS_SENSOR_DISPLACED        (1u << 13)

typedef struct {
    /* --- SpO2PR-Normal（bit0）：本仓唯一消费的观测对 --- */
    bool     has_normal;
    uint8_t  spo2_percent;        /* 归一到 0..100 的整数百分比            */
    uint16_t pulse_rate;          /* bpm                                   */

    /* --- 可选观测对：解析但不消费，供未来趋势分析 --- */
    bool     has_fast;
    uint8_t  spo2_fast;
    uint16_t pr_fast;
    bool     has_slow;
    uint8_t  spo2_slow;
    uint16_t pr_slow;

    /* --- 状态位 --- */
    bool     has_ms;
    uint16_t ms;                  /* Measurement Status 原始位域           */
    bool     has_ds;
    uint32_t ds;                  /* Device and Sensor Status 原始位域(24b) */

    bool     measurement_unavailable;  /* ms bit8                             */
    bool     invalid_detected;         /* ms bit10                            */
    bool     low_perfusion;            /* ds bit5                             */
    bool     sensor_unconnected;       /* ds bit11                            */
    bool     sensor_displaced;         /* ds bit13                            */

    /* 综合判定：contact_supported 恒为真（PLX 有传感器状态位即为支持），
     * 便于与 ble_hrm_t 的接触语义对齐。 */
    bool     contact_supported;
    bool     contact_detected;    /* ds 未置 unconnected/displaced        */

    /* 该样本是否可采信。false 时调用方必须产出带原因的记录，
     * 不得静默丢弃（静默丢弃 = 见证链无标记空窗，比错误数据更糟）。 */
    bool     usable;
} ble_spo2_t;

/* 解析一条 0x2A5E 值。
 *
 * 返回：
 *   WD_OK               解析成功（out 全部字段有效，usable 可能为 false）
 *   WD_ERR_INVALID_ARG  参数为空 / 长度不足构成最小合法包 / 声明存在某字段
 *                       但长度不够（截断、畸形）
 *   WD_ERR_VERSION_MISMATCH  SpO2 超出 0..BLE_SPO2_MAX_PERCENT（步进误用或脏包）
 *
 * 失败时 out 被清零——调用方不得使用部分解析结果。
 */
wd_status_t ble_spo2_parse(const uint8_t *data, size_t len, ble_spo2_t *out);

#ifdef __cplusplus
}
#endif

#endif /* BLE_SPO2_H */
