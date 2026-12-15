// aicu_bus_handler.h — 总线协议的纯函数工具（零 HTTP / 零平台依赖），纯 C99。
//
// 位置：主仓 impl/bus/ 是**母版**；消费方式同 crypto / seal（vendor 抄本）。
//
// 【本文件刻意不做什么】
//   不定义任何线路编码。specs/aicu_bus_protocol.h 与 doc/bus-protocol.md 只约束
//   **语义**（三张表 + 事件字段集合），编码由各 app 自选：
//     - tomato  : HTTP + JSON（局域网便利性）
//     - cane    : 二进制帧 'C''V' + seq/len + HMAC-SHA256 + CRC32 + S0-S4 状态机（安全边界）
//   把两者合成"统一协议"等于给 specs 加编码定义（修宪），且会把两种风险模型
//   硬拧在一起。所以这里只上升三件与编码无关的东西：
//
//   1) hex 编解码        —— 两边都在手写 for + snprintf("%02x")
//   2) 指令 token 归一     —— 把 "SET_MODE" / "1" / "0x01" 这类别名收敛成枚举
//   3) 事件 → JSON        —— 字段名/顺序由 bus-protocol.md 锁定，形状唯一
//
// 【为什么不给 cmd 提供"从整段 body 猜指令"的函数】
//   tomato 旧实现用 strstr 在整段 body 上找子串，顺序里 "ARM" 先于 "DISARM"，
//   而 "DISARM" 含子串 "ARM" —— DISARM 会被解析成 ARM（停用反射变成启用）。
//   本接口只接受**已切好的单个 token**，要求全等匹配，从根上消除这类误配。
#ifndef AICU_BUS_HANDLER_H
#define AICU_BUS_HANDLER_H

#include <stdint.h>
#include <stddef.h>

#include "aicu_bus_protocol.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ===== hex ===== */
/* 小写十六进制编码：out 需 (2*n + 1) 字节。返回写入字符数（不含 NUL）；缓冲不足返回 -1。 */
int aicu_bus_hex(const uint8_t *in, size_t n, char *out, size_t out_size);

/* 十六进制解码：接受大小写，长度必须为偶数。返回解出字节数；非法或缓冲不足返回 -1。 */
int aicu_bus_unhex(const char *in, size_t in_len, uint8_t *out, size_t out_size);

/* ===== 指令 token → 枚举（精确全等，不做子串匹配）=====
 * 接受的别名：
 *   "SET_MODE"      / "1" / "0x01" -> CMD_SET_MODE
 *   "SET_THRESHOLD" / "2" / "0x02" -> CMD_SET_THRESHOLD
 *   "ARM"           / "3" / "0x03" -> CMD_ARM
 *   "DISARM"        / "4" / "0x04" -> CMD_DISARM
 *   "PING"          / "5" / "0x05" -> CMD_PING
 * 返回 0 成功；-1 未知 token 或参数非法。 */
int aicu_bus_cmd_token(const char *tok, size_t tok_len, aicu_cmd_t *out);

/* 枚举 → 规范名（"SET_MODE" 等）。返回常量字符串；未知返回 NULL。 */
const char *aicu_bus_cmd_name(aicu_cmd_t cmd);

/* ===== 事件 → JSON =====
 * 与 doc/bus-protocol.md 的事件字段一致，键顺序固定：
 *   {"event":N,"source":N,"intensity":X.XXX,"device_ts":N,"sealed":true|false,"hash":"<hex64>"}
 * 返回写入字符数（不含 NUL）；缓冲不足返回 -1。
 * hash 全 0 时照样输出 64 个 '0'（不省略字段——字段集合固定是协议硬约束）。 */
int aicu_bus_evt_to_json(const aicu_evt_record_t *evt, char *out, size_t out_size);

#ifdef __cplusplus
}
#endif

#endif /* AICU_BUS_HANDLER_H */
