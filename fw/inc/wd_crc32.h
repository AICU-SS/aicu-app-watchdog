/*
 * wd_crc32.h - 自包含 CRC-32（IEEE 802.3，反射式）
 *
 * 职责：帧（wd_frame_hdr_t.crc32）与锚点（wd_anchor_t.crc32）的自校验。
 *       检测介质位翻转/写一半，不承担防篡改（防篡改是链式哈希的职责）。
 *
 * 为什么不用查表 ROM 常量：256 项字面量表属"凭记忆写常量"高风险区，
 * 本实现运行时建表（首次调用），并用经典检查值 0xCBF43926（"123456789"）
 * 在测试中锁定——表错一位即失配。
 *
 * 阶段：S1-2/S1-3 基础设施（wd_dwregion / wd_anchor 依赖）
 * 上游：doc/🟠-decision/01-开发计划.md S1（帧格式 CRC32 字段）
 */
#ifndef WD_CRC32_H
#define WD_CRC32_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 一次性计算 CRC-32（data 为 NULL 且 len>0 返回 0，由调用方判参数） */
uint32_t wd_crc32(const void *data, size_t len);

#ifdef __cplusplus
}
#endif

#endif /* WD_CRC32_H */
