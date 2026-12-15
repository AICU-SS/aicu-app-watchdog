/*
 * wd_chain.h - 链式哈希
 *
 * 职责：h_n = H(h_{n-1} || payload_n)
 *       使任意一条历史记录被修改，其后所有哈希全部失配 → 篡改可检测（§14.4）
 * 阶段：S1-1
 * 上游：aicu-ss/doc/...收敛版 §14.4（append-only）、§19.2
 * 计划：doc/🟠-decision/01-开发计划.md S1
 *
 * 实现约定（§3 占位规范）：
 *   未实现函数一律返回 WD_ERR_NOT_IMPLEMENTED，禁止返回 WD_OK。
 */
#ifndef WD_CHAIN_H
#define WD_CHAIN_H

#include "wd_types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint8_t head[WD_HASH_LEN];   /* 当前链式哈希值（最新） */
    uint32_t seq;                /* 已累积的序号           */
} wd_chain_t;

/* 初始化链式状态（genesis：head 清零或按约定种子） */
wd_status_t wd_chain_init(wd_chain_t *ctx);

/* 追加一条 payload，更新 ctx->head 与 ctx->seq
 * 注意：本函数只做内存态计算，不落盘（落盘由 wd_dwregion 负责） */
wd_status_t wd_chain_append(wd_chain_t *ctx, const void *payload, size_t len);

/* 校验一条记录：给定 prev_hash 与 payload，重算并与 expect_hash 比对 */
wd_status_t wd_chain_verify(const uint8_t prev_hash[WD_HASH_LEN],
                            const void *payload, size_t len,
                            const uint8_t expect_hash[WD_HASH_LEN]);

/* 全量重放校验：从介质起始扫描到 write_ptr，返回第一处失配的 seq
 * （用于断电恢复与年检读取） */
wd_status_t wd_chain_replay(const wd_media_t *media,
                            uint32_t start_offset,
                            uint32_t end_offset,
                            uint32_t *broken_seq);

#ifdef __cplusplus
}
#endif

#endif /* WD_CHAIN_H */
