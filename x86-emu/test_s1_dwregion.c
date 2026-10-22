/*
 * test_s1_dwregion.c - S1-2 直写持久化区测试套件（x86）
 *
 * 覆盖（掉电恢复是主战场，故障注入见 fake_media.h）：
 *   C1  首启引导：FRAM 未编程 + 空区 → 清白之身允许首写
 *   C2  快乐路径：append/sync/reboot 连续性 + read_from 深验（链+内容）
 *   C3  未提交帧重启丢弃（append 后未 sync 即掉电）
 *   C4  空间耗尽 NO_SPACE
 *   C5  from_seq 过滤
 *   C6  四类篡改检测（payload / self_hash / prev_hash / 中段洞）
 *   C7  末帧撕写（append 中途掉电 → 旧提交点仍是权威）
 *   C8  sync 中锚点撕写（提交点看似完成，介质上半个新锚点）
 *   C9  reclaim 整区 / 部分拒绝 / 非块对齐拒绝 / 重锚后可再写
 *   C10 锚点伪造四类（越界 / head 不符 / seq 不符 / 空区 seq>0）
 *   C11 锚点滞后于介质（前沿外多余帧 = 未提交污染，可安全覆写）
 *   C12 参数守卫
 *   C13 append 写失败：内存态不推进
 *   C14 media->sync 失败：锚点不推进（反证：重启后仍处降级）
 *
 * 统一环境：bulk 4096B（erase_block=512）、FRAM 104B、payload 16B
 *   → 帧 100B（sizeof(wd_frame_hdr_t)=84 + 16）。reboot = 同一 RAM 重新 open。
 *
 * 构建与运行：
 *   gcc -std=c11 -Wall -Wextra -Wpedantic -I../firmware/inc \
 *       test_s1_dwregion.c ../firmware/src/wd_crc32.c \
 *       ../firmware/src/wd_anchor.c ../firmware/src/wd_dwregion.c \
 *       ../firmware/src/wd_chain.c ../firmware/src/wd_sha256.c \
 *       -o test_s1_dwregion && ./test_s1_dwregion
 *
 * 退出码：0 = 全部通过；1 = 有失败。
 */

#include <stdio.h>
#include <string.h>

#include "wd_anchor.h"
#include "wd_crc32.h"
#include "wd_dwregion.h"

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

#define HDR_SIZE  ((uint32_t)sizeof(wd_frame_hdr_t))
#define PAYLOAD   16u
#define FRAME     (HDR_SIZE + PAYLOAD) /* 100 */

/* -------------------------------------------------------------------------
 * 公共环境与 helpers
 * ---------------------------------------------------------------------- */
typedef struct {
    fake_bulk_t bulk;
    fake_small_t fram;
    uint8_t bulk_mem[4096];
    uint8_t fram_mem[2u * WD_ANCHOR_SLOT_SIZE];
    wd_dwregion_t reg;
} env_t;

static void env_init(env_t *e)
{
    memset(e->bulk_mem, 0xFF, sizeof(e->bulk_mem)); /* 未编程 NAND = 全 1 */
    memset(e->fram_mem, 0xFF, sizeof(e->fram_mem)); /* 未编程 FRAM = 全 1 */
    fm_bulk_attach(&e->bulk, e->bulk_mem, (uint32_t)sizeof(e->bulk_mem),
                   512u, 1u);
    fm_small_attach(&e->fram, e->fram_mem, (uint32_t)sizeof(e->fram_mem));
}

/* open（带锚点）；返回状态码由调用方断言 */
static wd_status_t env_open(env_t *e, uint32_t base, uint32_t limit,
                            int with_anchor)
{
    return wd_dwregion_open(&e->reg, &e->bulk.media, base, limit,
                            with_anchor ? &e->fram.media : NULL);
}

/* reboot = 同一片 RAM 重新 open（掉电后重新上电） */
static wd_status_t env_reboot(env_t *e)
{
    uint32_t base = e->reg.base;
    uint32_t limit = e->reg.limit;

    return wd_dwregion_open(&e->reg, &e->bulk.media, base, limit,
                            &e->fram.media);
}

