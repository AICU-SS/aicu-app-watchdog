// aicu_bus_handler.c — 总线纯函数工具实现（hex / token / evt→JSON）。
// 母版位置：主仓 impl/bus/；零 HTTP、零平台依赖，纯 C99。
#include "aicu_bus_handler.h"

#include <stdio.h>
#include <string.h>
#include <stdarg.h>

/* ===================== hex ===================== */

int aicu_bus_hex(const uint8_t *in, size_t n, char *out, size_t out_size) {
    static const char digits[] = "0123456789abcdef";
    size_t i;

    if (!out) return -1;
    if (!in && n) return -1;
    if (out_size < 2 * n + 1) return -1;

    for (i = 0; i < n; i++) {
        out[i * 2]     = digits[(in[i] >> 4) & 0x0F];
        out[i * 2 + 1] = digits[in[i] & 0x0F];
    }
    out[n * 2] = '\0';
    return (int)(n * 2);
}

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

int aicu_bus_unhex(const char *in, size_t in_len, uint8_t *out, size_t out_size) {
    size_t i;

    if (!in || !out) return -1;
    if (in_len % 2u != 0u) return -1;
    if (out_size < in_len / 2u) return -1;

    for (i = 0; i < in_len; i += 2) {
        int hi = hex_val(in[i]);
        int lo = hex_val(in[i + 1]);
        if (hi < 0 || lo < 0) return -1;
        out[i / 2] = (uint8_t)((hi << 4) | lo);
    }
    return (int)(in_len / 2u);
}

/* ===================== 指令 token ===================== */

/* token 全等比较（大小写敏感；数字别名按十进制与 0x 十六进制两种写法） */
static int tok_is(const char *tok, size_t len, const char *lit) {
    size_t n = strlen(lit);
    return (len == n) && (memcmp(tok, lit, n) == 0);
}

int aicu_bus_cmd_token(const char *tok, size_t tok_len, aicu_cmd_t *out) {
    if (!tok || !out || tok_len == 0u) return -1;

    if (tok_is(tok, tok_len, "SET_MODE")      || tok_is(tok, tok_len, "1") || tok_is(tok, tok_len, "0x01")) { *out = CMD_SET_MODE;      return 0; }
    if (tok_is(tok, tok_len, "SET_THRESHOLD") || tok_is(tok, tok_len, "2") || tok_is(tok, tok_len, "0x02")) { *out = CMD_SET_THRESHOLD; return 0; }
    if (tok_is(tok, tok_len, "ARM")           || tok_is(tok, tok_len, "3") || tok_is(tok, tok_len, "0x03")) { *out = CMD_ARM;           return 0; }
    if (tok_is(tok, tok_len, "DISARM")        || tok_is(tok, tok_len, "4") || tok_is(tok, tok_len, "0x04")) { *out = CMD_DISARM;        return 0; }
    if (tok_is(tok, tok_len, "PING")          || tok_is(tok, tok_len, "5") || tok_is(tok, tok_len, "0x05")) { *out = CMD_PING;          return 0; }

    return -1;
}

const char *aicu_bus_cmd_name(aicu_cmd_t cmd) {
    switch (cmd) {
        case CMD_SET_MODE:      return "SET_MODE";
        case CMD_SET_THRESHOLD: return "SET_THRESHOLD";
        case CMD_ARM:           return "ARM";
        case CMD_DISARM:        return "DISARM";
        case CMD_PING:          return "PING";
        default:                return NULL;
    }
}

/* ===================== 事件 → JSON ===================== */

typedef struct {
    char  *buf;
    size_t cap;
    size_t len;
    int    err;
} jw_t;

static void jw_add(jw_t *w, const char *fmt, ...) {
    int n;
    va_list ap;

    if (w->err) return;
    va_start(ap, fmt);
    n = vsnprintf(w->buf + w->len, w->cap - w->len, fmt, ap);
    va_end(ap);

    if (n < 0 || (size_t)n >= (w->cap - w->len)) { w->err = 1; return; }
    w->len += (size_t)n;
}

int aicu_bus_evt_to_json(const aicu_evt_record_t *evt, char *out, size_t out_size) {
    char hash_hex[65];
    jw_t w;

    if (!evt || !out || out_size == 0u) return -1;

    if (aicu_bus_hex(evt->hash, sizeof evt->hash, hash_hex, sizeof hash_hex) < 0) return -1;

    w.buf = out;
    w.cap = out_size;
    w.len = 0;
    w.err = 0;

    /* 键顺序由 doc/bus-protocol.md 固定；不得增删字段 */
    jw_add(&w, "{\"event\":%u,\"source\":%u,\"intensity\":%.3f,"
               "\"device_ts\":%llu,\"sealed\":%s,\"hash\":\"%s\"}",
           (unsigned)evt->event,
           (unsigned)evt->source,
           (double)evt->intensity,
           (unsigned long long)evt->device_ts,
           evt->sealed ? "true" : "false",
           hash_hex);

    if (w.err) return -1;
    return (int)w.len;
}
