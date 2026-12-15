/*
 * wd_notify_port.h - 通知投递端口（传输层重试策略）
 *
 * 职责：把「一条已入链的通知」投递到外部通道（App / SMS / 呼叫网关），
 *       并给出确定性的重试与终态判定。
 * 阶段：S1-N1 补件（2026-12-15，治理轮后第一个功能缺口）
 * 计划：doc/🟠-decision/01-开发计划.md N1（升级阶梯的动作面）
 *
 * ⚠️ 语义铁律（读实现前先读这三条）：
 *   ① **送达 ≠ 应答**。DELIVERED 只表示「通道收下了这条通知」，例如网关回了
 *      2xx。应答（ACK）表示「有人看到了并承担处理」，是责任事实，只能由人/其
 *      代理产生，走 wd_session_ack 入链。本模块**永不**产生 ACK、永不写链。
 *   ② **本模块零平台依赖**。真正的 HTTP/BLE/AT 指令由调用方注入 send 回调；
 *      这里只有重试状态机，因此可在 x86 上完整测试。
 *   ③ **失败是事实，不许静默**。到达 FAILED 后必须由调用方处置（换通道 /
 *      降级 / 上报）；本模块只负责把「试了几次、最后错什么」如实交回。
 *
 * 与 wd_escalate 的分工：后者决定「该不该发、发到哪一级」（政策），
 * 本模块只决定「这一次发出去没有」（传输）。政策与传输分开，才能各自单测。
 */
#ifndef WD_NOTIFY_PORT_H
#define WD_NOTIFY_PORT_H

#include <stddef.h>
#include <stdint.h>

#include "wd_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 投递策略（可整体替换，结构不变） */
typedef struct {
    uint8_t  max_attempts; /* 总尝试次数上限，含首试；0 视为非法      */
    uint16_t backoff_ms;   /* 首次重试等待；之后每轮 ×2（1,2,4,...）  */
    uint32_t timeout_ms;   /* 单次投递超时预算，交由 send 回调执行    */
} wd_notify_policy_t;

/* 投递任务（= 一条 NOTIFY 记录的动作面快照，不含明文身份） */
typedef struct {
    uint32_t notify_seq;   /* 该通知在链上的 seq（应答配对键）        */
    uint8_t  level;        /* 触发级 1..WD_SESSION_MAX_LEVEL          */
    uint8_t  channel_mask; /* 本级要动的通道：WD_ESC_CHANNEL_* 位或   */
    uint32_t sent_ts;      /* 通知入链时刻（秒）                      */
} wd_notify_msg_t;

typedef enum {
    WD_NT_IDLE      = 0, /* 未装载任务                             */
    WD_NT_SENDING   = 1, /* 在途（可能正在等下一次重试）           */
    WD_NT_DELIVERED = 2, /* 通道已收下（**不是**有人应答）         */
    WD_NT_FAILED    = 3, /* 用尽尝试仍失败——调用方必须处置        */
} wd_nt_state_t;

/* 发送回调：返回 0 = 通道已收下；非 0 = 失败（负值可作分类码，原样记入 last_err）。
 * ctx 由调用方提供（socket / 串口句柄 / 测试桩）。 */
typedef int (*wd_notify_send_fn)(void *ctx, const wd_notify_msg_t *msg,
                                uint8_t attempt);

typedef struct {
    wd_notify_policy_t policy;
    wd_notify_msg_t    msg;
    wd_nt_state_t      state;
    uint8_t            attempts;    /* 已尝试次数（含正在进行的那次）   */
    uint32_t           next_try_ms; /* 下次可试的时刻（单调毫秒）       */
    int                last_err;    /* 最近一次失败返回码（0 = 无）     */
} wd_notify_port_t;

/* 默认策略：3 次尝试、首次退避 200ms（→ 200/400ms）、单次超时 5s。
 * 3 次的选择：1 Hz 采样下最坏 600ms 内结束，不压住主循环，也不至于一次抖动就放弃。 */
void wd_notify_policy_default(wd_notify_policy_t *p);

/* 装载任务。校验：msg 非空、notify_seq != 0、level ∈ [1, WD_SESSION_MAX_LEVEL]、
 * channel_mask 非 0 且只含已知通道位；policy.max_attempts >= 1。
 * 通过则 state = SENDING、attempts = 0、next_try_ms = now_ms（首试立即）。 */
wd_status_t wd_notify_start(wd_notify_port_t *port,
                            const wd_notify_policy_t *policy,
                            const wd_notify_msg_t *msg, uint32_t now_ms);

/* 推进一次。返回值即当前状态（幂等：终态反复调用不变）。
 *   - 非 SENDING → 原样返回，不调用 send
 *   - now_ms < next_try_ms → 返回 SENDING（没到点，不重试——网络失败后的
 *     密集重试只会把对端打挂）
 *   - 调用 send：0 → DELIVERED；非 0 → attempts 未满则退避重排，满了则 FAILED
 * send 为 NULL 视为参数错误（返回 FAILED 并记 last_err），绝不假装送达。 */
wd_nt_state_t wd_notify_poll(wd_notify_port_t *port, uint32_t now_ms,
                             wd_notify_send_fn send, void *ctx);

/* 只读状态（便于上板主循环与测试断言） */
wd_nt_state_t wd_notify_state(const wd_notify_port_t *port);

#ifdef __cplusplus
}
#endif

#endif /* WD_NOTIFY_PORT_H */
