/*
 * wd_chain.c - 链式哈希
 *
 * 状态: (占位, 未实现)   阶段: S1-1
 * 计划: docs/开发计划-AI具身见证链.md
 * 上游: aicu-ss/doc/AICU-SS-AI具身设计路线-收敛版-2026-10-18.md §14.4、§19.2
 *
 * 占位规范 (计划文档 S3 节):
 *   1) 未实现函数一律返回 WD_ERR_NOT_IMPLEMENTED
 *   2) 禁止返回 WD_OK (避免假成功)
 *   3) 禁止空函数体
 */

#include "wd_chain.h"

/* --- 以下均为占位实现, 待 S1-1 阶段填充 --- */

wd_status_t wd_chain_init(wd_chain_t *ctx)
{
    (void)ctx;
    return WD_ERR_NOT_IMPLEMENTED;
}

wd_status_t wd_chain_append(wd_chain_t *ctx, const void *payload, size_t len)
{
    (void)ctx; (void)payload; (void)len;
    return WD_ERR_NOT_IMPLEMENTED;
}

wd_status_t wd_chain_verify(const uint8_t prev_hash[WD_HASH_LEN],
                            const void *payload, size_t len,
                            const uint8_t expect_hash[WD_HASH_LEN])
{
    (void)prev_hash; (void)payload; (void)len; (void)expect_hash;
    return WD_ERR_NOT_IMPLEMENTED;
}

wd_status_t wd_chain_replay(const wd_media_t *media, uint32_t start_offset,
                            uint32_t end_offset, uint32_t *broken_seq)
{
    (void)media; (void)start_offset; (void)end_offset; (void)broken_seq;
    return WD_ERR_NOT_IMPLEMENTED;
}
