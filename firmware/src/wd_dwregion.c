/*
 * wd_dwregion.c - 直写持久化区
 *
 * 状态: (占位, 未实现)   阶段: S1-2
 * 计划: docs/开发计划-AI具身见证链.md
 * 上游: aicu-ss/doc/AICU-SS-AI具身设计路线-收敛版-2026-10-18.md §14.4、§19.1、§19.2
 *
 * 占位规范 (计划文档 S3 节):
 *   1) 未实现函数一律返回 WD_ERR_NOT_IMPLEMENTED
 *   2) 禁止返回 WD_OK (避免假成功)
 *   3) 禁止空函数体
 */

#include "wd_dwregion.h"

/* --- 以下均为占位实现, 待 S1-2 阶段填充 --- */

wd_status_t wd_dwregion_open(wd_dwregion_t *reg, const wd_media_t *media,
                             uint32_t base, uint32_t limit)
{
    (void)reg; (void)media; (void)base; (void)limit;
    return WD_ERR_NOT_IMPLEMENTED;
}

wd_status_t wd_dwregion_append(wd_dwregion_t *reg, const void *payload, size_t len)
{
    (void)reg; (void)payload; (void)len;
    return WD_ERR_NOT_IMPLEMENTED;
}

/* 注意: 本函数必须在锚点原子更新【之后】才返回 WD_OK */
wd_status_t wd_dwregion_sync(wd_dwregion_t *reg)
{
    (void)reg;
    return WD_ERR_NOT_IMPLEMENTED;
}

wd_status_t wd_dwregion_read_from(wd_dwregion_t *reg, uint32_t from_seq,
                                  wd_record_cb cb, void *user)
{
    (void)reg; (void)from_seq; (void)cb; (void)user;
    return WD_ERR_NOT_IMPLEMENTED;
}

wd_status_t wd_dwregion_reclaim(wd_dwregion_t *reg, uint32_t upto_seq)
{
    (void)reg; (void)upto_seq;
    return WD_ERR_NOT_IMPLEMENTED;
}