static void make_payload(uint8_t *p, uint32_t seq)
{
    memset(p, 0, PAYLOAD);
    p[0] = 'r';
    p[1] = 'e';
    p[2] = 'c';
    p[3] = (uint8_t)(seq & 0xFFu);
    p[4] = (uint8_t)((seq >> 8) & 0xFFu);
    p[5] = (uint8_t)((seq >> 16) & 0xFFu);
    p[6] = (uint8_t)((seq >> 24) & 0xFFu);
}

/* 封印一帧：帧 seq = chain.seq+1；ts 与 payload 内容均由 append 前的
 * chain.seq 推导，保证（帧 seq, ts, payload）三者自洽——reclaim 后序号
 * 不回退，帧 seq 仍连续，read_from 深验（ts=base_ts+seq-1 + 内容复现）
 * 才对得上。 */
static wd_status_t seal_one(env_t *e)
{
    uint8_t p[PAYLOAD];
    uint32_t frame_seq = e->reg.chain.seq + 1u;

    make_payload(p, frame_seq);
    return wd_dwregion_append(&e->reg, 1000u + e->reg.chain.seq, p, PAYLOAD);
}

/* 提取介质上第 idx 帧的 self_hash（帧内偏移 48，布局见 wd_types.h） */
static void frame_self_hash(env_t *e, uint32_t idx, uint8_t out[WD_HASH_LEN])
{
    memcpy(out, e->bulk_mem + (size_t)idx * FRAME + 48u, WD_HASH_LEN);
}

/* 内容校验回调：payload 必须等于 make_payload(seq) 的确定性输出 */
static void payload_check_cb(uint32_t seq, uint32_t ts, const void *payload,
                             size_t len, const uint8_t hash[WD_HASH_LEN],
                             void *user)
{
    int *ok = (int *)user;
    uint8_t want[PAYLOAD];

    (void)ts;
    (void)hash;
    if (len != PAYLOAD) {
        *ok = 0;
        return;
    }
    make_payload(want, seq);
    if (memcmp(want, payload, PAYLOAD) != 0) {
        *ok = 0;
    }
}

/* read_from + 链深验 + 内容校验三连；count_out 可空
 * expect_seq 基准传 0 = 首帧定基准（reclaim 后续写的首帧 seq 不必是 1） */
static void read_verify(env_t *e, uint32_t from_seq, uint32_t *count_out)
{
    fm_collect_t c;
    int content_ok = 1;

    fm_collect_reset(&c, 0u, 1000u, 0);
    CHECK(wd_dwregion_read_from(&e->reg, from_seq, fm_collect_cb, &c) ==
          WD_OK);
    CHECK(c.ok == 1);
    CHECK(wd_dwregion_read_from(&e->reg, from_seq, payload_check_cb,
                                &content_ok) == WD_OK);
    CHECK(content_ok == 1);
    if (count_out != NULL) {
        *count_out = c.count;
    }
}

/* 半路接入视图（from_seq 过滤）：只验计数/连续性/内容。
 * 哈希链无从半路验起（无 prev_hash 起点）——链完整性由 read_from 内部
 * 对 [base, write_ptr) 的全量 replay 保证。 */
static void read_count_only(env_t *e, uint32_t from_seq, uint32_t *count_out)
{
    fm_collect_t c;
    int content_ok = 1;

    fm_collect_reset(&c, 0u, 1000u, 1);
    CHECK(wd_dwregion_read_from(&e->reg, from_seq, fm_collect_cb, &c) ==
          WD_OK);
    CHECK(c.ok == 1);
    CHECK(wd_dwregion_read_from(&e->reg, from_seq, payload_check_cb,
                                &content_ok) == WD_OK);
    CHECK(content_ok == 1);
    if (count_out != NULL) {
        *count_out = c.count;
    }
}

