/*
 * wd_notify_port.c - 通知投递端口（重试状态机）
 *
 * 状态: 已实现（x86 测试见 fw/tests/test_notify_port.c）
 * 计划: doc/🟠-decision/01-开发计划.md N1（动作面）
 *
 * 语义见头注释三条铁律，此处只记实现口径：
 *   - 退避序列：backoff_ms × 2^(attempts-1)，attempts 从 1 起 → 200 / 400 / 800…
 *   - 时间基准是调用方给的单调毫秒（now_ms）；本模块不读时钟，故可在测试里
 *     任意快进，也不受设备时钟回退影响。
 *   - 终态一经到达不再改变：DELIVERED 不会因后续 poll 变回 SENDING（同一条
 *     通知不重复投递；重复投递 = 家属被骚扰两次）。
 */

#include "wd_notify_port.h"

#include <string.h>

#include "wd_escalate.h"   /* WD_ESC_CHANNEL_* 已知通道位 */
#include "wd_session.h"    /* WD_SESSION_MAX_LEVEL        */

/* 已知通道位集合（与 wd_escalate.c 同口径） */
#define WD_NT_KNOWN_CHANNELS                                                \
    ((uint8_t)(WD_ESC_CHANNEL_APP | WD_ESC_CHANNEL_SMS | WD_ESC_CHANNEL_CALL))

void wd_notify_policy_default(wd_notify_policy_t *p)
{
    if (p == NULL) {
        return;
    }
    p->max_attempts = 3u;
    p->backoff_ms   = 200u;
    p->timeout_ms   = 5000u;
}

wd_status_t wd_notify_start(wd_notify_port_t *port,
                            const wd_notify_policy_t *policy,
                            const wd_notify_msg_t *msg, uint32_t now_ms)
{
    if (port == NULL || policy == NULL || msg == NULL) {
        return WD_ERR_INVALID_ARG;
    }
    if (policy->max_attempts < 1u) {
        return WD_ERR_INVALID_ARG; /* 0 次尝试 = 永不投递，是配置错误 */
    }
    if (msg->notify_seq == 0u) {
        return WD_ERR_INVALID_ARG; /* 没有配对键的通知无法被应答 */
    }
    if (msg->level < 1u || msg->level > (uint8_t)WD_SESSION_MAX_LEVEL) {
        return WD_ERR_INVALID_ARG;
    }
    if (msg->channel_mask == 0u ||
        (msg->channel_mask & (uint8_t)~WD_NT_KNOWN_CHANNELS) != 0u) {
        return WD_ERR_INVALID_ARG; /* 未知通道位不许「尽力而为」地发 */
    }

    memset(port, 0, sizeof(*port));
    port->policy      = *policy;
    port->msg         = *msg;
    port->state       = WD_NT_SENDING;
    port->attempts    = 0u;
    port->next_try_ms = now_ms; /* 首试立即 */
    port->last_err    = 0;
    return WD_OK;
}

wd_nt_state_t wd_notify_poll(wd_notify_port_t *port, uint32_t now_ms,
                             wd_notify_send_fn send, void *ctx)
{
    int rc;

    if (port == NULL) {
        return WD_NT_FAILED;
    }
    if (port->state != WD_NT_SENDING) {
        return port->state; /* 终态幂等：不重投、不复活 */
    }
    if (send == NULL) {
        /* 没有发送器不是「送达」，是配置缺陷：直接判失败，绝不乐观 */
        port->state    = WD_NT_FAILED;
        port->last_err = WD_ERR_INVALID_ARG;
        return port->state;
    }
    if (now_ms < port->next_try_ms) {
        return port->state; /* 没到点：等，不做密集重试 */
    }

    port->attempts++;
    rc = send(ctx, &port->msg, port->attempts);

    if (rc == 0) {
        port->state    = WD_NT_DELIVERED;
        port->last_err = 0;
        return port->state;
    }

    port->last_err = rc;
    if (port->attempts >= port->policy.max_attempts) {
        port->state = WD_NT_FAILED;
        return port->state;
    }

    /* 退避：backoff × 2^(attempts-1)，attempts 已含本次失败 */
    {
        uint32_t wait = (uint32_t)port->policy.backoff_ms;
        uint8_t  i;
        for (i = 1u; i < port->attempts; i++) {
            wait *= 2u; /* 次数有限（max_attempts <= 255），不会长时间溢出 */
        }
        port->next_try_ms = now_ms + wait;
    }
    return port->state;
}

wd_nt_state_t wd_notify_state(const wd_notify_port_t *port)
{
    if (port == NULL) {
        return WD_NT_FAILED;
    }
    return port->state;
}
