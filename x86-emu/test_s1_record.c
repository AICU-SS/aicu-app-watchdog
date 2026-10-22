/*
 * test_s1_record.c - N3 见证记录格式测试套件（x86）
 *
 * 覆盖：
 *   R1 定点转换（×100 饱和，线格式不出现 float）
 *   R2 build/parse 全字段 round-trip + 空负载 + build 重算 CRC
 *   R3 四类拒载：magic 错 / 版本不符 / CRC 失配 / 截断与负载越界
 *   R4 参数守卫：clock_trust 三态值域 / payload 超限 / out 容量
 *   R5 端到端：记录作为帧 payload 住进直写区，reboot 后取出解析
 *      ——证明「记录住进见证链」闭环（N2 移交包的组成单元同此路径）
 *
 * 构建与运行：
 *   gcc -std=c11 -Wall -Wextra -Wpedantic -I../firmware/inc \
 *       test_s1_record.c ../firmware/src/wd_record.c \
 *       ../firmware/src/wd_crc32.c ../firmware/src/wd_dwregion.c \
 *       ../firmware/src/wd_anchor.c ../firmware/src/wd_chain.c \
 *       ../firmware/src/wd_sha256.c -o test_s1_record && ./test_s1_record
 *
 * 退出码：0 = 全部通过；1 = 有失败。
 */

#include <stdio.h>
#include <string.h>

#include "wd_anchor.h"
#include "wd_crc32.h"
#include "wd_dwregion.h"
#include "wd_record.h"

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
 * R1 定点转换
 * ====================================================================== */
static void test_fixed(void)
{
    CHECK(wd_record_fixed16(1.0f) == 100);
    CHECK(wd_record_fixed16(-0.01f) == -1);
    CHECK(wd_record_fixed16(0.0f) == 0);
    CHECK(wd_record_fixed16(12.34f) == 1234); /* 截断，行为锁定 */
    /* 饱和（±327.67） */
    CHECK(wd_record_fixed16(400.0f) == 32767);
    CHECK(wd_record_fixed16(-400.0f) == -32768);
    CHECK(wd_record_fixed16(327.67f) == 32767);
    /* int32 版（integral 用） */
    CHECK(wd_record_fixed32(50.0f) == 5000);
    CHECK(wd_record_fixed32(-1234.5f) == -123450);
    /* 往返 */
    CHECK(wd_record_fixed16_to_float(1234) == 12.34f);
    CHECK(wd_record_fixed32_to_float(-123450) == -1234.5f);
    CHECK(wd_record_fixed16_to_float(0) == 0.0f);
}

/* =========================================================================
 * R2 round-trip
 * ====================================================================== */
static void fill_record(wd_record_t *r)
{
    memset(r, 0, sizeof(*r));
    r->magic = WD_RECORD_MAGIC;
    r->version = WD_RECORD_VERSION;
    r->type = WD_REC_TYPE_ALARM;
    r->clock_trust = (uint8_t)WD_CLOCK_EXTRAPOLATED;
    r->flags = 0u;
    r->ts = 1755000000u;
    r->hr = 128;
    r->dot1_x100 = 85;        /* 0.85 次/帧 */
    r->dot2_x100 = -20;       /* -0.20 */
    r->threshold_x100 = 10000;/* 100.0 */
    r->integral_x100 = 1530;  /* 15.30 */
    r->below_frames = 42;
    r->alarm_level = 2;
    r->attrib_time_ms = 37;
    r->attrib_basis = WD_ATTRIB_BASIS_PPG | WD_ATTRIB_BASIS_TIME;
    r->attrib_tokens = 1024;
    r->attrib_result = WD_ATTRIB_RESULT_DANGER;
    r->crc32 = 0xDEADBEEFu; /* build 必须重算，不信任调用方 */
}

