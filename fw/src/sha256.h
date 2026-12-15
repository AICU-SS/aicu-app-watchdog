// sha256.h — 自包含 SHA-256（FIPS 180-4），零外部依赖，纯 C99。
//
// 位置：主仓 impl/crypto/ 是**母版**。
// 消费方式：由 scripts/vendor_impl.ps1 复制进各子仓源码树，子仓内自含编译；
//          禁止 symlink / git submodule / 跨仓 #include（CONSTRAINTS §一.1）。
// 一致性：靠 specs/kat/sha256-v1.txt 黄金向量双向校验（母版与抄本各跑一遍）。
//
// 来源：aicu-app-cane-fw src/sha256.c（2026-12-15 上升公共母版）
#ifndef AICU_SHA256_H
#define AICU_SHA256_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SHA256_DIGEST_LEN 32
#define SHA256_BLOCK_LEN  64

typedef struct {
    uint32_t state[8];
    uint64_t total;     /* 已处理总字节数 */
    uint8_t  buf[64];
    size_t   buflen;    /* buf 中未处理的字节 */
} sha256_ctx_t;

void sha256_init(sha256_ctx_t *c);
void sha256_update(sha256_ctx_t *c, const uint8_t *data, size_t len);
void sha256_final(sha256_ctx_t *c, uint8_t digest[SHA256_DIGEST_LEN]);

/* 一键接口 */
void sha256(const uint8_t *data, size_t len, uint8_t digest[SHA256_DIGEST_LEN]);

#ifdef __cplusplus
}
#endif

#endif /* AICU_SHA256_H */