/* 手工构造一个合法锚点（CRC 正确）写入 FRAM 槽 0，槽 1 抹掉——伪造用 */
static void fram_put_anchor(env_t *e, uint32_t write_ptr, uint32_t seq,
                            const uint8_t head[WD_HASH_LEN])
{
    uint8_t *s = e->fram_mem;
    uint32_t crc;

    memset(e->fram_mem, 0xFF, sizeof(e->fram_mem));
    memset(s, 0, WD_ANCHOR_SLOT_SIZE);
    s[0] = (uint8_t)(WD_ANCHOR_MAGIC & 0xFFu);
    s[1] = (uint8_t)((WD_ANCHOR_MAGIC >> 8) & 0xFFu);
    s[2] = (uint8_t)((WD_ANCHOR_MAGIC >> 16) & 0xFFu);
    s[3] = (uint8_t)((WD_ANCHOR_MAGIC >> 24) & 0xFFu);
    s[4] = (uint8_t)(WD_ANCHOR_VERSION & 0xFFu);
    s[5] = (uint8_t)((WD_ANCHOR_VERSION >> 8) & 0xFFu);
    s[6] = 0u;
    s[7] = 0u;
    s[8] = (uint8_t)(write_ptr & 0xFFu);
    s[9] = (uint8_t)((write_ptr >> 8) & 0xFFu);
    s[10] = (uint8_t)((write_ptr >> 16) & 0xFFu);
    s[11] = (uint8_t)((write_ptr >> 24) & 0xFFu);
    s[12] = (uint8_t)(seq & 0xFFu);
    s[13] = (uint8_t)((seq >> 8) & 0xFFu);
    s[14] = (uint8_t)((seq >> 16) & 0xFFu);
    s[15] = (uint8_t)((seq >> 24) & 0xFFu);
    memcpy(s + 16, head, WD_HASH_LEN);
    crc = wd_crc32(s, 48u);
    s[48] = (uint8_t)(crc & 0xFFu);
    s[49] = (uint8_t)((crc >> 8) & 0xFFu);
    s[50] = (uint8_t)((crc >> 16) & 0xFFu);
    s[51] = (uint8_t)((crc >> 24) & 0xFFu);
}

/* =========================================================================
 * C1 首启引导
 * ====================================================================== */
static void test_bootstrap(void)
{
    env_t e;
    uint8_t zero[WD_HASH_LEN];
    wd_status_t st;

    env_init(&e);
    memset(zero, 0, WD_HASH_LEN);

    /* FRAM 未编程 + 空区 → 清白之身：anchor_ok=1 允许首写 */
    st = env_open(&e, 0u, 4096u, 1);
    CHECK(st == WD_OK);
    CHECK(e.reg.anchor_ok == 1);
    CHECK(e.reg.write_ptr == 0u);
    CHECK(e.reg.chain.seq == 0u);
    CHECK(memcmp(e.reg.chain.head, zero, WD_HASH_LEN) == 0);

    /* 无锚点介质的扫描 open：空区也得 OK，但 anchor_ok=0（降级口径诚实） */
    env_init(&e);
    st = env_open(&e, 0u, 4096u, 0);
    CHECK(st == WD_OK);
    CHECK(e.reg.anchor_ok == 0);
}

/* =========================================================================
 * C2 快乐路径 + reboot 连续性 + 深验
 * ====================================================================== */
static void test_happy_path(void)
{
    env_t e;
    uint8_t head[WD_HASH_LEN];
    uint32_t count = 0;
    uint32_t i;
    wd_status_t st;

    env_init(&e);
    st = env_open(&e, 0u, 4096u, 1);
    CHECK(st == WD_OK);

    /* 逐帧 append + sync（真实封印节奏） */
    for (i = 1u; i <= 3u; i++) {
        CHECK(seal_one(&e) == WD_OK);
        CHECK(wd_dwregion_sync(&e.reg) == WD_OK);
    }
    read_verify(&e, 0u, &count);
    CHECK(count == 3u);

    /* reboot：锚点路径恢复，内存态与介质一致 */
    st = env_reboot(&e);
    CHECK(st == WD_OK);
    CHECK(e.reg.anchor_ok == 1);
    CHECK(e.reg.write_ptr == 3u * FRAME);
    CHECK(e.reg.chain.seq == 3u);
    frame_self_hash(&e, 2u, head); /* 第 3 帧（idx 2） */
    CHECK(memcmp(e.reg.chain.head, head, WD_HASH_LEN) == 0);
    read_verify(&e, 0u, &count);
    CHECK(count == 3u);

    /* 续写：seq 连续（4），链延续 */
    CHECK(seal_one(&e) == WD_OK);
    CHECK(wd_dwregion_sync(&e.reg) == WD_OK);
    read_verify(&e, 0u, &count);
    CHECK(count == 4u);

    /* 再 reboot 一次，深验仍然通过 */
    st = env_reboot(&e);
    CHECK(st == WD_OK);
    read_verify(&e, 0u, &count);
    CHECK(count == 4u);
}

