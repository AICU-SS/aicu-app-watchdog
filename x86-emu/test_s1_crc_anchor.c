/*
 * test_s1_crc_anchor.c - S1-2/3 基础件测试：CRC-32 + 锚点双槽（x86）
 *
 * 覆盖：
 *   A) CRC-32（wd_crc32）：IEEE 802.3 经典检查值 0xCBF43926 锁定、
 *      空串、位翻转敏感性、NULL 参。
 *   B) 锚点（wd_anchor）：round-trip / ping-pong 轮换与 seq 单调选取 /
 *      双槽皆坏 / magic+version 拒载（重算 CRC 后精确区分拒载原因）/
 *      容量守卫 / store 重算 CRC 不信任调用方 /
 *      两种撕写（数据区中段、CRC 区中段）均回退旧锚点。
 *
 * 向量来源：CRC 检查值 0xCBF43926 为 IEEE 802.3 标准检查值（"123456789"），
 *   其余向量由 Python zlib.crc32 独立实现交叉核对（非本实现自证）。
 *
 * 构建与运行：
 *   gcc -std=c11 -Wall -Wextra -Wpedantic -I../firmware/inc \
 *       test_s1_crc_anchor.c ../firmware/src/wd_crc32.c \
 *       ../firmware/src/wd_anchor.c ../firmware/src/wd_chain.c \
 *       ../firmware/src/wd_sha256.c -o test_s1_crc_anchor \
 *       && ./test_s1_crc_anchor
 * （wd_chain/wd_sha256：fake_media.h 的收集回调用 wd_chain_verify 独立复核）
 *
 * 退出码：0 = 全部通过；1 = 有失败。
 */

#include <stdio.h>
#include <string.h>

#include "wd_anchor.h"
#include "wd_crc32.h"

#include "fake_media.h"

static int g_checks   = 0;
static int g_failures = 0;

#define CHECK(cond)                                                     \
    do {                                                                \
        g_checks++;                                                     \
        if (!(cond)) {                                                  \
            g_failures++;                                               \
            printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);    \
        }                                                              \
    } while (0)

/* =========================================================================
 * A) CRC-32
 * ====================================================================== */
static void test_crc32(void)
{
    /* IEEE 802.3 检查值：对 "123456789" 必得 0xCBF43926（表错一位即失配） */
    CHECK(wd_crc32("123456789", 9) == 0xCBF43926u);
    /* 空串 = 0（zlib.crc32(b'') 交叉核对） */
    CHECK(wd_crc32("", 0) == 0u);
    /* 以下三条由 Python zlib 独立核对，非本实现自证 */
    CHECK(wd_crc32("a", 1) == 0xE8B7BE43u);
    CHECK(wd_crc32("abc", 3) == 0x352441C2u);
    CHECK(wd_crc32("The quick brown fox jumps over the lazy dog", 43) ==
          0x414FA339u);

    /* 位翻转敏感性：翻任一个 bit 必变（否则表没建对） */
    {
        uint8_t buf[32];
        uint32_t c1, c2;

        memset(buf, 0xA5, sizeof(buf));
        c1 = wd_crc32(buf, sizeof(buf));
        buf[7] ^= 0x01u;
        c2 = wd_crc32(buf, sizeof(buf));
        CHECK(c1 != c2);

        /* NULL + len>0 返回 0（调用方判参，此处固化行为） */
        CHECK(wd_crc32(NULL, 4) == 0u);
        CHECK(wd_crc32(NULL, 0) == 0u);
    }
}

/* =========================================================================
 * B) 锚点
 * ====================================================================== */

/* 手工把一槽的 CRC 重算写回（用于「改字段+重算 CRC」的精确拒载测试：
 * 让 CRC 检查必然通过，从而 isolating magic/version 检查是否真的在工作） */
static void slot_recalc_crc(uint8_t *slot)
{
    uint32_t c = wd_crc32(slot, 48u);
    slot[48] = (uint8_t)(c & 0xFFu);
    slot[49] = (uint8_t)((c >> 8) & 0xFFu);
    slot[50] = (uint8_t)((c >> 16) & 0xFFu);
    slot[51] = (uint8_t)((c >> 24) & 0xFFu);
}

