/*
 * tests/test_notify_port.c - 通知投递端口（重试状态机）
 *
 * 覆盖：
 *   N1 装载校验（seq=0 / level 越界 / 通道空 / 通道含未知位 / max_attempts=0 / NULL）
 *   N2 首试成功（1 次尝试即 DELIVERED，不排重试）
 *   N3 失败重试时序（200/400ms 退避、没到点不重试、次数上限到 FAILED）
 *   N4 时钟采信（now 回退不产生密集重试；同一 now 反复 poll 不重复发送）
 *   N5 终态幂等（DELIVERED / FAILED 之后 poll 不再调 send）
 *   N6 无发送器不假装送达（send==NULL → FAILED + INVALID_ARG）
 *   N7 送达 ≠ 应答（本模块不写链、不置 ACK：状态枚举里没有应答态）
 *
 * 构建与运行：
 *   cd fw && make test_notify_port   （或 make testrun 跑全套）
 *
 * 退出码：0 = 全部通过；1 = 有失败。
 */

#include <stdio.h>
#include <string.h>

#include "wd_notify_port.h"
#include "wd_session.h"   /* WD_SESSION_MAX_LEVEL（level 的合法上界） */

static int g_checks   = 0;
static int g_failures = 0;

#define CHECK(cond)                                                         \
    do {                                                                    \
        g_checks++;                                                         \
        if (!(cond)) {                                                      \
            g_failures++;                                                   \
            printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);        \
        }                                                                   \
    } while (0)

/* ---- 假发送器：按脚本返回码，记录调用时序 ---- */
typedef struct {
    const int *plan;   /* 每次调用的返回码 */
    size_t      plan_n;
    size_t      calls;
    uint32_t    seen_ts[16];
    uint8_t     seen_attempt[16];
    uint32_t    seen_seq[16];
} fake_send_t;

static int fake_send(void *ctx, const wd_notify_msg_t *msg, uint8_t attempt)
{
    fake_send_t *f = (fake_send_t *)ctx;
    int rc = 0;

    if (f == NULL) {
        return -1;
    }
    if (f->calls < f->plan_n) {
        rc = f->plan[f->calls];
    }
    if (f->calls < 16u) {
        f->seen_ts[f->calls]      = msg->sent_ts;
        f->seen_attempt[f->calls] = attempt;
        f->seen_seq[f->calls]     = msg->notify_seq;
    }
    f->calls++;
    return rc;
}

static wd_notify_msg_t mk_msg(void)
{
    wd_notify_msg_t m;
    memset(&m, 0, sizeof(m));
    m.notify_seq   = 22u;
    m.level        = 2u;
    m.channel_mask = 0x07u;
    m.sent_ts      = 1755000123u;
    return m;
}

/* ---- N1 装载校验 ---- */
static void test_start_guards(void)
{
    wd_notify_port_t  port;
    wd_notify_policy_t pol;
    wd_notify_msg_t    msg = mk_msg();

    wd_notify_policy_default(&pol);
    CHECK(pol.max_attempts == 3u);
    CHECK(pol.backoff_ms == 200u);
    CHECK(pol.timeout_ms == 5000u);

    CHECK(wd_notify_start(NULL, &pol, &msg, 0u) == WD_ERR_INVALID_ARG);
    CHECK(wd_notify_start(&port, NULL, &msg, 0u) == WD_ERR_INVALID_ARG);
    CHECK(wd_notify_start(&port, &pol, NULL, 0u) == WD_ERR_INVALID_ARG);

    /* 好路径：装载后立即 SENDING、attempts=0、首试时刻 = now */
    CHECK(wd_notify_start(&port, &pol, &msg, 1000u) == WD_OK);
    CHECK(port.state == WD_NT_SENDING);
    CHECK(port.attempts == 0u);
    CHECK(port.next_try_ms == 1000u);
    CHECK(port.msg.notify_seq == 22u);

    /* seq=0：没有配对键，应答无从配对 */
    msg.notify_seq = 0u;
    CHECK(wd_notify_start(&port, &pol, &msg, 0u) == WD_ERR_INVALID_ARG);
    msg.notify_seq = 22u;

    /* level 越界（0 不是业务级；> MAX 不存在） */
    msg.level = 0u;
    CHECK(wd_notify_start(&port, &pol, &msg, 0u) == WD_ERR_INVALID_ARG);
    msg.level = (uint8_t)(WD_SESSION_MAX_LEVEL + 1u);
    CHECK(wd_notify_start(&port, &pol, &msg, 0u) == WD_ERR_INVALID_ARG);
    msg.level = 2u;

    /* 通道：空掩码 / 未知位都不许「尽力而为」 */
    msg.channel_mask = 0u;
    CHECK(wd_notify_start(&port, &pol, &msg, 0u) == WD_ERR_INVALID_ARG);
    msg.channel_mask = 0x08u;
    CHECK(wd_notify_start(&port, &pol, &msg, 0u) == WD_ERR_INVALID_ARG);
    msg.channel_mask = 0x07u;

    /* max_attempts=0 = 永不投递，是配置错误 */
    pol.max_attempts = 0u;
    CHECK(wd_notify_start(&port, &pol, &msg, 0u) == WD_ERR_INVALID_ARG);
}