/* =========================================================================
 * C3 未提交帧重启丢弃
 * ====================================================================== */
static void test_uncommitted_discard(void)
{
    env_t e;
    uint32_t count = 0;
    wd_status_t st;

    env_init(&e);
    CHECK(env_open(&e, 0u, 4096u, 1) == WD_OK);
    CHECK(seal_one(&e) == WD_OK);
    CHECK(wd_dwregion_sync(&e.reg) == WD_OK);
    CHECK(seal_one(&e) == WD_OK);
    CHECK(wd_dwregion_sync(&e.reg) == WD_OK);
    CHECK(seal_one(&e) == WD_OK);
    CHECK(wd_dwregion_sync(&e.reg) == WD_OK);

    /* 第 4 帧写介质但未 sync（掉电）→ 锚点仍认 3 */
    CHECK(seal_one(&e) == WD_OK);
    st = env_reboot(&e);
    CHECK(st == WD_OK);
    CHECK(e.reg.anchor_ok == 1);
    CHECK(e.reg.write_ptr == 3u * FRAME);
    CHECK(e.reg.chain.seq == 3u);
    read_verify(&e, 0u, &count);
    CHECK(count == 3u);

    /* 续写安全覆写残帧（旧第 4 帧位置），链完好 */
    CHECK(seal_one(&e) == WD_OK);
    CHECK(wd_dwregion_sync(&e.reg) == WD_OK);
    read_verify(&e, 0u, &count);
    CHECK(count == 4u);
}

/* =========================================================================
 * C4 NO_SPACE
 * ====================================================================== */
static void test_no_space(void)
{
    env_t e;

    env_init(&e);
    /* 区只容 2 帧 + 10B 余量（容不下第 3 帧的 100B） */
    CHECK(env_open(&e, 0u, 2u * FRAME + 10u, 1) == WD_OK);
    CHECK(seal_one(&e) == WD_OK);
    CHECK(wd_dwregion_sync(&e.reg) == WD_OK);
    CHECK(seal_one(&e) == WD_OK);
    CHECK(wd_dwregion_sync(&e.reg) == WD_OK);
    CHECK(seal_one(&e) == WD_ERR_NO_SPACE);
    /* 状态未被破坏 */
    CHECK(e.reg.chain.seq == 2u);
    CHECK(e.reg.write_ptr == 2u * FRAME);
}

/* =========================================================================
 * C5 from_seq 过滤
 * ====================================================================== */
static void test_from_seq(void)
{
    env_t e;
    uint32_t count = 0;
    uint32_t i;

    env_init(&e);
    CHECK(env_open(&e, 0u, 4096u, 1) == WD_OK);
    for (i = 1u; i <= 4u; i++) {
        CHECK(seal_one(&e) == WD_OK);
        CHECK(wd_dwregion_sync(&e.reg) == WD_OK);
    }
    /* from_seq=3：只吐 seq>=3 的两帧；from_seq=99：空转不报错 */
    read_count_only(&e, 3u, &count);
    CHECK(count == 2u); /* seq 3,4 */
    read_count_only(&e, 99u, &count);
    CHECK(count == 0u); /* 超出末尾：空转而非报错 */
    read_verify(&e, 1u, &count);
    CHECK(count == 4u);
}

/* =========================================================================
 * C6 四类篡改检测（先提交 4 帧，reboot 后锚点路径必须查出）
 * ====================================================================== */
