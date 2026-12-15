/*
 * wd_svcport.h - 取证 / 年检服务口（Service Port）
 *
 * 职责：取证口 = 年检口（同一入口复用，收敛版 §14.4、§16.4）
 *
 * 权限矩阵（读写两个维度都要分权，§16.4）：
 *   |            | OS / PC        | 取证方            | 年检机构        |
 *   |------------|----------------|-------------------|-----------------|
 *   | 读         | 偏移视图       | 原始视图(只读令牌)| 原始视图        |
 *   | 写         | 无             | 无                | append-only     |
 *
 * ⚠️ 写入必须 append-only（§14.4）：
 *   追加 = 污染（多了一条不该有的记录）—— 可检测  ✅
 *   修改 = 篡改（抹掉历史）—— 不可检测            ❌ 禁止
 *   append-only 把"写入"的危害从篡改降到污染，
 *   这是同一个口能被安全复用的唯一理由。
 *
 * ⚠️ 分权用【挑战-响应】，不用口令（§14.4）
 *
 * 阶段：S3
 * 上游：aicu-ss/doc/...收敛版 §14.4、§16.4
 */
#ifndef WD_SVCPORT_H
#define WD_SVCPORT_H

#include "wd_types.h"
#include "wd_dwregion.h"   /* wd_record_cb 定义于此 */
#include "wd_view.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    WD_TOKEN_NONE     = 0,
    WD_TOKEN_READONLY = 1,   /* 取证方：只读原始视图 */
    WD_TOKEN_INSPECT  = 2    /* 年检机构：读原始视图 + append-only 写 */
} wd_token_t;

typedef struct {
    wd_token_t  token;
    uint8_t     nonce[16];      /* 挑战值 */
    uint8_t     response[32];   /* 响应   */
} wd_challenge_t;

/* 发起挑战（端侧生成 nonce） */
wd_status_t wd_svcport_challenge(wd_challenge_t *ch);

/* 验证响应，确定令牌等级；失败返回 WD_ERR_PERMISSION */
wd_status_t wd_svcport_authenticate(const wd_challenge_t *ch, wd_token_t *out);

/* 读取（按令牌等级自动决定视图；越权返回 WD_ERR_PERMISSION） */
wd_status_t wd_svcport_read(wd_token_t token, uint32_t from_seq,
                            wd_record_cb cb, void *user);

/* 写入 ---- 仅 WD_TOKEN_INSPECT，且【只能追加】
 * 试图修改既有记录 → WD_ERR_APPEND_ONLY */
wd_status_t wd_svcport_append_annual(wd_token_t token,
                                     const void *payload, size_t len);

/* 自检：供年检时调用，返回链完整性状态 */
wd_status_t wd_svcport_selftest(uint32_t *broken_seq, uint32_t *record_count);

#ifdef __cplusplus
}
#endif

#endif /* WD_SVCPORT_H */