/* ---- N2/N3 成功与重试时序 ---- */
static void test_retry_timing(void)
{
    static const int fail2[] = { -7, -7, 0 };       /* 两次失败后成功 */
    static const int allfail[] = { -1, -2, -3, -4 }; /* 全失败         */
    wd_notify_port_t   port;
    wd_notify_policy_t pol;
    wd_notify_msg_t    msg = mk_msg();
    fake_send_t        f;

    wd_notify_policy_default(&pol);

    /* 首试即成功：只调一次，不排重试 */
    memset(&f, 0, sizeof(f));
    f.plan = NULL;
    f.plan_n = 0u; /* 默认返回 0 */
    CHECK(wd_notify_start(&port, &pol, &msg, 1000u) == WD_OK);
    CHECK(wd_notify_poll(&port, 1000u, fake_send, &f) == WD_NT_DELIVERED);
    CHECK(f.calls == 1u);
    CHECK(f.seen_attempt[0] == 1u);
    CHECK(f.seen_seq[0] == 22u);
    CHECK(f.seen_ts[0] == 1755000123u);

    /* 两次失败后成功：200 → 400 退避，第 3 次尝试成功 */
    memset(&f, 0, sizeof(f));
    f.plan = fail2;
    f.plan_n = 3u;
    CHECK(wd_notify_start(&port, &pol, &msg, 0u) == WD_OK);
    CHECK(wd_notify_poll(&port, 0u, fake_send, &f) == WD_NT_SENDING);
    CHECK(port.attempts == 1u);
    CHECK(port.last_err == -7);
    CHECK(port.next_try_ms == 200u);           /* 首次退避 200ms */
    /* 差 1ms：不重试 */
    CHECK(wd_notify_poll(&port, 199u, fake_send, &f) == WD_NT_SENDING);
    CHECK(f.calls == 1u);
    /* 到点：第 2 次，再失败 → 退避翻倍到 400 */
    CHECK(wd_notify_poll(&port, 200u, fake_send, &f) == WD_NT_SENDING);
    CHECK(f.calls == 2u);
    CHECK(f.seen_attempt[1] == 2u);
    CHECK(port.next_try_ms == 600u);
    /* 第 3 次成功 */
    CHECK(wd_notify_poll(&port, 600u, fake_send, &f) == WD_NT_DELIVERED);
    CHECK(f.calls == 3u);
    CHECK(f.seen_attempt[2] == 3u);
    CHECK(port.last_err == 0);                  /* 成功即清错 */

    /* 全失败：3 次用尽 → FAILED，last_err 停在最后一次 */
    memset(&f, 0, sizeof(f));
    f.plan = allfail;
    f.plan_n = 4u;
    CHECK(wd_notify_start(&port, &pol, &msg, 0u) == WD_OK);
    CHECK(wd_notify_poll(&port, 0u, fake_send, &f) == WD_NT_SENDING);
    CHECK(wd_notify_poll(&port, 200u, fake_send, &f) == WD_NT_SENDING);
    CHECK(wd_notify_poll(&port, 600u, fake_send, &f) == WD_NT_FAILED);
    CHECK(f.calls == 3u);
    CHECK(port.attempts == 3u);
    CHECK(port.last_err == -3);

    /* max_attempts=1：首试失败即 FAILED（不排任何重试） */
    pol.max_attempts = 1u;
    memset(&f, 0, sizeof(f));
    f.plan = allfail;
    f.plan_n = 4u;
    CHECK(wd_notify_start(&port, &pol, &msg, 0u) == WD_OK);
    CHECK(wd_notify_poll(&port, 0u, fake_send, &f) == WD_NT_FAILED);
    CHECK(f.calls == 1u);
    wd_notify_policy_default(&pol);
}

