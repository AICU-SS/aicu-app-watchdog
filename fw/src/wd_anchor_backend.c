/*
 * wd_anchor_backend.c - FRAM 双槽锚点 → 主仓 aicu_seal_backend_t 适配实现
 *
 * 本文件只做字段搬运，**不含任何存储策略**：
 *   双槽 ping-pong、CRC 提交点、seq 单调防回退，全部仍在 wd_anchor.c 里，
 *   本适配层不复制、不绕过、不重排它的写入顺序（那正是掉电保护的所在）。
 *
 * 不变量（测试 tests/test_bus_endpoint.c / tests/test_anchor_backend.c 钉住）：
 *   1) load→save 原值回写，介质上的两槽字节与直接调 wd_anchor_update 完全一致
 *      （适配层不得引入任何格式漂移）；
 *   2) 双槽皆无效 → load 返回非 0（不许把「锚点坏」伪装成 genesis）；
 *   3) write_pointer 超 32 位 → save 拒绝，不静默截断（宁可失败不可错位）。
 */

#include "wd_anchor_backend.h"

#include <string.h>

/* ---- 后端回调 ---------------------------------------------------------- */

static int fdg_load(void *ctx, aicu_seal_anchor_t *anc)
{
    const wd_small_media_t *media = (const wd_small_media_t *)ctx;
    wd_anchor_t wd_a;

    if (media == NULL || anc == NULL) {
        return -1;
    }
    /* 锚点损坏（双槽皆无效）不是创世：按后端失败上报 */
    if (wd_anchor_load(media, &wd_a) != WD_OK) {
        return -1;
    }
    anc->write_pointer  = (uint64_t)wd_a.write_ptr;   /* uint32 → uint64 零扩展 */
    anc->chain_tail_seq = wd_a.seq;
    memcpy(anc->chain_tail_hash, wd_a.head_hash, AIC_RECORD_HASH_LEN);
    return 0;
}

static int fdg_save(void *ctx, const aicu_seal_anchor_t *anc)
{
    const wd_small_media_t *media = (const wd_small_media_t *)ctx;

    if (media == NULL || anc == NULL) {
        return -1;
    }
    /* 见证链帧区以 uint32 字节偏移寻址；超出即不可表达 —— 拒绝而非静默截断 */
    if (anc->write_pointer > 0xFFFFFFFFu) {
        return -1;
    }
    /* 走 wd_anchor_update：读-改-写合并，双槽推进与 CRC 提交点全在其内 */
    return (wd_anchor_update(media, (uint32_t)anc->write_pointer,
                             anc->chain_tail_seq,
                             anc->chain_tail_hash) == WD_OK) ? 0 : -1;
}

/* ---- 对外 -------------------------------------------------------------- */

aicu_seal_backend_t wd_anchor_backend_open(const wd_small_media_t *media)
{
    aicu_seal_backend_t bk;

    bk.load  = fdg_load;
    bk.save  = fdg_save;
    bk.close = NULL;              /* 介质由调用方持有，本层不释放 */
    bk.ctx   = (void *)media;     /* const 去除仅用于回调签名；本层绝不写 ctx 本身 */
    return bk;
}

wd_status_t wd_anchor_backend_format(const wd_small_media_t *media)
{
    wd_anchor_t genesis;

    if (media == NULL || media->write == NULL) {
        return WD_ERR_INVALID_ARG;
    }
    memset(&genesis, 0, sizeof genesis);
    genesis.magic   = WD_ANCHOR_MAGIC;
    genesis.version = WD_ANCHOR_VERSION;
    genesis.write_ptr = 0u;
    genesis.seq       = 0u;
    /* head_hash 全零 = 链首 prev_hash（与 aicu_seal 的创世口径一致） */
    return wd_anchor_store(media, &genesis);
}
