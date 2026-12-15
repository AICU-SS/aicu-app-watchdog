/*
 * ble_heart_data.h - BLE 心率测量（Heart Rate Measurement）数据解析
 *
 * 职责：按 Bluetooth SIG Heart Rate Service 规范解析特征 0x2A37 的值
 *       （通知/读回）。S0-2 废弃原「取第一个落在 40-220 的字节当心率」的
 *       猜字节逻辑——那种逻辑会把厂商私有数据错当成心率，是假数据源。
 * 阶段：S0-2
 * 上游：Bluetooth SIG Heart Rate Service 1.0（0x2A37 flags 位布局，
 *      2026-10-18 经多源核实，见 html/x86-emu/algorithm_verification.md §2）；
 *      doc/🟠-decision/01-开发计划.md S0-2
 *
 * 0x2A37 值布局（本解析器的规范依据）：
 *   Byte 0  Flags：
 *     bit0 心率值宽度    0 = uint8，1 = uint16（小端）
 *     bit1 接触已检测    仅 bit2=1 时有效
 *     bit2 接触被支持    设备是否报告接触状态
 *     bit3 能量消耗存在  随后一个 uint16，单位 kJ
 *     bit4 RR 间期存在   随后整个剩余部分，成对 uint16，单位 1/1024 s
 *     bit5-7 保留        忽略（不断言为 0，现实设备有置位）
 *   之后按 flags 依次为：心率值 / 能量消耗 / RR 间期（若干）
 */

#ifndef BLE_HEART_DATA_H
#define BLE_HEART_DATA_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "wd_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 单包最多解析的 RR 间期个数。
 * 默认 MTU 下通知负载约 20 字节，最多 7 个；留 1 余量。 */
#define BLE_HRM_MAX_RR 8u

typedef struct {
    uint16_t heart_rate;         /* bpm                                   */
    bool     contact_supported;  /* flags bit2                            */
    bool     contact_detected;   /* flags bit1（仅 contact_supported 为真时有效）*/
    bool     has_energy;         /* flags bit3                            */
    uint16_t energy_expended;    /* kJ（has_energy 为真时有效）           */
    uint8_t  rr_count;           /* 实际解析出的 RR 间期个数              */
    bool     rr_truncated;       /* RR 个数超过 BLE_HRM_MAX_RR 被截断     */
    uint16_t rr_ms[BLE_HRM_MAX_RR]; /* 换算为毫秒（线上 1/1024 s，四舍五入）*/
} ble_hrm_t;

/* 解析一条 0x2A37 值。
 *
 * 返回：
 *   WD_OK              解析成功（out 全部字段有效）
 *   WD_ERR_INVALID_ARG 参数为空、长度不足构成最小合法包（flags+心率）、
 *                      或声明了某可选字段但长度不够（截断/畸形包）。
 *
 * 失败时 out 被清零——调用方不得使用部分解析结果。
 * 注意：本函数只解析"已经是 HRM 值"的字节流；判断某条 BLE 数据是否 HRM 值
 * 是连接层（GATT 订阅 0x2A37）的职责，不在此猜。
 */
wd_status_t ble_hrm_parse(const uint8_t *data, size_t len, ble_hrm_t *out);

#ifdef __cplusplus
}
#endif

#endif /* BLE_HEART_DATA_H */
