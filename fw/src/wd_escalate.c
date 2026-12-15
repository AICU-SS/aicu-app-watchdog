/*
 * wd_escalate.c - 升级阶梯（N1）
 *
 * 状态: 已实现（x86 测试见 fw/tests/test_s1_escalate.c）
 * 计划: doc/🟠-decision/01-开发计划.md N1
 *
 * 默认表的两级（逐级收紧，L2 相对 L1）：
 *   L1 通知：alarm>=1、持续>=6 帧、APP|SMS、等应答 120s
 *   L2 呼叫：alarm>=2、持续>=3 帧、APP|SMS|CALL、等应答 60s
 * 「收紧」= 触发更快（持续帧门限更低）+ 升级更急（超时更短）+
 * 通道更重——越严重越不需要等、越没有耐心等。调参只换表不改码。
 *
 * ⚠️ below_frames 门限的可取值上界由判决核决定，不是随便写（2026-12-15 重定）：
 *   ① 硬上界：wd_physic_update 在 φ<threshold 时累加 below_frames，
 *      而 wd_physic_judge 一遇 below_frames >= release_frames(默认 10) 就
 *      清零并强行归 0 级 → below_frames 实际只能观测到 0..9，
 *      **任何 >=10 的门限都永不可达**（原默认表 L1=20 即踩此坑）；
 *   ② 高级额外上界：低于阈值期间积分每帧 ×integral_decay(0.9)，
 *      而 L2 还要求 alarm>=2（integral > danger_thr=25）。从积分上限
 *      integral_max=50 起步，50·0.9^n > 25 只在 n≤6 时成立
 *      → L2 的 below_frames 必须 ≤6 才可能同时满足两条。
 *   取 L1=6 / L2=3：L1 需起始积分 > 10/0.9^6 ≈ 19.3，L2 需 > 25/0.9^3 ≈ 34.3，
 *   在默认参数下都有余量；两级门限比 2:1，保留「越严重越不等」的形。
 *   可达性由 tests/test_s1_escalate.c E1 的常量断言 + E0 的端到端波形锁定。
 */

#include "wd_escalate.h"

#include <string.h>

/* ---- 线格式偏移（改布局即格式断裂，当前无版本域：定长小负载由
 * 记录层版本 + 记录 CRC 兜底，升级时递增 WD_RECORD_VERSION 整体拒载）---- */
#define OFF_NOTIFY_SEQ     0u
#define OFF_NOTIFY_LEVEL   4u
#define OFF_NOTIFY_CHAN    5u
#define OFF_NOTIFY_RSVD    6u
#define OFF_NOTIFY_HASH    8u
#define OFF_NOTIFY_TS      40u

#define OFF_ACK_SEQ        0u
#define OFF_ACK_TS         4u
#define OFF_ACK_HASH       8u
#define OFF_ACK_METHOD     40u
#define OFF_ACK_RSVD       42u

_Static_assert(WD_ESC_NOTIFY_SIZE == 44u, "notify size drifted");
_Static_assert(WD_ESC_ACK_SIZE == 44u, "ack size drifted");
_Static_assert(OFF_NOTIFY_TS + 4u == WD_ESC_NOTIFY_SIZE, "notify tail");
_Static_assert(OFF_ACK_RSVD + 2u == WD_ESC_ACK_SIZE, "ack tail");

/* 已知通道/应答方式位集合（两者同域） */
#define WD_ESC_KNOWN_BITS                                                   \
    ((uint8_t)(WD_ESC_CHANNEL_APP | WD_ESC_CHANNEL_SMS | WD_ESC_CHANNEL_CALL))

