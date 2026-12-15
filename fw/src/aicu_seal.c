// aicu_seal.c — 见证内核封印层实现（链式哈希 + 锚点推进），纯 C99，零平台依赖。
// 母版位置：主仓 impl/seal/；消费方式见 aicu_seal.h 头部说明。
#include "aicu_seal.h"
#include "sha256.h"

#include <string.h>

/* ================= 大端序列化器 ================= */

void aicu_seal_w_begin(aicu_seal_writer_t *w, uint8_t *buf, size_t cap) {
    if (!w) return;
    w->buf = buf;
    w->cap = cap;
    w->off = 0;
    w->err = 0;
}

/* 预留 n 字节，返回写入起点；不足则置 err 并返回 NULL */
static uint8_t *w_reserve(aicu_seal_writer_t *w, size_t n) {
    if (!w || w->err) return NULL;
    if (!w->buf && n) { w->err = AICU_SEAL_E_OVERFLOW; return NULL; }
    if (w->off + n > w->cap) { w->err = AICU_SEAL_E_OVERFLOW; return NULL; }
    uint8_t *p = w->buf + w->off;
    w->off += n;
    return p;
}

void aicu_seal_w_u8(aicu_seal_writer_t *w, uint8_t v) {
    uint8_t *p = w_reserve(w, 1);
    if (p) p[0] = v;
}

void aicu_seal_w_u16be(aicu_seal_writer_t *w, uint16_t v) {
    uint8_t *p = w_reserve(w, 2);
    if (p) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
}

void aicu_seal_w_u32be(aicu_seal_writer_t *w, uint32_t v) {
    uint8_t *p = w_reserve(w, 4);
    if (p) {
        p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16);
        p[2] = (uint8_t)(v >>  8); p[3] = (uint8_t)v;
    }
}

void aicu_seal_w_u64be(aicu_seal_writer_t *w, uint64_t v) {
    uint8_t *p = w_reserve(w, 8);
    if (p) {
        int i;
        for (i = 0; i < 8; i++) p[i] = (uint8_t)(v >> (56 - 8 * i));
    }
}

void aicu_seal_w_i64be(aicu_seal_writer_t *w, int64_t v) {
    aicu_seal_w_u64be(w, (uint64_t)v);   /* 二进制补码，按无符号写出 */
}

void aicu_seal_w_bytes(aicu_seal_writer_t *w, const uint8_t *p, size_t n) {
    uint8_t *q = w_reserve(w, n);
    if (!q) return;
    if (n && p) memcpy(q, p, n);
    else if (n) memset(q, 0, n);
}

void aicu_seal_w_zeros(aicu_seal_writer_t *w, size_t n) {
    uint8_t *q = w_reserve(w, n);
    if (q) memset(q, 0, n);
}

int aicu_seal_w_ok(const aicu_seal_writer_t *w) {
    if (!w) return 0;
    return (w->err == 0);
}

size_t aicu_seal_w_len(const aicu_seal_writer_t *w) {
    if (!w) return 0;
    return w->off;
}

/* ================= 链式哈希内核 ================= */

int aicu_seal_chain_hash(const uint8_t prev_hash[AIC_RECORD_HASH_LEN],
                         const uint8_t *body, size_t body_len,
                         uint8_t out_hash[AIC_RECORD_HASH_LEN]) {
    static const uint8_t zero_prev[AIC_RECORD_HASH_LEN] = { 0 };
    sha256_ctx_t ctx;

    if (!out_hash) return AICU_SEAL_E_ARG;
    if (!body && body_len) return AICU_SEAL_E_ARG;

    sha256_init(&ctx);
    sha256_update(&ctx, prev_hash ? prev_hash : zero_prev, AIC_RECORD_HASH_LEN);
    if (body_len) sha256_update(&ctx, body, body_len);
    sha256_final(&ctx, out_hash);
    return AICU_SEAL_OK;
}

/* ================= 推进一条 ================= */

int aicu_seal_advance(aicu_seal_backend_t *bk,
                      const uint8_t *body, size_t body_len,
                      uint8_t out_hash[AIC_RECORD_HASH_LEN],
                      aicu_seal_anchor_t *out_anchor) {
    aicu_seal_anchor_t anc;
    uint8_t h[AIC_RECORD_HASH_LEN];
    int rc;

    if (!bk || !bk->load || !bk->save) return AICU_SEAL_E_ARG;
    if (!body && body_len) return AICU_SEAL_E_ARG;

    if (bk->load(bk->ctx, &anc) != 0) return AICU_SEAL_E_BACKEND;

    rc = aicu_seal_chain_hash(anc.chain_tail_hash, body, body_len, h);
    if (rc != AICU_SEAL_OK) return rc;

    memcpy(anc.chain_tail_hash, h, AIC_RECORD_HASH_LEN);
    anc.chain_tail_seq += 1u;
    anc.write_pointer += 1u;

    if (bk->save(bk->ctx, &anc) != 0) return AICU_SEAL_E_BACKEND;

    if (out_hash)   memcpy(out_hash, h, AIC_RECORD_HASH_LEN);
    if (out_anchor) *out_anchor = anc;
    return AICU_SEAL_OK;
}

/* ================= 续链判定 ================= */

int aicu_seal_link_ok(uint32_t seq,
                      const uint8_t prev_hash[AIC_RECORD_HASH_LEN],
                      const uint8_t hash[AIC_RECORD_HASH_LEN],
                      const aicu_seal_anchor_t *anc) {
    static const uint8_t zero_prev[AIC_RECORD_HASH_LEN] = { 0 };

    if (!anc) return AICU_SEAL_E_ARG;

    /* 创世态：锚点 seq=0、尾哈希全 0，此时只接受 seq=1 且 prev 全 0 */
    if (seq != anc->chain_tail_seq + 1u) return AICU_SEAL_E_BREAK;

    {
        const uint8_t *ph = prev_hash ? prev_hash : zero_prev;
        if (memcmp(ph, anc->chain_tail_hash, AIC_RECORD_HASH_LEN) != 0) return AICU_SEAL_E_BREAK;
    }
    if (hash && memcmp(hash, anc->chain_tail_hash, AIC_RECORD_HASH_LEN) != 0) return AICU_SEAL_E_BREAK;

    return AICU_SEAL_OK;
}

/* ================= 重算校验 ================= */

int aicu_seal_rehash_ok(const uint8_t prev_hash[AIC_RECORD_HASH_LEN],
                        const uint8_t *body, size_t body_len,
                        const uint8_t expect_hash[AIC_RECORD_HASH_LEN]) {
    uint8_t h[AIC_RECORD_HASH_LEN];
    int rc;

    if (!expect_hash) return AICU_SEAL_E_ARG;
    rc = aicu_seal_chain_hash(prev_hash, body, body_len, h);
    if (rc != AICU_SEAL_OK) return rc;

    return (memcmp(h, expect_hash, AIC_RECORD_HASH_LEN) == 0) ? AICU_SEAL_OK : AICU_SEAL_E_TAMPER;
}
