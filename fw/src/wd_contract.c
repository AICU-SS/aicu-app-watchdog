/*
 * wd_contract.c - 阈值契约
 *
 * 状态: (占位, 未实现)   阶段: S2-1
 * 计划: doc/🟠-decision/01-开发计划.md
 * 上游: aicu-ss/doc/AICU-SS-AI具身设计路线-收敛版-2026-10-18.md §2、§13.2
 *
 * 占位规范 (计划文档 S3 节):
 *   1) 未实现函数一律返回 WD_ERR_NOT_IMPLEMENTED
 *   2) 禁止返回 WD_OK (避免假成功)
 *   3) 禁止空函数体
 */

#include "wd_contract.h"

/* --- 以下均为占位实现, 待 S2-1 阶段填充 --- */

wd_status_t wd_contract_load(const wd_small_media_t *m, wd_contract_t *out)
{
    (void)m; (void)out;
    return WD_ERR_NOT_IMPLEMENTED;
}

/* 验签或范围校验失败时, 不得切换生效版本 */
wd_status_t wd_contract_verify(const wd_contract_t *c)
{
    (void)c;
    return WD_ERR_NOT_IMPLEMENTED;
}

wd_status_t wd_contract_apply(const wd_small_media_t *m, const wd_contract_t *next)
{
    (void)m; (void)next;
    return WD_ERR_NOT_IMPLEMENTED;
}

uint32_t wd_contract_version(const wd_contract_t *c)
{
    (void)c;
    return 0u;
}
