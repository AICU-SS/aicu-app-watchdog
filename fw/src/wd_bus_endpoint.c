/*
 * wd_bus_endpoint.c - watchdog 域总线 endpoint（bridge 层实现）
 *
 * 分层纪律见头文件四层分离说明。本文件只做三件事：
 *   ① 切 token（空格分隔，最多 4 段）
 *   ② switch(cmd) → wd_session_* 域接口
 *   ③ 用 snprintf 拼 JSON（handler 的 aicu_bus_hex 负责哈希十六进制化）
 *
 * 刻意不做：
 *   - 不做子串匹配（"DISARM" 含 "ARM" 的历史事故，见 aicu_bus_handler.h 注释）；
 *     本地表命令用**全等**比较，总线五条运营指令委托 aicu_bus_cmd_token。
 *   - 不直接写介质（唯一写入口是 wd_vbus，本层只经 wd_session）。
 *   - 不猜时间：ACK 时间戳取 ctx->device_ts_ms，可信度按 UNTRUSTED 记
 *     （设备端没有同步证据就不冒充可信时刻）。
 */

#include "wd_bus_endpoint.h"

#include <stdio.h>
#include <string.h>

#include "wd_record.h"   /* WD_CLOCK_UNTRUSTED */

#define WD_BUS_MAX_ARGS 4

/* ---- 小工具 ------------------------------------------------------------ */

static size_t tok_count(const char *body, size_t len)
{
    size_t i, n = 0;
    int in = 0;
    for (i = 0; i < len; i++) {
        char c = body[i];
        int ws = (c == ' ' || c == '\t' || c == '\r' || c == '\n');
        if (!ws && !in) {
            n++;
            in = 1;
        } else if (ws) {
            in = 0;
        }
    }
    return n;
}

/* 切成最多 max 段（原地写指针表，不改 body 内容）。
 * 返回段数；段数超过 max 视为解析错误（避免悄悄截断参数导致误操作）。 */
static int tok_split(const char *body, size_t len,
                     const char **tok, size_t *toklen, int max)
{
    size_t i = 0;
    int n = 0;

    while (i < len) {
        size_t start;
        while (i < len && (body[i] == ' ' || body[i] == '\t' ||
                           body[i] == '\r' || body[i] == '\n')) {
            i++;
        }
        if (i >= len) {
            break;
        }
        start = i;
        while (i < len && !(body[i] == ' ' || body[i] == '\t' ||
                            body[i] == '\r' || body[i] == '\n')) {
            i++;
        }
        if (n >= max) {
            return -1;
        }
        tok[n] = body + start;
        toklen[n] = i - start;
        n++;
    }
    return n;
}

static int tok_eq(const char *a, size_t alen, const char *b)
{
    size_t blen = strlen(b);
    return (alen == blen) && (memcmp(a, b, alen) == 0);
}

/* 严格十进制解析（拒绝 "+1"/"0x1"/空串/溢出）：不猜用户意图 */
static int parse_u32(const char *s, size_t len, uint32_t *out)
{
    uint64_t v = 0;
    size_t i;

    if (len == 0u || len > 10u) {
        return -1;
    }
    for (i = 0; i < len; i++) {
        if (s[i] < '0' || s[i] > '9') {
            return -1;
        }
        v = v * 10u + (uint64_t)(s[i] - '0');
        if (v > 0xFFFFFFFFu) {
            return -1;
        }
    }
    *out = (uint32_t)v;
    return 0;
}

/* ---- 状态快照（读多写少，纯诊断）-------------------------------------- */

static int render_ping(const wd_bus_ctx_t *ctx, char *out, size_t out_size)
{
    wd_session_info_t info;
    char head_hex[2 * WD_HASH_LEN + 1];
    int n;

    if (ctx == NULL || out == NULL || ctx->session == NULL) {
        return -1;
    }
    wd_session_get_info(ctx->session, &info);
    /* 链尾哈希是诊断必需位。此处只**读** vbus 的链状态，不参与写入路径 */
    if (aicu_bus_hex(ctx->session->vbus.reg.chain.head, WD_HASH_LEN,
                     head_hex, sizeof head_hex) < 0) {
        return -1;
    }

    n = snprintf(out, out_size,
                 "{\"ok\":true,\"device_ts_ms\":%lu,\"read_only\":%s,"
                 "\"head_seq\":%lu,\"sealed\":%lu,\"head\":\"%s\"}",
                 (unsigned long)ctx->device_ts_ms,
                 info.read_only ? "true" : "false",
                 (unsigned long)info.head_seq,
                 (unsigned long)info.sealed_total,
                 head_hex);
    if (n < 0 || (size_t)n >= out_size) {
        return -1;
    }
    return n;
}

