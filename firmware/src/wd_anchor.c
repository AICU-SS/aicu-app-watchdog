/*
 * wd_anchor.c - 锚点
 *
 * 状态: (占位, 未实现)   阶段: S1-3
 * 计划: docs/开发计划-AI具身见证链.md
 * 上游: aicu-ss/doc/AICU-SS-AI具身设计路线-收敛版-2026-10-18.md §18.4、§19.3
 *
 * 占位规范 (计划文档 S3 节):
 *   1) 未实现函数一律返回 WD_ERR_NOT_IMPLEMENTED
 *   2) 禁止返回 WD_OK (避免假成功)
 *   3) 禁止空函数体
 */

#include "wd_anchor.h"

/* --- 以下均为占位实现, 待 S1-3 阶段填充 --- */

wd_status_t wd_anchor_load(const wd_small_media_t *m, wd_anchor_t *out)
{
    (void)m; (void)out;
    return WD_ERR_NOT_IMPLEMENTED;
}

/* 原子性要求: 任何时刻掉电, 都必须能读到一个完整的旧锚点或完整的新锚点 */
wd_status_t wd_anchor_store(const wd_small_media_t *m, const wd_anchor_t *in)
{
    (void)m; (void)in;
    return WD_ERR_NOT_IMPLEMENTED;
}

wd_status_t wd_anchor_update(const wd_small_media_t *m, uint32_t write_ptr,
                             uint32_t seq, const uint8_t head_hash[WD_HASH_LEN])
{
    (void)m; (void)write_ptr; (void)seq; (void)head_hash;
    return WD_ERR_NOT_IMPLEMENTED;
}