static void test_anchor(void)
{
    fake_small_t fram;
    uint8_t mem[2u * WD_ANCHOR_SLOT_SIZE];
    wd_anchor_t a;
    wd_status_t st;

    /* ---- 参数与容量守卫 ---- */
    memset(mem, 0xFF, sizeof(mem));
    fm_small_attach(&fram, mem, (uint32_t)sizeof(mem));
    CHECK(wd_anchor_load(NULL, &a) == WD_ERR_INVALID_ARG);
    CHECK(wd_anchor_store(NULL, &a) == WD_ERR_INVALID_ARG);
    CHECK(wd_anchor_load(&fram.media, NULL) == WD_ERR_INVALID_ARG);
    CHECK(wd_anchor_update(&fram.media, 0u, 0u, NULL) == WD_ERR_INVALID_ARG);
    CHECK(wd_anchor_update(NULL, 0u, 0u, a.head_hash) == WD_ERR_INVALID_ARG);
    {
        fake_small_t tiny;
        fm_small_attach(&tiny, mem, 2u * WD_ANCHOR_SLOT_SIZE - 1u);
        CHECK(wd_anchor_load(&tiny.media, &a) == WD_ERR_INVALID_ARG);
        CHECK(wd_anchor_store(&tiny.media, &a) == WD_ERR_INVALID_ARG);
    }

    /* ---- 全新 FRAM（双槽 0xFF 未编程）→ 载入失败 ---- */
    memset(mem, 0xFF, sizeof(mem));
    CHECK(wd_anchor_load(&fram.media, &a) == WD_ERR_ANCHOR_MISMATCH);

    /* ---- round-trip + store 重算 CRC（不信任调用方填的 crc32） ---- */
    {
        uint8_t head[WD_HASH_LEN];
        memset(head, 0x5A, WD_HASH_LEN);
        CHECK(wd_anchor_update(&fram.media, 0x1000u, 7u, head) == WD_OK);
        CHECK(wd_anchor_load(&fram.media, &a) == WD_OK);
        CHECK(a.magic == WD_ANCHOR_MAGIC);
        CHECK(a.version == WD_ANCHOR_VERSION);
        CHECK(a.write_ptr == 0x1000u);
        CHECK(a.seq == 7u);
        CHECK(memcmp(a.head_hash, head, WD_HASH_LEN) == 0);
        /* load 出的 crc32 必须等于该槽线格式 [0,48) 的重算值（store 自算，
         * 不信任调用方）——从两槽中找 seq 匹配的那个核对 */
        {
            uint32_t si;
            int found = 0;
            for (si = 0; si < 2u; si++) {
                const uint8_t *slot = mem + si * WD_ANCHOR_SLOT_SIZE;
                uint32_t s_seq = (uint32_t)slot[12] | ((uint32_t)slot[13] << 8) |
                                 ((uint32_t)slot[14] << 16) |
                                 ((uint32_t)slot[15] << 24);
                if (s_seq == a.seq) {
                    CHECK(a.crc32 == wd_crc32(slot, 48u));
                    found = 1;
                }
            }
            CHECK(found);
        }

        /* 调用方塞假 crc32：store 必须重算，load 出的不得是假值 */
        a.crc32 = 0xDEADBEEFu;
        CHECK(wd_anchor_store(&fram.media, &a) == WD_OK);
        CHECK(wd_anchor_load(&fram.media, &a) == WD_OK);
        CHECK(a.crc32 != 0xDEADBEEFu);
    }

    /* ---- ping-pong：全新 FRAM 上连续 update，每次 load 得最新 seq；
     * ---- 双槽轮换验证。注意 load 取 seq 更高者是单调推进语义——
     * ---- 若拿更低的 seq 去 store，load 仍返回高者（防回退，见用例末）。 */
    {
        fake_small_t f3;
        uint8_t m3[2u * WD_ANCHOR_SLOT_SIZE];
        uint8_t head[WD_HASH_LEN];
        uint32_t i;
        uint8_t s0[WD_ANCHOR_SLOT_SIZE], s1[WD_ANCHOR_SLOT_SIZE];
        uint32_t seq0, seq1;

        memset(m3, 0xFF, sizeof(m3));
        fm_small_attach(&f3, m3, (uint32_t)sizeof(m3));
        for (i = 1u; i <= 6u; i++) {
            memset(head, (int)i, WD_HASH_LEN);
            st = wd_anchor_update(&f3.media, 0x2000u + i * 100u, i, head);
            CHECK(st == WD_OK);
            st = wd_anchor_load(&f3.media, &a);
            CHECK(st == WD_OK);
            CHECK(a.seq == i); /* 单调推进，防锚点回退 */
        }
        /* 双槽内容确实轮换：两槽皆有效，seq 一高一低 */
        memcpy(s0, m3 + 0u * WD_ANCHOR_SLOT_SIZE, WD_ANCHOR_SLOT_SIZE);
        memcpy(s1, m3 + 1u * WD_ANCHOR_SLOT_SIZE, WD_ANCHOR_SLOT_SIZE);
        seq0 = (uint32_t)s0[12] | ((uint32_t)s0[13] << 8) |
               ((uint32_t)s0[14] << 16) | ((uint32_t)s0[15] << 24);
        seq1 = (uint32_t)s1[12] | ((uint32_t)s1[13] << 8) |
               ((uint32_t)s1[14] << 16) | ((uint32_t)s1[15] << 24);
        CHECK(seq0 != seq1);           /* 轮换发生，不是每拍都写同一个槽 */
        CHECK(seq0 + seq1 == 5u + 6u); /* 相邻两拍各占一槽（5/6） */
        CHECK(a.seq == 6u);
        /* 防回退语义固化：store 一个更低 seq 也读不回来 */
        memset(head, 0xEE, WD_HASH_LEN);
        CHECK(wd_anchor_update(&f3.media, 0x3000u, 3u, head) == WD_OK);
        CHECK(wd_anchor_load(&f3.media, &a) == WD_OK);
        CHECK(a.seq == 6u);

        /* ---- 撕写一：数据区中段（掉电点在第 8 字节）----
         * 当前两槽 seq=5(槽0)/6(槽1)，update seq=7 目标槽 = seq 更低者
         * = 槽0；撕写后该槽 CRC 区仍是新值但数据区新旧混合 → 必失配，
         * load 得另一槽的旧锚点 seq=6。 */
        memset(head, 0x77, WD_HASH_LEN);
        fm_small_tear_at(&f3, 0u * WD_ANCHOR_SLOT_SIZE + 8u, 16u);
        st = wd_anchor_update(&f3.media, 0x9999u, 7u, head);
        CHECK(st == WD_OK); /* 撕写对调用方无感知——这正是危险所在 */
        st = wd_anchor_load(&f3.media, &a);
        CHECK(st == WD_OK);
        CHECK(a.seq == 6u); /* 新锚点（seq=7）没生效 */
        CHECK(a.write_ptr != 0x9999u);

        /* ---- 撕写二：CRC 区中段（数据区全落，CRC 写一半）----
         * 当前槽0 无效（上场景撕坏）、槽1=6 → update seq=8 目标槽=0；
         * 掉电点 = 槽0 CRC 区第 2 字节（槽内偏移 50）：数据区全新、
         * CRC 半新半旧 → 失配。 */
        memset(head, 0x88, WD_HASH_LEN);
        fm_small_tear_at(&f3, 0u * WD_ANCHOR_SLOT_SIZE + 50u, 4u);
        st = wd_anchor_update(&f3.media, 0x8888u, 8u, head);
        CHECK(st == WD_OK);
        st = wd_anchor_load(&f3.media, &a);
        CHECK(st == WD_OK);
        CHECK(a.seq == 6u); /* seq=8 没生效，退回 seq=6 */
        CHECK(a.write_ptr != 0x8888u);

        /* 自愈：无撕写时 update 恢复正常 */
        st = wd_anchor_update(&f3.media, 0x7777u, 9u, head);
        CHECK(st == WD_OK);
        CHECK(wd_anchor_load(&f3.media, &a) == WD_OK);
        CHECK(a.seq == 9u);
    }

    /* ---- magic / version 篡改（重算 CRC）→ 精确拒载 ----
     * CRC 重算后必然合法，若实现漏查 magic/version 这里就会放行。 */
    {
        fake_small_t f2;
        uint8_t m2[2u * WD_ANCHOR_SLOT_SIZE];
        uint8_t head[WD_HASH_LEN];

        memset(m2, 0xFF, sizeof(m2));
        fm_small_attach(&f2, m2, (uint32_t)sizeof(m2));
        memset(head, 0x11, WD_HASH_LEN);
        CHECK(wd_anchor_update(&f2.media, 0x100u, 3u, head) == WD_OK);
        /* 首写落在槽 0（双槽皆无效时写槽 0） */
        CHECK(wd_anchor_load(&f2.media, &a) == WD_OK);
        CHECK(a.seq == 3u);

        /* 抹槽 1 保证只剩槽 0 有效，改造 Slot 0 的 magic 后重算 CRC */
        memset(m2 + WD_ANCHOR_SLOT_SIZE, 0xFF, WD_ANCHOR_SLOT_SIZE);
        m2[0] ^= 0xFFu; /* magic 首字节 */
        slot_recalc_crc(m2);
        CHECK(wd_anchor_load(&f2.media, &a) == WD_ERR_ANCHOR_MISMATCH);

        /* 恢复 magic，改 version（重算 CRC）→ 同样拒载（版本不符不猜旧布局） */
        m2[0] ^= 0xFFu;
        m2[4] = (uint8_t)(WD_ANCHOR_VERSION + 1u);
        slot_recalc_crc(m2);
        CHECK(wd_anchor_load(&f2.media, &a) == WD_ERR_ANCHOR_MISMATCH);

        /* 两槽皆坏 → ANCHOR_MISMATCH */
        memset(m2, 0xFF, sizeof(m2));
        CHECK(wd_anchor_load(&f2.media, &a) == WD_ERR_ANCHOR_MISMATCH);
    }

    /* ---- IO 失败：write/sync 介质硬故障透传 ---- */
    {
        uint8_t head[WD_HASH_LEN];
        memset(head, 0x33, WD_HASH_LEN);
        fm_small_fail_next_io(&fram);
        CHECK(wd_anchor_update(&fram.media, 0x10u, 10u, head) == WD_ERR_IO);
        /* 失败后可恢复正常（一次性故障） */
        CHECK(wd_anchor_update(&fram.media, 0x11u, 11u, head) == WD_OK);
        CHECK(wd_anchor_load(&fram.media, &a) == WD_OK);
        CHECK(a.seq == 11u);
    }
}

int main(void)
{
    printf("=== S1-2/3 测试：CRC-32 + 锚点双槽 ===\n");
    test_crc32();
    test_anchor();
    printf("=== 结果: %d checks, %d failures ===\n", g_checks, g_failures);
    return (g_failures == 0) ? 0 : 1;
}
