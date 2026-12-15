/*
 * wd_svcport.c - 取证年检服务口
 *
 * 状态: (占位, 未实现)   阶段: S3
 * 计划: doc/🟠-decision/01-开发计划.md
 * 上游: aicu-ss/doc/AICU-SS-AI具身设计路线-收敛版-2026-10-18.md §14.4、§16.4
 *
 * 占位规范 (计划文档 S3 节):
 *   1) 未实现函数一律返回 WD_ERR_NOT_IMPLEMENTED
 *   2) 禁止返回 WD_OK (避免假成功)
 *   3) 禁止空函数体
 */

#include "wd_svcport.h"

/* --- 以下均为占位实现, 待 S3 阶段填充 --- */

wd_status_t wd_svcport_challenge(wd_challenge_t *ch)
{
    (void)ch;
    return WD_ERR_NOT_IMPLEMENTED;
}

wd_status_t wd_svcport_authenticate(const wd_challenge_t *ch, wd_token_t *out)
{
    (void)ch; (void)out;
    return WD_ERR_NOT_IMPLEMENTED;
}

wd_status_t wd_svcport_read(wd_token_t token, uint32_t from_seq,
                            wd_record_cb cb, void *user)
{
    (void)token; (void)from_seq; (void)cb; (void)user;
    return WD_ERR_NOT_IMPLEMENTED;
}

/* 只能追加: 试图修改既有记录必须返回 WD_ERR_APPEND_ONLY */
wd_status_t wd_svcport_append_annual(wd_token_t token,
                                     const void *payload, size_t len)
{
    (void)token; (void)payload; (void)len;
    return WD_ERR_NOT_IMPLEMENTED;
}

wd_status_t wd_svcport_selftest(uint32_t *broken_seq, uint32_t *record_count)
{
    (void)broken_seq; (void)record_count;
    return WD_ERR_NOT_IMPLEMENTED;
}
