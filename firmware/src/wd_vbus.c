/*
 * wd_vbus.c - 虚拟总线
 *
 * 状态: (占位, 未实现)   阶段: S1-4
 * 计划: docs/开发计划-AI具身见证链.md
 * 上游: aicu-ss/doc/AICU-SS-AI具身设计路线-收敛版-2026-10-18.md §14.1、§18.6、§19.4
 *
 * 占位规范 (计划文档 S3 节):
 *   1) 未实现函数一律返回 WD_ERR_NOT_IMPLEMENTED
 *   2) 禁止返回 WD_OK (避免假成功)
 *   3) 禁止空函数体
 */

#include "wd_vbus.h"

/* --- 以下均为占位实现, 待 S1-4 阶段填充 --- */

wd_status_t wd_vbus_init(wd_vbus_t *bus, const wd_media_t *bulk,
                         uint32_t base, uint32_t limit,
                         const wd_small_media_t *anchor_media)
{
    (void)bus; (void)bulk; (void)base; (void)limit; (void)anchor_media;
    return WD_ERR_NOT_IMPLEMENTED;
}

wd_status_t wd_vbus_seal(wd_vbus_t *bus, const void *payload, size_t len)
{
    (void)bus; (void)payload; (void)len;
    return WD_ERR_NOT_IMPLEMENTED;
}

wd_status_t wd_vbus_sync(wd_vbus_t *bus)
{
    (void)bus;
    return WD_ERR_NOT_IMPLEMENTED;
}

/* 下游只读: OS 不是总线参与者 (收敛版 15.4) */
wd_status_t wd_vbus_read(wd_vbus_t *bus, uint32_t from_seq,
                         wd_record_cb cb, void *user)
{
    (void)bus; (void)from_seq; (void)cb; (void)user;
    return WD_ERR_NOT_IMPLEMENTED;
}

wd_status_t wd_vbus_verify(wd_vbus_t *bus, uint32_t *broken_seq)
{
    (void)bus; (void)broken_seq;
    return WD_ERR_NOT_IMPLEMENTED;
}
