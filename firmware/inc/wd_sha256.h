/*
 * wd_sha256.h - 自包含 SHA-256（FIPS 180-4）
 *
 * 职责：见证链链式哈希的原语（h_n = H(h_{n-1} || record_n)）。
 *       宪法占位口径：SHA-256（specs/aicu_witness_record.h §3.4）；
 *       真机合规路径换 SM3 时只动 wd_sha256.c 内部，本接口不动。
 *
 * 阶段：S1-1（wd_chain 依赖）
 * 上游：aicu-ss/specs/kat/sha256-v1.txt（黄金测试向量，强制自证）
 *
 * 实现约定：
 *   - 禁止跨仓 include / 链接其他仓的哈希实现（CONSTRAINTS §一.1）；
 *     同构不同实现、同结果——由 KAT 向量对拍保证。
 *   - 流式接口（init/update/final）：链式哈希按帧追加，不要求缓冲整条记录；
 *     分块边界（55/56/63/64/65/119/120B）是流式实现最易错处，KAT 全覆盖。
 */
#ifndef WD_SHA256_H
#define WD_SHA256_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define WD_SHA256_LEN 32u /* 摘要长度（字节），与 WD_HASH_LEN 一致 */

typedef struct {
    uint32_t state[8];   /* H0..H7                          */
    uint64_t bitlen;     /* 已处理消息长度（比特）          */
    uint8_t  buf[64];    /* 不足一块的残留                  */
    size_t   buflen;     /* buf 有效字节数                  */
} wd_sha256_ctx;

/* 初始化上下文（载入 FIPS 180-4 初始哈希值） */
void wd_sha256_init(wd_sha256_ctx *ctx);

/* 追加数据（可多次调用；len==0 或 data==NULL 为空操作） */
void wd_sha256_update(wd_sha256_ctx *ctx, const void *data, size_t len);

/* 结束并输出摘要（ctx 随之失效，如需续算须重新 init） */
void wd_sha256_final(wd_sha256_ctx *ctx, uint8_t out[WD_SHA256_LEN]);

/* 一次性便捷接口：H(data) → out */
void wd_sha256(const void *data, size_t len, uint8_t out[WD_SHA256_LEN]);

#ifdef __cplusplus
}
#endif

#endif /* WD_SHA256_H */