static void put_u32(uint8_t *b, uint32_t v)
{
    b[0] = (uint8_t)(v & 0xFFu);
    b[1] = (uint8_t)((v >> 8) & 0xFFu);
    b[2] = (uint8_t)((v >> 16) & 0xFFu);
    b[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static uint32_t get_u32(const uint8_t *b)
{
    return (uint32_t)b[0] | ((uint32_t)b[1] << 8) |
           ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
}

static void put_u16(uint8_t *b, uint16_t v)
{
    b[0] = (uint8_t)(v & 0xFFu);
    b[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static uint16_t get_u16(const uint8_t *b)
{
    return (uint16_t)((uint16_t)b[0] | ((uint16_t)b[1] << 8));
}

/* -------------------------------------------------------------------------
 * 判据表
 * ---------------------------------------------------------------------- */
static const wd_esc_step_t k_default_table[] = {
    /* level, min_alarm, below_frames, channel_mask,        ack_timeout_s */
    { 1u,    1u,         6u,          WD_ESC_CHANNEL_APP | WD_ESC_CHANNEL_SMS, 120u },
    { 2u,    2u,         3u,          WD_ESC_CHANNEL_APP | WD_ESC_CHANNEL_SMS |
                                     WD_ESC_CHANNEL_CALL,                     60u },
};

size_t wd_esc_default_table(const wd_esc_step_t **table)
{
    if (table != NULL) {
        *table = k_default_table;
    }
    return sizeof(k_default_table) / sizeof(k_default_table[0]);
}

wd_status_t wd_esc_evaluate(const wd_esc_step_t *table, size_t table_len,
                            uint8_t alarm_level, uint16_t below_frames,
                            wd_esc_step_t *out_step)
{
    const wd_esc_step_t *best = NULL;
    size_t i;

    if (table == NULL && table_len > 0) {
        return WD_ERR_INVALID_ARG;
    }
    for (i = 0; i < table_len; i++) {
        const wd_esc_step_t *s = &table[i];

        if (s->level == 0u) {
            continue; /* 0 级 = 不升级，不是业务级 */
        }
        if (alarm_level >= s->min_alarm &&
            below_frames >= s->below_frames) {
            if (best == NULL || s->level > best->level) {
                best = s; /* 取匹配集中最高级，与数组顺序解耦 */
            }
        }
    }
    if (out_step != NULL) {
        if (best != NULL) {
            *out_step = *best;
        } else {
            memset(out_step, 0, sizeof(*out_step));
        }
    }
    return WD_OK;
}

int wd_esc_ack_overdue(uint32_t sent_ts, uint32_t ack_timeout_s,
                       uint32_t now_ts)
{
    if (ack_timeout_s == 0u) {
        return 0; /* 本级不等应答 */
    }
    if (now_ts < sent_ts) {
        return 0; /* 时钟回退：保守判未超时，不制造误升级 */
    }
    return ((now_ts - sent_ts) >= ack_timeout_s) ? 1 : 0;
}

/* -------------------------------------------------------------------------
 * 通知/应答负载序列化
 * ---------------------------------------------------------------------- */
wd_status_t wd_esc_notify_build(const wd_esc_notify_t *n, uint8_t *out,
                                size_t out_size, size_t *out_len)
{
    if (n == NULL || out == NULL) {
        return WD_ERR_INVALID_ARG;
    }
    if (out_size < WD_ESC_NOTIFY_SIZE) {
        return WD_ERR_NO_SPACE;
    }
    if (n->notify_seq == 0u) {
        return WD_ERR_INVALID_ARG; /* 序号 0 = 未初始化，不入链 */
    }
    if (n->level == 0u) {
        return WD_ERR_INVALID_ARG; /* 0 级不是通知，是不升级 */
    }
    if (n->channel_mask == 0u) {
        return WD_ERR_INVALID_ARG; /* 没有通道的通知是空转，拒载 */
    }

    memset(out, 0, WD_ESC_NOTIFY_SIZE);
    put_u32(out + OFF_NOTIFY_SEQ, n->notify_seq);
    out[OFF_NOTIFY_LEVEL] = n->level;
    out[OFF_NOTIFY_CHAN] = n->channel_mask;
    /* OFF_NOTIFY_RSVD 保持 0 */
    memcpy(out + OFF_NOTIFY_HASH, n->target_hash, WD_HASH_LEN);
    put_u32(out + OFF_NOTIFY_TS, n->sent_ts);
    if (out_len != NULL) {
        *out_len = WD_ESC_NOTIFY_SIZE;
    }
    return WD_OK;
}

wd_status_t wd_esc_notify_parse(const uint8_t *buf, size_t buf_len,
                                wd_esc_notify_t *n)
{
    if (buf == NULL || n == NULL) {
        return WD_ERR_INVALID_ARG;
    }
    if (buf_len != WD_ESC_NOTIFY_SIZE) {
        /* 定长格式没有「截断的负载」合法态：链上取出多少就得多少 */
        return WD_ERR_INVALID_ARG;
    }
    memset(n, 0, sizeof(*n));
    n->notify_seq = get_u32(buf + OFF_NOTIFY_SEQ);
    n->level = buf[OFF_NOTIFY_LEVEL];
    n->channel_mask = buf[OFF_NOTIFY_CHAN];
    memcpy(n->target_hash, buf + OFF_NOTIFY_HASH, WD_HASH_LEN);
    n->sent_ts = get_u32(buf + OFF_NOTIFY_TS);
    /* 与 build 对称的语义拒载：链上被篡改/搬坏的负载也要现形 */
    if (n->notify_seq == 0u || n->level == 0u || n->channel_mask == 0u) {
        return WD_ERR_INVALID_ARG;
    }
    return WD_OK;
}

wd_status_t wd_esc_ack_build(const wd_esc_ack_t *a, uint8_t *out,
                             size_t out_size, size_t *out_len)
{
    if (a == NULL || out == NULL) {
        return WD_ERR_INVALID_ARG;
    }
    if (out_size < WD_ESC_ACK_SIZE) {
        return WD_ERR_NO_SPACE;
    }
    if (a->notify_seq == 0u) {
        return WD_ERR_INVALID_ARG; /* 配对键 0 = 无所指 */
    }
    if (a->method == 0u || (a->method & (uint16_t)~WD_ESC_KNOWN_BITS) != 0u) {
        return WD_ERR_INVALID_ARG; /* 方式必须落在已知通道位内 */
    }

    memset(out, 0, WD_ESC_ACK_SIZE);
    put_u32(out + OFF_ACK_SEQ, a->notify_seq);
    put_u32(out + OFF_ACK_TS, a->acked_ts);
    memcpy(out + OFF_ACK_HASH, a->ack_by_hash, WD_HASH_LEN);
    put_u16(out + OFF_ACK_METHOD, a->method);
    /* OFF_ACK_RSVD 保持 0 */
    if (out_len != NULL) {
        *out_len = WD_ESC_ACK_SIZE;
    }
    return WD_OK;
}

wd_status_t wd_esc_ack_parse(const uint8_t *buf, size_t buf_len,
                             wd_esc_ack_t *a)
{
    if (buf == NULL || a == NULL) {
        return WD_ERR_INVALID_ARG;
    }
    if (buf_len != WD_ESC_ACK_SIZE) {
        return WD_ERR_INVALID_ARG;
    }
    memset(a, 0, sizeof(*a));
    a->notify_seq = get_u32(buf + OFF_ACK_SEQ);
    a->acked_ts = get_u32(buf + OFF_ACK_TS);
    memcpy(a->ack_by_hash, buf + OFF_ACK_HASH, WD_HASH_LEN);
    a->method = get_u16(buf + OFF_ACK_METHOD);
    if (a->notify_seq == 0u || a->method == 0u ||
        (a->method & (uint16_t)~WD_ESC_KNOWN_BITS) != 0u) {
        return WD_ERR_INVALID_ARG;
    }
    return WD_OK;
}