static void test_roundtrip(void)
{
    wd_record_t r, out;
    uint8_t buf[WD_RECORD_HEAD_SIZE + 64];
    const uint8_t *pl = NULL;
    size_t plen = 0;
    size_t olen = 0;
    static const char payload[] = "notify:family:ack=1";
    wd_status_t st;

    fill_record(&r);
    st = wd_record_build(&r, payload, sizeof(payload), buf, sizeof(buf),
                         &olen);
    CHECK(st == WD_OK);
    CHECK(olen == WD_RECORD_HEAD_SIZE + sizeof(payload));

    st = wd_record_parse(buf, olen, &out, &pl, &plen);
    CHECK(st == WD_OK);
    CHECK(out.magic == WD_RECORD_MAGIC);
    CHECK(out.version == WD_RECORD_VERSION);
    CHECK(out.type == WD_REC_TYPE_ALARM);
    CHECK(out.clock_trust == (uint8_t)WD_CLOCK_EXTRAPOLATED);
    CHECK(out.ts == 1755000000u);
    CHECK(out.hr == 128);
    CHECK(out.dot1_x100 == 85);
    CHECK(out.dot2_x100 == -20);
    CHECK(out.threshold_x100 == 10000);
    CHECK(out.integral_x100 == 1530);
    CHECK(out.below_frames == 42);
    CHECK(out.alarm_level == 2);
    CHECK(out.attrib_time_ms == 37);
    CHECK(out.attrib_basis == (WD_ATTRIB_BASIS_PPG | WD_ATTRIB_BASIS_TIME));
    CHECK(out.attrib_tokens == 1024);
    CHECK(out.attrib_result == WD_ATTRIB_RESULT_DANGER);
    CHECK(out.crc32 != 0xDEADBEEFu); /* build 重算过 */
    CHECK(plen == sizeof(payload));
    CHECK(pl != NULL && memcmp(pl, payload, plen) == 0);

    /* 空负载合法（通知/快照类记录可无负载） */
    st = wd_record_build(&r, NULL, 0u, buf, sizeof(buf), &olen);
    CHECK(st == WD_OK);
    st = wd_record_parse(buf, olen, &out, &pl, &plen);
    CHECK(st == WD_OK);
    CHECK(plen == 0u);
    CHECK(pl == NULL);
}

/* =========================================================================
 * R3 四类拒载
 * ====================================================================== */
static void test_rejects(void)
{
    wd_record_t r, out;
    uint8_t buf[WD_RECORD_HEAD_SIZE + 16];
    size_t olen = 0;
    const uint8_t *pl = NULL;
    size_t plen = 0;

    fill_record(&r);
    CHECK(wd_record_build(&r, "xy", 2u, buf, sizeof(buf), &olen) == WD_OK);

    /* magic 错（放错容器）→ INVALID_ARG */
    buf[0] ^= 0xFFu;
    CHECK(wd_record_parse(buf, olen, &out, &pl, &plen) ==
          WD_ERR_INVALID_ARG);
    buf[0] ^= 0xFFu;

    /* 版本不符 → VERSION_MISMATCH（version 检查先于 CRC，精确命中） */
    buf[4] = (uint8_t)(WD_RECORD_VERSION + 1u);
    CHECK(wd_record_parse(buf, olen, &out, &pl, &plen) ==
          WD_ERR_VERSION_MISMATCH);
    buf[4] = (uint8_t)WD_RECORD_VERSION;

    /* CRC 失配（改 ts，CRC 区内）→ CHAIN_BROKEN */
    buf[16] ^= 0x01u;
    CHECK(wd_record_parse(buf, olen, &out, &pl, &plen) ==
          WD_ERR_CHAIN_BROKEN);
    buf[16] ^= 0x01u;

    /* 截断（55B < 56B 定长）→ INVALID_ARG */
    CHECK(wd_record_parse(buf, WD_RECORD_HEAD_SIZE - 1u, &out, &pl, &plen) ==
          WD_ERR_INVALID_ARG);

    /* 负载越界：记录声称 2B 负载，但调用方只给定长部分（如从链上取出
     * 时被截断）→ INVALID_ARG。注意改 payload_len 字段本身会先被 CRC
     * 抓住（定长头完整性先于长度检查），故越界只能由 buf_len 构造。 */
    CHECK(wd_record_parse(buf, WD_RECORD_HEAD_SIZE, &out, &pl, &plen) ==
          WD_ERR_INVALID_ARG);

    /* 还原后应恢复可解析 */
    CHECK(wd_record_parse(buf, olen, &out, &pl, &plen) == WD_OK);
}

/* =========================================================================
 * R4 参数守卫
 * ====================================================================== */