static void test_tamper_detect(void)
{
    /* payload 篡改 */
    {
        env_t e;
        uint32_t i;
        env_init(&e);
        CHECK(env_open(&e, 0u, 4096u, 1) == WD_OK);
        for (i = 1u; i <= 4u; i++) {
            CHECK(seal_one(&e) == WD_OK);
            CHECK(wd_dwregion_sync(&e.reg) == WD_OK);
        }
        e.bulk_mem[1u * FRAME + HDR_SIZE] ^= 0xFFu; /* 第 2 帧 payload */
        CHECK(env_reboot(&e) == WD_ERR_CHAIN_BROKEN);
    }
    /* self_hash 篡改（伪造封印） */
    {
        env_t e;
        uint32_t i;
        env_init(&e);
        CHECK(env_open(&e, 0u, 4096u, 1) == WD_OK);
        for (i = 1u; i <= 4u; i++) {
            CHECK(seal_one(&e) == WD_OK);
            CHECK(wd_dwregion_sync(&e.reg) == WD_OK);
        }
        e.bulk_mem[1u * FRAME + 48u] ^= 0x80u; /* 第 2 帧 self_hash */
        CHECK(env_reboot(&e) == WD_ERR_CHAIN_BROKEN);
    }
    /* prev_hash 篡改（断链字段，只验 self_hash 自洽抓不到） */
    {
        env_t e;
        uint32_t i;
        env_init(&e);
        CHECK(env_open(&e, 0u, 4096u, 1) == WD_OK);
        for (i = 1u; i <= 4u; i++) {
            CHECK(seal_one(&e) == WD_OK);
            CHECK(wd_dwregion_sync(&e.reg) == WD_OK);
        }
        e.bulk_mem[1u * FRAME + 16u] ^= 0x01u; /* 第 2 帧 prev_hash */
        CHECK(env_reboot(&e) == WD_ERR_CHAIN_BROKEN);
    }
    /* 中段洞（抹 magic）：提交区内有洞 = 静默截链，open 强校验 a 现形 */
    {
        env_t e;
        uint32_t i;
        env_init(&e);
        CHECK(env_open(&e, 0u, 4096u, 1) == WD_OK);
        for (i = 1u; i <= 4u; i++) {
            CHECK(seal_one(&e) == WD_OK);
            CHECK(wd_dwregion_sync(&e.reg) == WD_OK);
        }
        e.bulk_mem[1u * FRAME] ^= 0xFFu; /* 第 2 帧 magic */
        CHECK(env_reboot(&e) == WD_ERR_CHAIN_BROKEN);
    }
}

/* =========================================================================
 * C7 末帧撕写（append 中途掉电）
 * ====================================================================== */
static void test_tear_last_frame(void)
{
    env_t e;
    uint32_t count = 0;

    env_init(&e);
    CHECK(env_open(&e, 0u, 4096u, 1) == WD_OK);
    CHECK(seal_one(&e) == WD_OK);
    CHECK(wd_dwregion_sync(&e.reg) == WD_OK);
    CHECK(seal_one(&e) == WD_OK);
    CHECK(wd_dwregion_sync(&e.reg) == WD_OK);
    CHECK(seal_one(&e) == WD_OK);
    CHECK(wd_dwregion_sync(&e.reg) == WD_OK);

    /* 第 4 帧 append 中掉电：撕写点设在 payload 中段（帧内 84+8） */
    fm_tear_at(&e.bulk, 3u * FRAME + HDR_SIZE + 8u, 16u);
    CHECK(seal_one(&e) == WD_OK); /* 调用方无感知 */
    /* 掉电即重启：未 sync，锚点仍认 3，残帧被无视 */
    CHECK(env_reboot(&e) == WD_OK);
    CHECK(e.reg.anchor_ok == 1);
    CHECK(e.reg.chain.seq == 3u);
    read_verify(&e, 0u, &count);
    CHECK(count == 3u);

    /* 续写覆写残帧 */
    CHECK(seal_one(&e) == WD_OK);
    CHECK(wd_dwregion_sync(&e.reg) == WD_OK);
    read_verify(&e, 0u, &count);
    CHECK(count == 4u);
}

/* =========================================================================
 * C8 sync 中锚点撕写（提交点看似完成，介质上半个新锚点）
 *
 * 3 帧提交后 FRAM 状态：槽0=seq3、槽1=seq2。sync 第 4 帧时锚点目标槽 =
 * seq 更低者 = 槽1；掉电点设在槽1 CRC 区第 2 字节（绝对偏移 52+50=102）：
 * 数据区整段落盘、CRC 只落前半 → 槽1 失配 → load 退回槽0 的 seq=3。
 * ====================================================================== */
