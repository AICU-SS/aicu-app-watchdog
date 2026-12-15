// aicu_seal.h — 见证内核封印层（链式哈希 + 锚点 + 后端契约），零平台依赖，纯 C99。
//
// 位置：主仓 impl/seal/ 是**母版**。
// 消费方式：由 scripts/vendor_impl.ps1 复制进各子仓源码树，子仓内自含编译；
//          禁止 symlink / git submodule / 跨仓 #include（CONSTRAINTS §一.1）。
//
// 【本文件只上升什么／不上升什么】
//   上升：① 大端序列化器（按字段写字节流，避免结构体 padding 差异）
//         ② 链式哈希内核 H(prev_hash ‖ body)
//         ③ 锚点结构（与 specs §3.5 同构）与后端函数指针契约
//         ④ 续链判定与重算校验
//   不上升：记录 schema 组装（固定头字段顺序 / 判决核状态段长度 / payload 语义）
//           —— 那是各域自有实现，见 specs/aicu_witness_record.h §3.4 的输入域定义。
//
// 【为什么按字段序列化】specs §3.4 明确：跨实现对拍由序列化层按字段逐一写入字节流，
//   避免结构体 padding 差异。直接 reinterpret_cast 结构体（tomato 旧实现做法）
//   在大小端或对齐不同的平台会产出不同哈希，链即断。
//
// 【字节等价约束】本内核不得改变既有子仓已封印的字节流。cane fw/src/envelope.c 的
//   compute_hash 布局被 tests/test_seal.c 逐字节复算比对；替换调用点必须零字节差异，
//   否则已落盘的 anchor 链被判断链（污染），历史封印失效。
//
// 来源：融合 aicu-app-cane fw/src/envelope.{h,c}（锚点 + 后端指针表）
//       与 aicu-app-tomato shared/EventSeal.cpp（链式前缀 = 上条哈希）,
//       2026-12-15 上升公共母版。
#ifndef AICU_SEAL_H
#define AICU_SEAL_H

#include <stdint.h>
#include <stddef.h>

#include "aicu_witness_record.h"   /* specs/：AIC_RECORD_HASH_LEN 等常量 */

