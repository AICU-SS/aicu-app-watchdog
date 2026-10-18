/*
 * wd_contract.h - 阈值契约（Contract）
 *
 * 职责：阈值 + 版本号 + 签名；断网时用最后已知值继续运行（收敛版 §2）
 *
 * 对齐外部要求：
 *   - GB 44496—2024《汽车软件升级通用技术要求》明确含【版本号读取】
 *     → 每条记录必须能回答"当时生效的是哪个阈值版本"（收敛版 §13.2）
 *   - 2025 工信部+市监总局 OTA/准入通知：软件版本【防篡改 + 可追溯】
 *     → 契约须签名，版本号须进记录（收敛版 §13.2）
 *
 * 判定依据：阈值是 config，不是 command（收敛版 §10 相关）
 *   config：可被范围约束、可被记录、可被回放
 *   command：直接驱动动作 —— 不应经此通道下发
 *
 * 阶段：S2-1
 * 上游：aicu-ss/doc/...收敛版 §2、§13.2
 */
#ifndef WD_CONTRACT_H
#define WD_CONTRACT_H

#include "wd_types.h"
#include "wd_anchor.h"   /* wd_small_media_t 定义于此（契约存于受保护小容量介质） */

#ifdef __cplusplus
extern "C" {
#endif

#define WD_CONTRACT_VER_LEN  16u
#define WD_CONTRACT_SIG_LEN  64u

typedef struct {
    uint32_t magic;
    uint32_t version;                       /* 单调递增版本号 */
    char     ver_str[WD_CONTRACT_VER_LEN];  /* 人类可读版本串 */
    uint32_t ts_applied;                    /* 生效时间       */

    /* 阈值本体（初始形态沿用判决核 wd_physic 参数，后续按 SS 语义扩展） */
    float    threshold;      /* 判决阈值           */
    float    integral_k;     /* 积分系数           */
    float    theta_learn;    /* 阈值学习率         */
    float    alarm_level1;   /* 一级报警积分门限   */
    float    alarm_level2;   /* 二级报警积分门限   */

    /* 范围约束：防止云端下发越界值（config 必须带范围） */
    float    min_threshold, max_threshold;

    uint8_t  sig[WD_CONTRACT_SIG_LEN];      /* 签名（验签密钥在端侧） */
    uint32_t crc32;
} wd_contract_t;

/* 载入当前生效契约（从受保护存储读，验签失败则拒绝并沿用旧值） */
wd_status_t wd_contract_load(const wd_small_media_t *m, wd_contract_t *out);

/* 验签 + 范围校验；任一失败返回非 WD_OK，且【不得】切换生效版本 */
wd_status_t wd_contract_verify(const wd_contract_t *c);

/* 应用新契约：先校验，通过后原子切换，并写入版本变更事件（可追溯） */
wd_status_t wd_contract_apply(const wd_small_media_t *m,
                              const wd_contract_t *next);

/* 查询当前版本号（对齐 GB 44496「版本号读取」） */
uint32_t wd_contract_version(const wd_contract_t *c);

#ifdef __cplusplus
}
#endif

#endif /* WD_CONTRACT_H */