static int render_status(const wd_bus_ctx_t *ctx, char *out, size_t out_size)
{
    wd_session_info_t info;
    int n;

    if (ctx == NULL || out == NULL || ctx->session == NULL) {
        return -1;
    }
    wd_session_get_info(ctx->session, &info);

    n = snprintf(out, out_size,
                 "{\"ok\":true,\"head_seq\":%lu,\"read_only\":%s,\"esc_level\":%u,"
                 "\"pending_notify_seq\":%lu,\"sealed\":%lu,"
                 "\"telemetry\":%lu,\"alarm\":%lu,\"notify\":%lu,\"ack\":%lu}",
                 (unsigned long)info.head_seq,
                 info.read_only ? "true" : "false",
                 (unsigned)info.esc_level,
                 (unsigned long)info.pending_notify_seq,
                 (unsigned long)info.sealed_total,
                 (unsigned long)info.n_telemetry,
                 (unsigned long)info.n_alarm,
                 (unsigned long)info.n_notify,
                 (unsigned long)info.n_ack);
    if (n < 0 || (size_t)n >= out_size) {
        return -1;
    }
    return n;
}

/* ---- 对外接口 ---------------------------------------------------------- */

void wd_bus_init(wd_bus_ctx_t *ctx, wd_session_t *session)
{
    if (ctx == NULL) {
        return;
    }
    memset(ctx, 0, sizeof(*ctx));
    ctx->session = session;
}

int wd_bus_ping(wd_bus_ctx_t *ctx, char *out, size_t out_size)
{
    return render_ping(ctx, out, out_size);
}

int wd_bus_status(wd_bus_ctx_t *ctx, char *out, size_t out_size)
{
    return render_status(ctx, out, out_size);
}

int wd_bus_handle_cmd(wd_bus_ctx_t *ctx, const char *body, size_t body_len,
                      char *out, size_t out_size)
{
    const char *tok[WD_BUS_MAX_ARGS];
    size_t toklen[WD_BUS_MAX_ARGS];
    int n;
    aicu_cmd_t canonical;

    if (ctx == NULL || body == NULL || out == NULL || ctx->session == NULL) {
        return -1;
    }
    if (body_len == 0u || tok_count(body, body_len) > WD_BUS_MAX_ARGS) {
        return -1;
    }
    n = tok_split(body, body_len, tok, toklen, WD_BUS_MAX_ARGS);
    if (n <= 0) {
        return -1;
    }

    /* ① 总线协议五条运营指令（精确全等，不猜）——watchdog 只认 PING 语义 */
    if (aicu_bus_cmd_token(tok[0], toklen[0], &canonical) == 0) {
        if (canonical == CMD_PING && n == 1) {
            return render_ping(ctx, out, out_size);
        }
        /* SET_MODE / SET_THRESHOLD / ARM / DISARM 在 watchdog 域无对应语义：
         * 明确拒绝，不静默接受（静默接受 = 前端以为布防了，实际没人管）。 */
        snprintf(out, out_size,
                 "{\"ok\":false,\"error\":\"unsupported_in_watchdog_domain\"}");
        return -2;
    }

    /* ② watchdog 本地表 */
    if (tok_eq(tok[0], toklen[0], "STATUS")) {
        return (n == 1) ? render_status(ctx, out, out_size) : -1;
    }

    if (tok_eq(tok[0], toklen[0], "ACK")) {
        uint8_t hash[WD_HASH_LEN];
        uint32_t method;
        wd_status_t st;

        if (n != 3) {
            return -1;
        }
        if (aicu_bus_unhex(tok[1], toklen[1], hash, sizeof hash) != (int)WD_HASH_LEN) {
            return -1;   /* 哈希长度/字符非法 */
        }
        if (parse_u32(tok[2], toklen[2], &method) != 0 || method > 0xFFFFu) {
            return -1;
        }
        st = wd_session_ack(ctx->session, ctx->device_ts_ms / 1000u,
                            (uint8_t)WD_CLOCK_UNTRUSTED, hash,
                            (uint16_t)method, NULL);
        if (st != WD_OK) {
            snprintf(out, out_size, "{\"ok\":false,\"error\":%d}", (int)st);
            return -2;
        }
        return render_status(ctx, out, out_size);
    }

    if (tok_eq(tok[0], toklen[0], "RECLAIM")) {
        uint32_t upto;
        wd_status_t st;

        if (n != 2 || parse_u32(tok[1], toklen[1], &upto) != 0) {
            return -1;
        }
        st = wd_session_reclaim(ctx->session, upto);
        if (st != WD_OK) {
            snprintf(out, out_size, "{\"ok\":false,\"error\":%d}", (int)st);
            return -2;
        }
        return render_status(ctx, out, out_size);
    }

    snprintf(out, out_size, "{\"ok\":false,\"error\":\"unknown_cmd\"}");
    return -1;
}