#ifdef __cplusplus
extern "C" {
#endif

/* ===== 返回码（0 = 成功，负值 = 失败）===== */
#define AICU_SEAL_OK          0
#define AICU_SEAL_E_ARG      -1   /* 参数非法 */
#define AICU_SEAL_E_BACKEND  -2   /* 后端 load/save 失败 */
#define AICU_SEAL_E_BREAK    -3   /* 续链失败：seq 跳号或 prev_hash 不接链尾（判污染） */
#define AICU_SEAL_E_TAMPER   -4   /* 重算哈希与记录内哈希不一致（判篡改） */
#define AICU_SEAL_E_OVERFLOW -5   /* 序列化写出缓冲 */

/* ===== 锚点（与 specs/aicu_witness_record.h §3.5 同构）=====
 * write_pointer : 已推进条数（单调）
 * chain_tail_hash : 链尾哈希（创世为全 0，即链首 prev_hash）
 * chain_tail_seq  : 链尾序号 */
typedef struct {
    uint64_t write_pointer;
    uint8_t  chain_tail_hash[AIC_RECORD_HASH_LEN];
    uint32_t chain_tail_seq;
} aicu_seal_anchor_t;

/* ===== 锚点存储后端（纯 C 函数指针表）=====
 * 平台实现：文件桩（本仓 storage_file.c）／NVS（app 侧）／FRAM（真机）。
 * load : 0=成功（创世实现须把 anchor 清零）；非 0=失败
 * save : 0=成功；非 0=失败
 * close: 可选，释放 ctx（可为 NULL） */
typedef struct aicu_seal_backend_s {
    int  (*load)(void *ctx, aicu_seal_anchor_t *anc);
    int  (*save)(void *ctx, const aicu_seal_anchor_t *anc);
    void (*close)(void *ctx);
    void *ctx;
} aicu_seal_backend_t;

/* ===== 大端序列化器 =====
 * 用法：
 *   aicu_seal_writer_t w;
 *   aicu_seal_w_begin(&w, buf, sizeof buf);
 *   aicu_seal_w_bytes(&w, prev_hash, AIC_RECORD_HASH_LEN);
 *   aicu_seal_w_u8(&w, version);
 *   ...
 *   if (!aicu_seal_w_ok(&w)) -> AICU_SEAL_E_OVERFLOW
 *   实际 body 长度 = aicu_seal_w_len(&w)
 * 溢出后写入全部忽略（不越界），err 置位。 */
typedef struct {
    uint8_t *buf;
    size_t   cap;
    size_t   off;
    int      err;   /* 0 = 正常；AICU_SEAL_E_OVERFLOW = 已溢出 */
} aicu_seal_writer_t;

void   aicu_seal_w_begin(aicu_seal_writer_t *w, uint8_t *buf, size_t cap);
void   aicu_seal_w_u8 (aicu_seal_writer_t *w, uint8_t v);
void   aicu_seal_w_u16be(aicu_seal_writer_t *w, uint16_t v);
void   aicu_seal_w_u32be(aicu_seal_writer_t *w, uint32_t v);
void   aicu_seal_w_u64be(aicu_seal_writer_t *w, uint64_t v);
void   aicu_seal_w_i64be(aicu_seal_writer_t *w, int64_t v);
void   aicu_seal_w_bytes(aicu_seal_writer_t *w, const uint8_t *p, size_t n);
void   aicu_seal_w_zeros(aicu_seal_writer_t *w, size_t n);
int    aicu_seal_w_ok (const aicu_seal_writer_t *w);
size_t aicu_seal_w_len(const aicu_seal_writer_t *w);

/* ===== 链式哈希内核 =====
 * out_hash = SHA256( prev_hash ‖ body[0 .. body_len) )
 * 流式喂入，无长度上限；prev_hash 为 NULL 时按全 0（链首）处理。 */
int aicu_seal_chain_hash(const uint8_t prev_hash[AIC_RECORD_HASH_LEN],
                         const uint8_t *body, size_t body_len,
                         uint8_t out_hash[AIC_RECORD_HASH_LEN]);

/* ===== 推进一条 =====
 * 读锚点 → hash = H(锚点链尾 ‖ body) → 锚点前进（seq+1, write_pointer+1）→ 写回。
 * out_hash / out_anchor 可为 NULL。 */
int aicu_seal_advance(aicu_seal_backend_t *bk,
                      const uint8_t *body, size_t body_len,
                      uint8_t out_hash[AIC_RECORD_HASH_LEN],
                      aicu_seal_anchor_t *out_anchor);

/* ===== 续链判定 =====
 * 通过条件：seq == anc->chain_tail_seq + 1 且 prev_hash == anc->chain_tail_hash
 *         且有 hash 时 hash == anc->chain_tail_hash（尾一致性，可选比对）
 * 返回 AICU_SEAL_OK / AICU_SEAL_E_BREAK / AICU_SEAL_E_ARG。
 * 与 cane cv_verify_link 的语义差：本函数额外校验 seq 必须严格 +1。 */
int aicu_seal_link_ok(uint32_t seq,
                      const uint8_t prev_hash[AIC_RECORD_HASH_LEN],
                      const uint8_t hash[AIC_RECORD_HASH_LEN],
                      const aicu_seal_anchor_t *anc);

/* ===== 重算校验（防篡改）=====
 * 用记录自带的 prev_hash 与其 body 重算，与记录内 hash 比对。
 * 返回 AICU_SEAL_OK / AICU_SEAL_E_TAMPER / AICU_SEAL_E_ARG。 */
int aicu_seal_rehash_ok(const uint8_t prev_hash[AIC_RECORD_HASH_LEN],
                        const uint8_t *body, size_t body_len,
                        const uint8_t expect_hash[AIC_RECORD_HASH_LEN]);

/* ===== 文件后端（标准 C FILE*，零平台依赖；PC 雏形 / Linux 模拟器用）===== */
aicu_seal_backend_t aicu_seal_file_open(const char *path);
void aicu_seal_file_close(aicu_seal_backend_t *bk);

#ifdef __cplusplus
}
#endif

#endif /* AICU_SEAL_H */