static void test_guards(void)
{
    wd_record_t r;
    uint8_t buf[WD_RECORD_HEAD_SIZE + WD_RECORD_MAX_PAYLOAD + 8];
    uint8_t small[WD_RECORD_HEAD_SIZE - 1u];
    size_t olen = 0;

    fill_record(&r);
    /* clock_trust 三态之外 → INVALID_ARG */
    r.clock_trust = 3u;
    CHECK(wd_record_build(&r, NULL, 0u, buf, sizeof(buf), &olen) ==
          WD_ERR_INVALID_ARG);
    r.clock_trust = (uint8_t)WD_CLOCK_SYNCED;
    CHECK(wd_record_build(&r, NULL, 0u, buf, sizeof(buf), &olen) == WD_OK);

    /* payload 超限（永世放不下）→ INVALID_ARG */
    {
        static uint8_t big[WD_RECORD_MAX_PAYLOAD + 1u];
        CHECK(wd_record_build(&r, big, sizeof(big), buf, sizeof(buf),
                              &olen) == WD_ERR_INVALID_ARG);
    }
    /* NULL payload + len>0 → INVALID_ARG */
    CHECK(wd_record_build(&r, NULL, 4u, buf, sizeof(buf), &olen) ==
          WD_ERR_INVALID_ARG);
    /* out 容量不足 → NO_SPACE */
    CHECK(wd_record_build(&r, "abcd", 4u, small, sizeof(small), &olen) ==
          WD_ERR_NO_SPACE);
    /* parse 参数守卫 */
    CHECK(wd_record_parse(NULL, 100u, &r, NULL, NULL) == WD_ERR_INVALID_ARG);
    CHECK(wd_record_parse(buf, 100u, NULL, NULL, NULL) == WD_ERR_INVALID_ARG);
    /* payload/len 出参可空（只要 rec 非空） */
    CHECK(wd_record_parse(buf, 100u, &r, NULL, NULL) == WD_OK);
}

/* =========================================================================
 * R5 端到端：记录住进见证链
 * ====================================================================== */
static void record_from_chain_cb(uint32_t seq, uint32_t ts, const void *payload,
                                 size_t len, const uint8_t hash[WD_HASH_LEN],
                                 void *user)
{
    wd_record_t rec;
    const uint8_t *pl = NULL;
    size_t plen = 0;
    int *ok = (int *)user;

    (void)seq;
    (void)ts;
    (void)hash;
    if (wd_record_parse((const uint8_t *)payload, len, &rec, &pl, &plen) !=
        WD_OK) {
        *ok = 0;
        return;
    }
    /* 关键字段必须在链上原样取出 */
    if (rec.type != WD_REC_TYPE_ALARM || rec.hr != 128 ||
        rec.integral_x100 != 1530 || rec.attrib_tokens != 1024 ||
        rec.clock_trust != (uint8_t)WD_CLOCK_EXTRAPOLATED) {
        *ok = 0;
    }
}

static void test_end_to_end(void)
{
    fake_bulk_t bulk;
    fake_small_t fram;
    uint8_t bulk_mem[4096];
    uint8_t fram_mem[2u * WD_ANCHOR_SLOT_SIZE];
    wd_dwregion_t reg;
    wd_record_t r;
    uint8_t recbuf[WD_RECORD_HEAD_SIZE + 32];
    size_t reclen = 0;
    int ok = 1;

    memset(bulk_mem, 0xFF, sizeof(bulk_mem));
    memset(fram_mem, 0xFF, sizeof(fram_mem));
    fm_bulk_attach(&bulk, bulk_mem, (uint32_t)sizeof(bulk_mem), 512u, 1u);
    fm_small_attach(&fram, fram_mem, (uint32_t)sizeof(fram_mem));

    fill_record(&r);
    CHECK(wd_record_build(&r, "notify:family", 14u, recbuf, sizeof(recbuf),
                          &reclen) == WD_OK);

    CHECK(wd_dwregion_open(&reg, &bulk.media, 0u, 4096u, &fram.media) ==
          WD_OK);
    /* 记录线格式整体作为帧 payload 封印 */
    CHECK(wd_dwregion_append(&reg, r.ts, recbuf, reclen) == WD_OK);
    CHECK(wd_dwregion_sync(&reg) == WD_OK);

    /* reboot（掉电重上电）后原样取出 */
    CHECK(wd_dwregion_open(&reg, &bulk.media, 0u, 4096u, &fram.media) ==
          WD_OK);
    CHECK(wd_dwregion_read_from(&reg, 0u, record_from_chain_cb, &ok) ==
          WD_OK);
    CHECK(ok == 1);
}

int main(void)
{
    printf("=== N3 测试：见证记录格式 ===\n");
    test_fixed();
    test_roundtrip();
    test_rejects();
    test_guards();
    test_end_to_end();
    printf("=== 结果: %d checks, %d failures ===\n", g_checks, g_failures);
    return (g_failures == 0) ? 0 : 1;
}
