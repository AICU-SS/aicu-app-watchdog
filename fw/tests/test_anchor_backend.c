/*
 * tests/test_anchor_backend.c - FRAM 双槽锚点 → aicu_seal_backend_t 适配层测试
 *
 * 治理轮（2026-12-15）新增。锁定三条不变量：
 *   [1] 创世/载入映射：format 后 load 得到 write_pointer=0 / seq=0 / 全零尾哈希；
 *       空白介质（全 0xFF）上 load **必须失败**（锚点坏 ≠ 新设备，不许伪装 genesis）。
 *   [2] 零漂移：同一初始状态上，「适配层 save」与「直接 wd_anchor_update」
 *       写出的介质字节**完全一致**（适配层不引入格式差异）。
 *   [3] 界与契约：write_pointer > 32 位时 save 拒绝且不改介质；
 *       适配出的锚点能直接喂主仓 aicu_seal_link_ok 做续链判定。
 *
 * 构建：make anchor_backend && ./anchor_backend
 */

#include <stdio.h>
#include <string.h>

#include "fake_media.h"
#include "wd_anchor.h"
#include "wd_anchor_backend.h"
#include "aicu_seal.h"

#define SMALL_CAP 512u

static int g_checks = 0;
static int g_failures = 0;

#define CHECK(cond)                                                  \
    do {                                                             \
        g_checks++;                                                  \
        if (!(cond)) {                                               \
            g_failures++;                                            \
            printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);  \
        }                                                            \
    } while (0)

static uint8_t g_mem_a[SMALL_CAP];
static uint8_t g_mem_b[SMALL_CAP];

int main(void)
{
    fake_small_t fa, fb;
    aicu_seal_backend_t bk;
    aicu_seal_anchor_t anc;
    uint8_t hash[WD_HASH_LEN];
    size_t i;

    printf("=== 锚点后端适配层（wd_anchor → aicu_seal_backend_t）===\n");

    /* ---------- [1] 空白介质：load 必须失败 ---------- */
    memset(g_mem_a, 0xFF, sizeof g_mem_a);
    fm_small_attach(&fa, g_mem_a, SMALL_CAP);
    bk = wd_anchor_backend_open(&fa.media);

    CHECK(bk.load != NULL);
    CHECK(bk.save != NULL);
    CHECK(bk.close == NULL);
    CHECK(bk.ctx == (void *)&fa.media);
    CHECK(bk.load(bk.ctx, &anc) != 0);   /* 空白 ≠ genesis */

    /* ---------- [1] format 创世 → 映射正确 ---------- */
    CHECK(wd_anchor_backend_format(&fa.media) == WD_OK);
    memset(&anc, 0xAA, sizeof anc);
    CHECK(bk.load(bk.ctx, &anc) == 0);
    CHECK(anc.write_pointer == 0u);
    CHECK(anc.chain_tail_seq == 0u);
    for (i = 0; i < AIC_RECORD_HASH_LEN; i++) {
        CHECK(anc.chain_tail_hash[i] == 0u);
    }
    /* 创世锚点能直接过主仓续链判定：seq=1 + prev 全零 */
    CHECK(aicu_seal_link_ok(1u, NULL, NULL, &anc) == AICU_SEAL_OK);

    /* ---------- [2] 零漂移：适配 save vs 直接 wd_anchor_update ---------- */
    for (i = 0; i < WD_HASH_LEN; i++) {
        hash[i] = (uint8_t)(i * 11u + 5u);
    }
    /* 两台介质先各自 format，保证起点状态完全一致 */
    memcpy(g_mem_b, g_mem_a, sizeof g_mem_a);
    fm_small_attach(&fb, g_mem_b, SMALL_CAP);

    {
        aicu_seal_backend_t bkb = wd_anchor_backend_open(&fb.media);
        aicu_seal_anchor_t sa;
        sa.write_pointer  = 4096u;
        sa.chain_tail_seq = 7u;
        memcpy(sa.chain_tail_hash, hash, AIC_RECORD_HASH_LEN);

        CHECK(bkb.save(bkb.ctx, &sa) == 0);
        CHECK(wd_anchor_update(&fa.media, 4096u, 7u, hash) == WD_OK);
        CHECK(memcmp(g_mem_a, g_mem_b, sizeof g_mem_a) == 0);

        /* 回读：写指针与 seq 原值回来（uint32 ↔ uint64 无损） */
        CHECK(bkb.load(bkb.ctx, &anc) == 0);
        CHECK(anc.write_pointer == 4096u);
        CHECK(anc.chain_tail_seq == 7u);
        CHECK(memcmp(anc.chain_tail_hash, hash, AIC_RECORD_HASH_LEN) == 0);
    }

    /* ---------- [3] 超界拒绝：不静默截断、不改介质 ---------- */
    {
        aicu_seal_anchor_t big;
        uint8_t before[SMALL_CAP];

        memcpy(before, g_mem_b, sizeof before);
        big.write_pointer  = 0x100000000ULL;   /* > 2^32-1 */
        big.chain_tail_seq = 8u;
        memcpy(big.chain_tail_hash, hash, AIC_RECORD_HASH_LEN);
        {
            aicu_seal_backend_t bkb = wd_anchor_backend_open(&fb.media);
            CHECK(bkb.save(bkb.ctx, &big) != 0);
        }
        CHECK(memcmp(before, g_mem_b, sizeof before) == 0); /* 介质未被动过 */
    }

    /* ---------- [3] 空上下文防护 ---------- */
    {
        aicu_seal_backend_t none = wd_anchor_backend_open(NULL);
        CHECK(none.load(NULL, &anc) != 0);
        CHECK(none.save(NULL, &anc) != 0);
        CHECK(wd_anchor_backend_format(NULL) == WD_ERR_INVALID_ARG);
    }

    printf("=== 结果: %d checks, %d failures ===\n", g_checks, g_failures);
    return (g_failures == 0) ? 0 : 1;
}
