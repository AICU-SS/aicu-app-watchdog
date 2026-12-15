/*
 * wd_chain.c - 链式哈希（S1-1）
 *
 * 状态: 已实现（x86 测试见 html/x86-emu/test_s1.c）
 * 计划: doc/🟠-decision/01-开发计划.md S1-1
 * 上游: aicu-ss/doc/AICU-SS-AI具身设计路线-收敛版-2026-10-18.md §14.4、§19.2
 *
 * 职责：h_n = H(h_{n-1} || payload_n)（H = SHA-256；内核主仓 impl/crypto/sha256，
 *       链式入口主仓 impl/seal/aicu_seal_chain_hash——治理轮已切，见下）
 *       任意一条历史记录被修改，其后所有哈希全部失配 → 篡改可检测。
 *
 * 语义约定（S1-1 定）：
 *   1) genesis = 32 字节全零。设备/域种子化 genesis（如 bizflow 的
 *      SHA256(device_id||"genesis")）属锚点层（S1-3）关注点，本层不猜。
 *   2) 本层只做**内存态**计算，不碰介质；落盘由 wd_dwregion（S1-2）负责。
 *   3) wd_chain_replay 从介质扫描帧并验链（双校验，缺一不可）：
 *      - 帧线格式见 wd_types.h（WD_FRAME_OFF_*；解析只认偏移不认
 *        结构体内存映像——移交包（N2）要脱离设备验帧，链格式不挂 ABI）；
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

#include "aicu_seal.h"   /* 主仓 impl/seal 抄本：aicu_seal_chain_hash（唯一链式内核入口） */
#include "sha256.h"      /* 主仓 impl/crypto 抄本：仅在 replay 分块读时需要流式接口 */
#include "wd_types.h"

#include <string.h>

/* 帧线格式小端读取（偏移权威见 wd_types.h，勿用结构体内存映像） */
static uint32_t fr_get_u32(const uint8_t *b)
{
    return (uint32_t)b[0] | ((uint32_t)b[1] << 8) |
           ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
}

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

/* h = H(prev || payload)
 *
 * 治理轮（2026-12-15）：内核从自研 wd_sha256 换成主仓 aicu_seal_chain_hash。
 * 该内核内部同样做 sha256(prev[32] || body)，prev==NULL 视为全零 genesis，
 * 与本层原语义逐字节等价（证据：tests/test_seal_equivalent.c 的 golden 对拍
 * ——golden 由换内核**之前**的旧实现产出，换后必须一字不变）。 */
static void chain_step(const uint8_t prev[WD_HASH_LEN], const void *payload,
                       size_t len, uint8_t out[WD_HASH_LEN])
{
    int rc = aicu_seal_chain_hash(prev, (const uint8_t *)payload, len, out);
    /* 入参均由本层保证（payload/len 一致、out 非空），失败不可达；
     * 真出现则输出全零，后续 verify 必然失配——宁可红不可静默放行。 */
    if (rc != AICU_SEAL_OK) {
        memset(out, 0, WD_HASH_LEN);
    }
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
    uint8_t fh[WD_FRAME_HEAD_SIZE];
    uint32_t off;
    uint32_t seq = 0;
    uint32_t len = 0;

    if (media == NULL || media->read == NULL || start_offset > end_offset) {
        return WD_ERR_INVALID_ARG;
    }
    memset(prev, 0, WD_HASH_LEN);
    off = start_offset;

    while (end_offset - off >= WD_FRAME_HEAD_SIZE) {
        uint8_t got[WD_HASH_LEN];
        wd_status_t st = media->read(media->ctx, off, fh, WD_FRAME_HEAD_SIZE);
        if (st != WD_OK) {
            return WD_ERR_IO;
        }
        if (fr_get_u32(fh + WD_FRAME_OFF_MAGIC) != WD_FRAME_MAGIC) {
            break; /* 写前沿（未初始化/已擦除区），其后无有效帧 */
        }
        len = fr_get_u32(fh + WD_FRAME_OFF_LEN);
        if (len > end_offset - off - WD_FRAME_HEAD_SIZE) {
            break; /* 半帧：断电写一半，属污染，交锚点层判定 */
        }
        seq = fr_get_u32(fh + WD_FRAME_OFF_SEQ);
        /* 校验一：帧内 prev_hash 必须链接到链上携带的上一帧 self_hash
         * （首帧为 genesis 全零）。防「改断链字段」类篡改——只验 self_hash
         * 自洽的话，改 prev_hash 不影响重算，记录却已断链。 */
        if (hash_equal(fh + WD_FRAME_OFF_PREV, prev) != WD_OK) {
            if (broken_seq != NULL) {
                *broken_seq = seq;
            }
            return WD_ERR_CHAIN_BROKEN;
        }
        /* payload 逐 64B 块流式喂 SHA-256（不要求介质连续可寻址）
         *
         * 为什么这里不调 aicu_seal_chain_hash：主仓封印内核是**一次性 body 接口**
         * （需要连续内存），而 replay 必须分块读介质、payload 长度不设上限。
         * 故此处直接用同一颗内核（主仓 sha256）的流式入口，
         * prev[32] || chunk... 的字节流与一次性接口完全相同（等价性由
         * tests/test_seal_equivalent.c [A2] 流式/一次性对拍钉住）。 */
        {
            uint8_t chunk[64];
            uint32_t remain = len;
            uint32_t poff = off + WD_FRAME_HEAD_SIZE;
            sha256_ctx_t ctx;

            sha256_init(&ctx);
            sha256_update(&ctx, prev, WD_HASH_LEN);
            while (remain > 0) {
                uint32_t take = (remain > (uint32_t)sizeof(chunk)) ? (uint32_t)sizeof(chunk) : remain;
                st = media->read(media->ctx, poff, chunk, (size_t)take);
                if (st != WD_OK) {
                    return WD_ERR_IO;
                }
                sha256_update(&ctx, chunk, (size_t)take);
                poff += take;
                remain -= take;
            }
            sha256_final(&ctx, got);
        }
        if (hash_equal(got, fh + WD_FRAME_OFF_SELF) != WD_OK) {
            if (broken_seq != NULL) {
                *broken_seq = seq;
            }
            return WD_ERR_CHAIN_BROKEN;
        }
        memcpy(prev, fh + WD_FRAME_OFF_SELF, WD_HASH_LEN);
        off += WD_FRAME_HEAD_SIZE + len;
    }
    return WD_OK;
}
