/*
 * wd_view.c - 偏移/原始双视图
 *
 * 状态: (占位, 未实现)   阶段: S2-2
 * 计划: doc/🟠-decision/01-开发计划.md
 * 上游: aicu-ss/doc/AICU-SS-AI具身设计路线-收敛版-2026-10-18.md §16
 *
 * 占位规范 (计划文档 S3 节):
 *   1) 未实现函数一律返回 WD_ERR_NOT_IMPLEMENTED
 *   2) 禁止返回 WD_OK (避免假成功)
 *   3) 禁止空函数体
 */

#include "wd_view.h"

/* --- 以下均为占位实现, 待 S2-2 阶段填充 --- */

/* base 必须由移植层存放于 OS 不可达处 (SS 侧 / 安全元件 / Egress Node) */
wd_status_t wd_view_open(wd_view_base_t **out)
{
    (void)out;
    return WD_ERR_NOT_IMPLEMENTED;
}

wd_status_t wd_view_read(wd_view_base_t *b, wd_view_role_t role,
                         uint32_t seq, void *buf, size_t *len)
{
    (void)b; (void)role; (void)seq; (void)buf; (void)len;
    return WD_ERR_NOT_IMPLEMENTED;
}

wd_status_t wd_view_transform(wd_view_base_t *b, const void *raw,
                              size_t len, void *offset_out)
{
    (void)b; (void)raw; (void)len; (void)offset_out;
    return WD_ERR_NOT_IMPLEMENTED;
}

void wd_view_close(wd_view_base_t *b)
{
    (void)b;
    /* 待实现: 清零 base, 不留残留 */
}
