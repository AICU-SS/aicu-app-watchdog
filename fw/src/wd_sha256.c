/*
 * wd_sha256.c - 自包含 SHA-256（FIPS 180-4）
 *
 * 状态: 已实现（x86 测试见 html/x86-emu/test_s1.c：主仓 KAT v1 全向量 + 分块边界）
 * 计划: doc/🟠-decision/01-开发计划.md S1-1
 *
 * KAT 纪律（TASKS §4 第 8 条）：初始常量与 K 表**不得凭记忆书写**——
 * 本实现的每个常量都在 html/x86-emu/test_s1.c 中以主仓黄金测试向量
 * （aicu-ss/specs/kat/sha256-v1.txt，副本在 html/x86-emu/kat/）运行时对拍，
 * 含 55/56/63/64/65/119/120 分块边界与 1000B 多块压力。只跑 ""/"abc"
 * 一律不算通过。
 */

#include "wd_sha256.h"

#include <string.h>

/* FIPS 180-4 §4.1.2 初始哈希值（前 8 个素数的平方根小数部分） */
static const uint32_t k_init[8] = {
    0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
    0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u
};

/* FIPS 180-4 §4.2.2 64 个轮常量（前 64 个素数的立方根小数部分） */
static const uint32_t k[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u,
    0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
    0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu,
    0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u,
    0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
    0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u,
    0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u,
    0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
    0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
};

#define ROTR(x, n) (((x) >> (n)) | ((x) << (32u - (n))))

static uint32_t load_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static void store_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

/* 压缩一个 64 字节块 */
static void sha256_block(wd_sha256_ctx *ctx, const uint8_t *block)
{
    uint32_t w[64];
    uint32_t a, b, c, d, e, f, g, h;
    uint32_t t1, t2;
    int i;

    for (i = 0; i < 16; i++) {
        w[i] = load_be32(block + i * 4);
    }
    for (i = 16; i < 64; i++) {
        uint32_t s0 = ROTR(w[i - 15], 7) ^ ROTR(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = ROTR(w[i - 2], 17) ^ ROTR(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }

    a = ctx->state[0]; b = ctx->state[1]; c = ctx->state[2]; d = ctx->state[3];
    e = ctx->state[4]; f = ctx->state[5]; g = ctx->state[6]; h = ctx->state[7];

    for (i = 0; i < 64; i++) {
        uint32_t S1 = ROTR(e, 6) ^ ROTR(e, 11) ^ ROTR(e, 25);
        uint32_t ch = (e & f) ^ ((~e) & g);
        t1 = h + S1 + ch + k[i] + w[i];
        uint32_t S0 = ROTR(a, 2) ^ ROTR(a, 13) ^ ROTR(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        t2 = S0 + maj;
        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }

    ctx->state[0] += a; ctx->state[1] += b; ctx->state[2] += c; ctx->state[3] += d;
    ctx->state[4] += e; ctx->state[5] += f; ctx->state[6] += g; ctx->state[7] += h;
}

void wd_sha256_init(wd_sha256_ctx *ctx)
{
    if (ctx == NULL) {
        return;
    }
    memcpy(ctx->state, k_init, sizeof(ctx->state));
    ctx->bitlen = 0;
    ctx->buflen = 0;
}

void wd_sha256_update(wd_sha256_ctx *ctx, const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;

    if (ctx == NULL || (p == NULL && len > 0)) {
        return;
    }
    ctx->bitlen += (uint64_t)len * 8u;

    /* 先补满残留块 */
    if (ctx->buflen > 0) {
        size_t need = 64u - ctx->buflen;
        size_t take = (len < need) ? len : need;
        if (take > 0u) {
            /* take==0 时 p 可能为 NULL（len==0 的合法入参）——
             * memcpy(dst, NULL, 0) 按标准是 UB，UBSan 会报，必须绕开 */
            memcpy(ctx->buf + ctx->buflen, p, take);
            ctx->buflen += take;
            p += take;
            len -= take;
        }
        if (ctx->buflen == 64u) {
            sha256_block(ctx, ctx->buf);
            ctx->buflen = 0;
        }
    }
    /* 整块直算（不经 buf） */
    while (len >= 64u) {
        sha256_block(ctx, p);
        p += 64u;
        len -= 64u;
    }
    /* 尾部残留 */
    if (len > 0) {
        memcpy(ctx->buf, p, len);
        ctx->buflen = len;
    }
}

void wd_sha256_final(wd_sha256_ctx *ctx, uint8_t out[WD_SHA256_LEN])
{
    uint64_t bitlen;
    size_t i;

    if (ctx == NULL || out == NULL) {
        return;
    }
    bitlen = ctx->bitlen;

    /* 追加 0x80 */
    ctx->buf[ctx->buflen++] = 0x80u;
    /* 补零至 56（mod 64），放不下长度则先出一块 */
    if (ctx->buflen > 56u) {
        while (ctx->buflen < 64u) {
            ctx->buf[ctx->buflen++] = 0u;
        }
        sha256_block(ctx, ctx->buf);
        ctx->buflen = 0;
    }
    while (ctx->buflen < 56u) {
        ctx->buf[ctx->buflen++] = 0u;
    }
    /* 64bit 大端长度 */
    for (i = 0; i < 8; i++) {
        ctx->buf[56u + i] = (uint8_t)(bitlen >> (56u - 8u * i));
    }
    sha256_block(ctx, ctx->buf);

    for (i = 0; i < 8; i++) {
        store_be32(out + i * 4, ctx->state[i]);
    }
}

void wd_sha256(const void *data, size_t len, uint8_t out[WD_SHA256_LEN])
{
    wd_sha256_ctx ctx;

    wd_sha256_init(&ctx);
    wd_sha256_update(&ctx, data, len);
    wd_sha256_final(&ctx, out);
}