static void test_tear_anchor_in_sync(void)
{
    env_t e;
    uint32_t count = 0;

    env_init(&e);
    CHECK(env_open(&e, 0u, 4096u, 1) == WD_OK);
    CHECK(seal_one(&e) == WD_OK);
    CHECK(wd_dwregion_sync(&e.reg) == WD_OK);
    CHECK(seal_one(&e) == WD_OK);
    CHECK(wd_dwregion_sync(&e.reg) == WD_OK);
    CHECK(seal_one(&e) == WD_OK);
    CHECK(wd_dwregion_sync(&e.reg) == WD_OK);
    CHECK(seal_one(&e) == WD_OK);
    /* sync 中途锚点撕写 */
    fm_small_tear_at(&e.fram, 1u * WD_ANCHOR_SLOT_SIZE + 50u, 4u);
    CHECK(wd_dwregion_sync(&e.reg) == WD_OK); /* slot_write 无感知 */

    /* reboot：锚点 = seq3（槽0），第 4 帧成未提交污染 */
    CHECK(env_reboot(&e) == WD_OK);
    CHECK(e.reg.anchor_ok == 1);
    CHECK(e.reg.chain.seq == 3u);
    CHECK(e.reg.write_ptr == 3u * FRAME);
    read_verify(&e, 0u, &count);
    CHECK(count == 3u);

    /* 重新提交第 4 帧，恢复正常 */
    CHECK(seal_one(&e) == WD_OK);
    CHECK(wd_dwregion_sync(&e.reg) == WD_OK);
    read_verify(&e, 0u, &count);
    CHECK(count == 4u);
}

/* =========================================================================
 * C9 reclaim
 * ====================================================================== */
static void test_reclaim(void)
{
    env_t e;
    uint32_t count = 0;
    uint8_t zero[WD_HASH_LEN];

    memset(zero, 0, WD_HASH_LEN);

    /* 整区回收 → 区重置 genesis + 重锚 → 可再写 */
    env_init(&e);
    CHECK(env_open(&e, 0u, 4096u, 1) == WD_OK);
    CHECK(seal_one(&e) == WD_OK);
    CHECK(wd_dwregion_sync(&e.reg) == WD_OK);
    CHECK(seal_one(&e) == WD_OK);
    CHECK(wd_dwregion_sync(&e.reg) == WD_OK);
    CHECK(wd_dwregion_reclaim(&e.reg, 2u) == WD_OK);
    CHECK(e.reg.write_ptr == 0u);
    CHECK(e.reg.chain.seq == 2u); /* 序号不回退（全局单调量） */
    CHECK(memcmp(e.reg.chain.head, zero, WD_HASH_LEN) == 0);
    read_verify(&e, 0u, &count);
    CHECK(count == 0u);
    CHECK(env_reboot(&e) == WD_OK);
    CHECK(e.reg.anchor_ok == 1); /* 空区 + 锚点 seq=0 genesis：清白 */
    CHECK(seal_one(&e) == WD_OK);
    CHECK(wd_dwregion_sync(&e.reg) == WD_OK);
    read_verify(&e, 0u, &count);
    CHECK(count == 1u);

    /* 部分回收拒绝（会连 genesis 一起擦掉，验链失去基准） */
    CHECK(wd_dwregion_reclaim(&e.reg, 0u) == WD_ERR_INVALID_ARG);

    /* 非块对齐拒绝（NAND 擦除必须块对齐） */
    env_init(&e);
    CHECK(env_open(&e, 100u, 512u, 1) == WD_OK); /* base=100 不对齐 */
    CHECK(seal_one(&e) == WD_OK);
    CHECK(wd_dwregion_sync(&e.reg) == WD_OK);
    CHECK(wd_dwregion_reclaim(&e.reg, 1u) == WD_ERR_INVALID_ARG);
}

/* =========================================================================
 * C10 锚点伪造四类（合法 CRC 的假锚点）
 * ====================================================================== */