/* ---- N4 时钟采信 + N5 终态幂等 ---- */
static void test_clock_and_idempotence(void)
{
    static const int allfail[] = { -1, -1, -1 };
    wd_notify_port_t   port;
    wd_notify_policy_t pol;
    wd_notify_msg_t    msg = mk_msg();
    fake_send_t        f;

    wd_notify_policy_default(&pol);

    /* 同一 now 反复 poll：只有第一次真的发（不因循环快转而刷请求） */
    memset(&f, 0, sizeof(f));
    f.plan = allfail;
    f.plan_n = 3u;
    CHECK(wd_notify_start(&port, &pol, &msg, 5000u) == WD_OK);
    CHECK(wd_notify_poll(&port, 5000u, fake_send, &f) == WD_NT_SENDING);
    CHECK(wd_notify_poll(&port, 5000u, fake_send, &f) == WD_NT_SENDING);
    CHECK(wd_notify_poll(&port, 5000u, fake_send, &f) == WD_NT_SENDING);
    CHECK(f.calls == 1u);

    /* now 回退（设备时钟被校回）：当作「还没到点」，绝不因回退而重试 */
    CHECK(wd_notify_poll(&port, 1u, fake_send, &f) == WD_NT_SENDING);
    CHECK(f.calls == 1u);
    /* 回到正轨后按原退避继续 */
    CHECK(wd_notify_poll(&port, 5200u, fake_send, &f) == WD_NT_SENDING);
    CHECK(f.calls == 2u);

    /* 终态幂等：走完 FAILED 后，再 poll 任意多次都不再发 */
    CHECK(wd_notify_poll(&port, 9000u, fake_send, &f) == WD_NT_FAILED);
    CHECK(f.calls == 3u);
    CHECK(wd_notify_poll(&port, 20000u, fake_send, &f) == WD_NT_FAILED);
    CHECK(wd_notify_poll(&port, 0u, fake_send, &f) == WD_NT_FAILED);
    CHECK(f.calls == 3u);
    CHECK(wd_notify_state(&port) == WD_NT_FAILED);

    /* DELIVERED 之后同理：不重复投递（重复 = 家属被骚扰两次） */
    memset(&f, 0, sizeof(f));
    f.plan = NULL;
    f.plan_n = 0u;
    CHECK(wd_notify_start(&port, &pol, &msg, 0u) == WD_OK);
    CHECK(wd_notify_poll(&port, 0u, fake_send, &f) == WD_NT_DELIVERED);
    CHECK(wd_notify_poll(&port, 99999u, fake_send, &f) == WD_NT_DELIVERED);
    CHECK(f.calls == 1u);
    CHECK(wd_notify_state(&port) == WD_NT_DELIVERED);
}

/* ---- N6 无发送器 / NULL 端口 ---- */
static void test_missing_sender(void)
{
    wd_notify_port_t   port;
    wd_notify_policy_t pol;
    wd_notify_msg_t    msg = mk_msg();

    wd_notify_policy_default(&pol);
    CHECK(wd_notify_poll(NULL, 0u, NULL, NULL) == WD_NT_FAILED);
    CHECK(wd_notify_state(NULL) == WD_NT_FAILED);

    CHECK(wd_notify_start(&port, &pol, &msg, 0u) == WD_OK);
    /* 没有发送器：判 FAILED 并记 INVALID_ARG，绝不假装送达 */
    CHECK(wd_notify_poll(&port, 0u, NULL, NULL) == WD_NT_FAILED);
    CHECK(port.last_err == WD_ERR_INVALID_ARG);
    CHECK(port.attempts == 0u);
}

/* ---- N7 语义边界：投递层没有「应答」这个状态 ---- */
static void test_no_ack_semantics(void)
{
    /* 状态枚举只有 IDLE/SENDING/DELIVERED/FAILED——没有 ACK/ANSWERED。
     * 这是刻意的：送达是传输事实，应答是责任事实，两者不能同域。 */
    CHECK((int)WD_NT_IDLE == 0);
    CHECK((int)WD_NT_SENDING == 1);
    CHECK((int)WD_NT_DELIVERED == 2);
    CHECK((int)WD_NT_FAILED == 3);
    /* 头文件不引用任何链/记录 API（无入链可能）：本模块只 include 类型与枚举 */
}

int main(void)
{
    printf("=== 通知投递端口（wd_notify_port）===\n");
    test_start_guards();
    test_retry_timing();
    test_clock_and_idempotence();
    test_missing_sender();
    test_no_ack_semantics();
    printf("=== 结果: %d checks, %d failures ===\n", g_checks, g_failures);
    return (g_failures == 0) ? 0 : 1;
}
