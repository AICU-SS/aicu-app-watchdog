/*
 * wd_chain.c - 链式哈希（S1-1）
 *
 * 状态: 已实现（x86 测试见 x86-emu/test_s1.c）
 * 计划: docs/开发计划-AI具身见证链.md S1-1
 * 上游: aicu-ss/doc/AICU-SS-AI具身设计路线-收敛版-2026-10-18.md §14.4、§19.2
 *
 * 职责：h_n = H(h_{n-1} || payload_n)（H = SHA-256，wd_sha256）
 *       任意一条历史记录被修改，其后所有哈希全部失配 → 篡改可检测。
 *
 * 语义约定（S1-1 定）：
 *   1) genesis = 32 字节全零。设备/域种子化 genesis（如 bizflow 的
 *      SHA256(device_id||"genesis")）属锚点层（S1-3）关注点，本层不猜。
 *   2) 本层只做**内存态**计算，不碰介质；落盘由 wd_dwregion（S1-2）负责。
 *   3) wd_chain_replay 从介质扫描帧并验链（双校验，缺一不可）：
 *      - 帧布局见 wd_types.h（[hdr][payload]，hdr 含 prev_hash/self_hash）；
 *      - magic 不符或半帧（帧超出 end_offset）视为**写前沿**，停止扫描并
 *        返回 WD_OK——断电可能写坏最后一条，「坏尾」判污染不判篡改，
 *        由锚点层（S1-3）比对 head_hash 兜底；
 *      - 校验一（断链字段）：帧内 prev_hash 必须等于链上携带的上一帧
 *        self_hash（首帧为 genesis 全零）。只验 self_hash 自洽抓不到改
 *        prev_hash 的篡改——它不影响重算结果，但记录内部已不一致；
 *      - 校验二（封印）：帧内 self_hash 必须等于 H(prev || payload)；
 *      - 任一失配 → WD_ERR_CHAIN_BROKEN + broken_seq（篡改检出）。
 *   4) 哈希比对用常数时间累加式（无数据依赖提前退出）。
 *   5) 边界：crc32 字段属帧格式（S1-2 dwregion）职责，本层只验链不验 CRC；
 *      replay 自零 genesis 起算，设备种子化 genesis 的验链属 S1-3
 *      （届时需扩展入参传入种子，当前签名不猜）。
 */

#include "wd_chain.h"

#include "wd_sha256.h"

#include <string.h>

/* 常数时间比对：任一字节失配都走完全部 32 字节 */
static wd_status_t hash_equal(const uint8_t a[WD_HASH_LEN], const uint8_t b[WD_HASH_LEN])
{
    volatile uint8_t diff = 0;
    size_t i;

    for (i = 0; i < WD_HASH_LEN; i++) {
        diff = (uint8_t)(diff | (uint8_t)(a[i] ^ b[i]));
    }
    return (diff == 0u) ? WD_OK : WD_ERR_CHAIN_BROKEN;
}

/* h = H(prev || payload) */
static void chain_step(const uint8_t prev[WD_HASH_LEN], const void *payload,
                       size_t len, uint8_t out[WD_HASH_LEN])
{
    wd_sha256_ctx ctx;

    wd_sha256_init(&ctx);
    wd_sha256_update(&ctx, prev, WD_HASH_LEN);
    wd_sha256_update(&ctx, payload, len);
    wd_sha256_final(&ctx, out);
}

wd_status_t wd_chain_init(wd_chain_t *ctx)
{
    if (ctx == NULL) {
        return WD_ERR_INVALID_ARG;
    }
    memset(ctx->head, 0, WD_HASH_LEN);
    ctx->seq = 0;
    return WD_OK;
}

wd_status_t wd_chain_append(wd_chain_t *ctx, const void *payload, size_t len)
{
    if (ctx == NULL || (payload == NULL && len > 0)) {
        return WD_ERR_INVALID_ARG;
    }
    chain_step(ctx->head, payload, len, ctx->head);
    ctx->seq++;
    return WD_OK;
}

wd_status_t wd_chain_verify(const uint8_t prev_hash[WD_HASH_LEN],
                            const void *payload, size_t len,
                            const uint8_t expect_hash[WD_HASH_LEN])
{
    uint8_t got[WD_HASH_LEN];

    if (prev_hash == NULL || expect_hash == NULL ||
        (payload == NULL && len > 0)) {
        return WD_ERR_INVALID_ARG;
    }
    chain_step(prev_hash, payload, len, got);
    return hash_equal(got, expect_hash);
}

wd_status_t wd_chain_replay(const wd_media_t *media, uint32_t start_offset,
                            uint32_t end_offset, uint32_t *broken_seq)
{
    uint8_t prev[WD_HASH_LEN];
    uint32_t off;

    if (media == NULL || media->read == NULL || start_offset > end_offset) {
        return WD_ERR_INVALID_ARG;
    }
    memset(prev, 0, WD_HASH_LEN);
    off = start_offset;

    while (end_offset - off >= (uint32_t)sizeof(wd_frame_hdr_t)) {
        wd_frame_hdr_t hdr;
        uint8_t got[WD_HASH_LEN];
        wd_status_t st = media->read(media->ctx, off, &hdr, (size_t)sizeof(hdr));
        if (st != WD_OK) {
            return WD_ERR_IO;
        }
        if (hdr.magic != WD_FRAME_MAGIC) {
            break; /* 写前沿（未初始化/已擦除区），其后无有效帧 */
        }
        if (hdr.len > end_offset - off - (uint32_t)sizeof(hdr)) {
            break; /* 半帧：断电写一半，属污染，交锚点层判定 */
        }
        /* 校验一：帧内 prev_hash 必须链接到链上携带的上一帧 self_hash
         * （首帧为 genesis 全零）。防「改断链字段」类篡改——只验 self_hash
         * 自洽的话，改 prev_hash 不影响重算，记录却已断链。 */
        if (hash_equal(hdr.prev_hash, prev) != WD_OK) {
            if (broken_seq != NULL) {
                *broken_seq = hdr.seq;
            }
            return WD_ERR_CHAIN_BROKEN;
        }
        /* payload 逐 64B 块流式喂 SHA-256（不要求介质连续可寻址） */
        {
            uint8_t chunk[64];
            uint32_t remain = hdr.len;
            uint32_t poff = off + (uint32_t)sizeof(hdr);
            wd_sha256_ctx ctx;

            wd_sha256_init(&ctx);
            wd_sha256_update(&ctx, prev, WD_HASH_LEN);
            while (remain > 0) {
                uint32_t take = (remain > (uint32_t)sizeof(chunk)) ? (uint32_t)sizeof(chunk) : remain;
                st = media->read(media->ctx, poff, chunk, (size_t)take);
                if (st != WD_OK) {
                    return WD_ERR_IO;
                }
                wd_sha256_update(&ctx, chunk, (size_t)take);
                poff += take;
                remain -= take;
            }
            wd_sha256_final(&ctx, got);
        }
        if (hash_equal(got, hdr.self_hash) != WD_OK) {
            if (broken_seq != NULL) {
                *broken_seq = hdr.seq;
            }
            return WD_ERR_CHAIN_BROKEN;
        }
        memcpy(prev, hdr.self_hash, WD_HASH_LEN);
        off += (uint32_t)sizeof(hdr) + hdr.len;
    }
    return WD_OK;
}