static void test_anchor_forgery(void)
{
    uint8_t head[WD_HASH_LEN];
    uint8_t zero[WD_HASH_LEN];
    env_t e;
    uint32_t i;

    memset(zero, 0, WD_HASH_LEN);

    /* write_ptr 越界（指向区外） */
    env_init(&e);
    fram_put_anchor(&e, 0x10000u, 3u, zero);
    CHECK(env_open(&e, 0u, 4096u, 1) == WD_ERR_ANCHOR_MISMATCH);

    /* head_hash 与介质末帧不符 */
    env_init(&e);
    CHECK(env_open(&e, 0u, 4096u, 1) == WD_OK);
    for (i = 1u; i <= 3u; i++) {
        CHECK(seal_one(&e) == WD_OK);
        CHECK(wd_dwregion_sync(&e.reg) == WD_OK);
    }
    memset(head, 0x5A, WD_HASH_LEN); /* 不是任何真帧的哈希 */
    fram_put_anchor(&e, 3u * FRAME, 3u, head);
    CHECK(env_reboot(&e) == WD_ERR_ANCHOR_MISMATCH);

    /* seq 与介质末帧不符 */
    frame_self_hash(&e, 2u, head); /* 真 head */
    fram_put_anchor(&e, 3u * FRAME, 5u, head); /* seq 说谎 */
    CHECK(env_reboot(&e) == WD_ERR_ANCHOR_MISMATCH);

    /* 空区但锚点 head 非零（自认非空）。注意 seq=2 本身合法——reclaim
     * 后空链锚点就是高 seq + head 全零；拒绝理由是 head 不对。 */
    env_init(&e);
    memset(head, 0x11, WD_HASH_LEN);
    fram_put_anchor(&e, 0u, 2u, head);
    CHECK(env_open(&e, 0u, 4096u, 1) == WD_ERR_ANCHOR_MISMATCH);
}

/* =========================================================================
 * C11 锚点滞后于介质：前沿外的完整帧 = 未提交污染，可安全覆写
 * ====================================================================== */
static void test_anchor_lags_media(void)
{
    env_t e;
    uint8_t head[WD_HASH_LEN];
    uint32_t count = 0;
    uint32_t i;

    env_init(&e);
    CHECK(env_open(&e, 0u, 4096u, 1) == WD_OK);
    for (i = 1u; i <= 5u; i++) {
        CHECK(seal_one(&e) == WD_OK);
        CHECK(wd_dwregion_sync(&e.reg) == WD_OK);
    }
    /* 伪造一个滞后锚点：只认到第 2 帧（模拟旧提交点 + 掉电前多写了 3 帧） */
    frame_self_hash(&e, 1u, head);
    fram_put_anchor(&e, 2u * FRAME, 2u, head);

    CHECK(env_reboot(&e) == WD_OK);
    CHECK(e.reg.anchor_ok == 1);
    CHECK(e.reg.chain.seq == 2u);
    read_verify(&e, 0u, &count);
    CHECK(count == 2u); /* 前沿外的帧不吐 */

    /* 从 seq=3 续写：覆写旧第 3 帧位置，链完好；旧第 4/5 帧成前沿外污染 */
    CHECK(seal_one(&e) == WD_OK);
    CHECK(wd_dwregion_sync(&e.reg) == WD_OK);
    read_verify(&e, 0u, &count);
    CHECK(count == 3u);
}

/* =========================================================================
 * C12 参数守卫
 * ====================================================================== */
static void test_guards(void)
{
    env_t e;
    wd_media_t bad;

    env_init(&e);
    CHECK(wd_dwregion_open(NULL, &e.bulk.media, 0u, 4096u, &e.fram.media) ==
          WD_ERR_INVALID_ARG);
    CHECK(env_open(&e, 0u, HDR_SIZE, 1) == WD_ERR_INVALID_ARG); /* 容不下一帧 */
    CHECK(env_open(&e, 4090u, 4096u, 1) == WD_ERR_INVALID_ARG); /* 区越界 */
    CHECK(env_open(&e, 0u, 4096u, 1) == WD_OK);
    /* 介质缺 erase → INVALID_ARG */
    bad = e.bulk.media;
    bad.erase = NULL;
    CHECK(wd_dwregion_open(&e.reg, &bad, 0u, 4096u, &e.fram.media) ==
          WD_ERR_INVALID_ARG);
    /* 锚点介质容量不足 */
    {
        fake_small_t tiny;
        fm_small_attach(&tiny, e.fram_mem, 2u * WD_ANCHOR_SLOT_SIZE - 1u);
        CHECK(wd_dwregion_open(&e.reg, &e.bulk.media, 0u, 4096u,
                               &tiny.media) == WD_ERR_INVALID_ARG);
    }
    /* append 守卫 */
    CHECK(wd_dwregion_append(NULL, 1u, "x", 1u) == WD_ERR_INVALID_ARG);
    CHECK(wd_dwregion_append(&e.reg, 1u, NULL, 4u) == WD_ERR_INVALID_ARG);
    {
        static uint8_t big[WD_DWREGION_MAX_PAYLOAD + 1u];
        CHECK(wd_dwregion_append(&e.reg, 1u, big, sizeof(big)) ==
              WD_ERR_INVALID_ARG);
    }
    /* len=0 合法（空 payload 帧） */
    CHECK(wd_dwregion_append(&e.reg, 1u, NULL, 0u) == WD_OK);
    /* sync / read_from / reclaim 守卫 */
    CHECK(wd_dwregion_sync(NULL) == WD_ERR_INVALID_ARG);
    CHECK(wd_dwregion_read_from(NULL, 0u, fm_collect_cb, NULL) ==
          WD_ERR_INVALID_ARG);
    CHECK(wd_dwregion_read_from(&e.reg, 0u, NULL, NULL) ==
          WD_ERR_INVALID_ARG);
    CHECK(wd_dwregion_reclaim(NULL, 0u) == WD_ERR_INVALID_ARG);
}

