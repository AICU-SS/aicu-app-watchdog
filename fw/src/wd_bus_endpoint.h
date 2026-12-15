/*
 * wd_bus_endpoint.h - watchdog 域总线 endpoint（固件侧薄桥接层）
 *
 * 定位：把「一行文本指令」翻译成 watchdog 判决层调用，并把结果拼成 JSON。
 *       本层**不含**协议编码、**不含**存储语义，只做 switch(cmd) 与 JSON 拼装。
 *
 * 🔒 四层分离（铁律，改本文件前必须读懂；层级混淆是本仓已记录过的坑）
 *   ① transport  传输层：BLE GATT / USB CDC / 将来 HTTP —— **各 app 自选，不上升**
 *   ② handler    主仓 impl/bus/：hex / unhex + cmd_token（精确全等）+ evt_to_json
 *                —— 纯函数，零协议假设、零存储语义，vendor 抄本在 src/aicu_bus_handler.c
 *   ③ bridge     **本文件**：switch(cmd) → watchdog 域接口（wd_session_ack /
 *                wd_session_reclaim / 状态查询）—— app 特有，不上升主仓
 *   ④ vbus       存储语义总线 wd_vbus：唯一写入口 + 降级只读 + 两阶段验证
 *                —— **完全保留**，本层只通过 wd_session（它内部持有 vbus）间接下探，
 *                   绝不替换 wd_vbus，也不绕过它直接写介质
 *
 *   一句话：bridge 调 vbus 的 seal，**不是**替换 vbus；
 *           handler 是协议工具，**不是**存储层。这两句读反了就会写出「用 JSON 层
 *           替掉唯一写入口」或「用单槽后端替掉双槽掉电保护」的历史级事故。
 *
 * 指令集（watchdog 本地表，非总线协议五条运营指令）
 *   总线协议（specs/aicu_bus_protocol.h）定义的是 cane/tomato 的运营指令
 *   （SET_MODE / SET_THRESHOLD / ARM / DISARM / PING）。watchdog 没有「布防」语义，
 *   有的是「看护会话」语义，硬套五条会逼着改协议枚举（修宪）。故本层自带一张
 *   **本地指令表**，只借用 handler 的 hex/cmd_token 两件纯函数：
 *
 *     PING                        → 设备摘要（等同总线 PING 的语义位）
 *     STATUS                      → 会话统计（seq / 各类记录数 / 降级位）
 *     ACK <hash-hex64> <method>   → 应答待应答通知（wd_session_ack）
 *     RECLAIM <upto_seq>          → 运维回收，降级只读的唯一自愈出口
 *
 * 阶段：治理轮（2026-12-15）新增；S3 服务口的固件侧前置
 * 上游：app-governance-plan.md Part VI 2.10；aicu-app-cane fw/src/cane_bus_endpoint.h
 */
#ifndef WD_BUS_ENDPOINT_H
#define WD_BUS_ENDPOINT_H

#include <stddef.h>
#include <stdint.h>

#include "aicu_bus_handler.h"   /* 主仓 impl/bus 抄本：hex / unhex / cmd_token */
#include "aicu_bus_protocol.h"  /* CMD_* 枚举（specs 抄本） */
#include "wd_session.h"         /* 域接口：ack / reclaim / get_info */

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    wd_session_t *session;      /* 域判决层：唯一住链路径（本层不直接碰 vbus） */
    uint32_t      device_ts_ms; /* 设备端单调时钟（毫秒），用于 ACK 记录时间戳 */
} wd_bus_ctx_t;

/* 初始化：绑定会话（session 非空，生命周期长于 ctx） */
void wd_bus_init(wd_bus_ctx_t *ctx, wd_session_t *session);

/* 处理一行指令（body 不含结尾换行亦可）。
 * out/out_size：响应 JSON 缓冲；返回写入字符数（不含 NUL）。
 * 返回值：>=0 成功（=写入字符数）；-1 参数/解析错误；-2 域执行失败。 */
int wd_bus_handle_cmd(wd_bus_ctx_t *ctx, const char *body, size_t body_len,
                      char *out, size_t out_size);

/* PING：设备摘要 JSON；返回字符数，-1 参数错 */
int wd_bus_ping(wd_bus_ctx_t *ctx, char *out, size_t out_size);

/* STATUS：会话统计 JSON；返回字符数，-1 参数错 */
int wd_bus_status(wd_bus_ctx_t *ctx, char *out, size_t out_size);

#ifdef __cplusplus
}
#endif

#endif /* WD_BUS_ENDPOINT_H */