/* =========================================================================
 * C13 append 写失败：内存态不推进
 * ====================================================================== */
static void test_append_io_fail(void)
{
    env_t e;
    uint32_t count = 0;

    env_init(&e);
    CHECK(env_open(&e, 0u, 4096u, 1) == WD_OK);
    CHECK(seal_one(&e) == WD_OK);
    CHECK(wd_dwregion_sync(&e.reg) == WD_OK);
    CHECK(seal_one(&e) == WD_OK);
    CHECK(wd_dwregion_sync(&e.reg) == WD_OK);

    /* 介质硬故障：append 失败且内存态不动（残帧留在旧提交点之后） */
    fm_fail_next_io(&e.bulk);
    CHECK(seal_one(&e) == WD_ERR_IO);
    CHECK(e.reg.chain.seq == 2u);
    CHECK(e.reg.write_ptr == 2u * FRAME);

    /* 恢复后可继续，seq 连续 */
    CHECK(seal_one(&e) == WD_OK);
    CHECK(wd_dwregion_sync(&e.reg) == WD_OK);
    read_verify(&e, 0u, &count);
    CHECK(count == 3u);
}

/* =========================================================================
 * C14 media->sync 失败：锚点不推进
 * 反证方式：3 帧 append 后 sync 失败（bulk io_fail）→ reboot 后若锚点
 * 推进过就会走锚点路径（anchor_ok=1）；实际锚点从未更新（仍 0xFF），
 * reboot 走扫描降级（anchor_ok=0）——反证锚点没动。
 * ====================================================================== */
static void test_sync_io_fail(void)
{
    env_t e;
    uint32_t count = 0;

    env_init(&e);
    CHECK(env_open(&e, 0u, 4096u, 1) == WD_OK);
    CHECK(seal_one(&e) == WD_OK);
    CHECK(seal_one(&e) == WD_OK);
    CHECK(seal_one(&e) == WD_OK);
    fm_fail_next_io(&e.bulk);
    CHECK(wd_dwregion_sync(&e.reg) == WD_ERR_IO); /* 锚点不更新 */

    CHECK(env_reboot(&e) == WD_OK);
    CHECK(e.reg.anchor_ok == 0); /* 反证：锚点没推进过 */
    read_verify(&e, 0u, &count);
    CHECK(count == 3u); /* 无锚点时扫描降级仍能救回（但禁写，见 vbus 纪律） */

    /* reclaim 重锚后恢复正常 */
    CHECK(wd_dwregion_reclaim(&e.reg, 3u) == WD_OK);
    CHECK(env_reboot(&e) == WD_OK);
    CHECK(e.reg.anchor_ok == 1);
    CHECK(e.reg.chain.seq == 3u); /* 序号不回退 */
    CHECK(seal_one(&e) == WD_OK);
    CHECK(wd_dwregion_sync(&e.reg) == WD_OK);
    read_verify(&e, 0u, &count);
    CHECK(count == 1u);
}

int main(void)
{
    printf("=== S1-2 测试：直写持久化区（含掉电矩阵）===\n");
test_bootstrap();
test_happy_path();
test_uncommitted_discard();
test_no_space();
test_from_seq();
test_tamper_detect();
test_tear_last_frame();
test_tear_anchor_in_sync();
test_reclaim();
test_anchor_forgery();
test_anchor_lags_media();
test_guards();
test_append_io_fail();
test_sync_io_fail();
    printf("=== 结果: %d checks, %d failures ===\n", g_checks, g_failures);
    return (g_failures == 0) ? 0 : 1;
}
