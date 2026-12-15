/*
 * test_spo2.c - PLX Continuous Measurement（0x2A5E）解析测试（x86）
 *
 * 覆盖：
 *   1) 最小合法包 / 0.1% 步进归一 / 百分比直编
 *   2) SFLOAT 边界：NaN、NRes、+INF、-INF 一律拒收；负尾数、指数非零
 *   3) 截断与畸形：每个字段缺字节都整包拒收，不返回部分结果
 *   4) 状态位语义：Unavailable / Invalid / LowPerfusion / Unconnected / Displaced
 *   5) 字段跳过：Fast / Slow / PAI 存在时的游标推进
 *
 * 构建与运行（在 html/x86-emu 下）：
 *   gcc -std=c11 -Wall -Wextra -Wpedantic -I../../fw/inc \
 *       test_spo2.c ../../fw/src/ble_spo2.c -o test_spo2 && ./test_spo2
 *
 * 退出码：0 = 全部通过；1 = 有失败。
 */

#include <stdio.h>
#include <string.h>

#include "ble_spo2.h"

static int g_checks = 0;
static int g_failures = 0;

#define CHECK(cond, msg)                                                        \
    do {                                                                        \
        g_checks++;                                                             \
        if (!(cond)) {                                                          \
            g_failures++;                                                       \
            printf("  FAIL: %s (line %d)\n", (msg), __LINE__);                   \
        }                                                                       \
    } while (0)

/* 构造 IEEE-11073 16-bit SFLOAT 原始值 */
static uint16_t mk_sfloat(int mant, int exp) {
    return (uint16_t)(((uint16_t)(exp & 0x0F) << 12) | ((uint16_t)(mant & 0x0FFF)));
}

static void put_u16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
}

/* ---- 1. 基本合法包 ---- */
static void test_basic(void) {
    uint8_t buf[16];
    ble_spo2_t o;
    wd_status_t st;

    printf("[1] 基本合法包\n");

    /* flags=0x01，SpO2=97%，PR=72 */
    buf[0] = 0x01;
    put_u16(buf + 1, mk_sfloat(97, 0));
    put_u16(buf + 3, mk_sfloat(72, 0));
    st = ble_spo2_parse(buf, 5, &o);
    CHECK(st == WD_OK, "最小包解析成功");
    CHECK(o.has_normal, "has_normal");
    CHECK(o.spo2_percent == 97, "SpO2 = 97%");
    CHECK(o.pulse_rate == 72, "PR = 72");
    CHECK(o.usable, "无状态位时视为可用");
    CHECK(!o.contact_supported, "无 DS 时 contact_supported=false");

    /* 0.1% 步进：970 → 97%（PR 单位是 bpm，没有 0.1 步进，仍是 72） */
    buf[0] = 0x01;
    put_u16(buf + 1, mk_sfloat(970, 0));
    put_u16(buf + 3, mk_sfloat(72, 0));
    st = ble_spo2_parse(buf, 5, &o);
    CHECK(st == WD_OK, "0.1% 步进解析成功");
    CHECK(o.spo2_percent == 97, "970 → 97%（步进归一）");
    CHECK(o.pulse_rate == 72, "PR 不受步进归一影响");

    /* 指数非零：mantissa=999, exp=-1 → 99.9 → 100 */
    buf[0] = 0x01;
    put_u16(buf + 1, mk_sfloat(999, -1));
    put_u16(buf + 3, mk_sfloat(655, -1));
    st = ble_spo2_parse(buf, 5, &o);
    CHECK(st == WD_OK, "负指数解析成功");
    CHECK(o.spo2_percent == 100, "99.9 → 100（四舍五入）");
    CHECK(o.pulse_rate == 66, "65.5 → 66");
}

/* ---- 2. SFLOAT 特殊值与越界 ---- */
static void test_sfloat_specials(void) {
    uint8_t buf[8];
    ble_spo2_t o;
    wd_status_t st;

    printf("[2] SFLOAT 特殊值与越界\n");

    buf[0] = 0x01;
    put_u16(buf + 1, 0x07FF); /* NaN */
    put_u16(buf + 3, mk_sfloat(72, 0));
    st = ble_spo2_parse(buf, 5, &o);
    CHECK(st == WD_ERR_VERSION_MISMATCH, "NaN 编码整包拒收");
    CHECK(o.spo2_percent == 0 && o.pulse_rate == 0, "失败时输出已清零");

    put_u16(buf + 1, mk_sfloat(97, 0));
    put_u16(buf + 3, 0x0800); /* NRes */
    st = ble_spo2_parse(buf, 5, &o);
    CHECK(st == WD_ERR_VERSION_MISMATCH, "NRes 编码整包拒收");

    put_u16(buf + 3, 0x07FE); /* +INF */
    st = ble_spo2_parse(buf, 5, &o);
    CHECK(st == WD_ERR_VERSION_MISMATCH, "+INF 编码整包拒收");

    /* SpO2 超出合理区间：1500 视为 150%（> 1000 上限 * 10 也不成立） */
    put_u16(buf + 1, mk_sfloat(1500, 0));
    put_u16(buf + 3, mk_sfloat(72, 0));
    st = ble_spo2_parse(buf, 5, &o);
    CHECK(st == WD_ERR_VERSION_MISMATCH, "SpO2=1500 判脏包");

    /* 负 SpO2（尾数补码）：-5% */
    put_u16(buf + 1, mk_sfloat(-5, 0));
    st = ble_spo2_parse(buf, 5, &o);
    CHECK(st == WD_ERR_VERSION_MISMATCH, "负 SpO2 判脏包");

    /* PR 为 0：不合理 */
    put_u16(buf + 1, mk_sfloat(97, 0));
    put_u16(buf + 3, mk_sfloat(0, 0));
    st = ble_spo2_parse(buf, 5, &o);
    CHECK(st == WD_ERR_VERSION_MISMATCH, "PR=0 判脏包");
}

/* ---- 3. 截断与畸形 ---- */
static void test_truncation(void) {
    uint8_t buf[16];
    ble_spo2_t o;
    wd_status_t st;

    printf("[3] 截断与畸形\n");

    st = ble_spo2_parse(NULL, 5, &o);
    CHECK(st == WD_ERR_INVALID_ARG, "data 为空");
    st = ble_spo2_parse(buf, 0, &o);
    CHECK(st == WD_ERR_INVALID_ARG, "len=0");

    buf[0] = 0x01;
    put_u16(buf + 1, mk_sfloat(97, 0));
    st = ble_spo2_parse(buf, 3, &o); /* 只有 SpO2，缺 PR */
    CHECK(st == WD_ERR_INVALID_ARG, "SpO2PR 缺一半 → 拒收");

    /* flags 声明 MS 存在但只有 flags */
    buf[0] = 0x08;
    st = ble_spo2_parse(buf, 1, &o);
    CHECK(st == WD_ERR_INVALID_ARG, "声明 MS 但无字节");

    /* flags 声明 DS 存在但只有 2 字节 */
    buf[0] = 0x10;
    buf[1] = 0x00;
    buf[2] = 0x00;
    buf[3] = 0x00;
    st = ble_spo2_parse(buf, 3, &o);
    CHECK(st == WD_ERR_INVALID_ARG, "DS 需 3 字节，给 2 字节");
}

/* ---- 4. 状态位语义 ---- */
static void test_status_bits(void) {
    uint8_t buf[16];
    ble_spo2_t o;

    printf("[4] 状态位语义\n");

    /* 基础：normal + DS，DS 全 0 */
    buf[0] = 0x01 | 0x10;
    put_u16(buf + 1, mk_sfloat(97, 0));
    put_u16(buf + 3, mk_sfloat(72, 0));
    buf[5] = 0x00;
    buf[6] = 0x00;
    buf[7] = 0x00;
    CHECK(ble_spo2_parse(buf, 8, &o) == WD_OK, "normal+DS 解析成功");
    CHECK(o.usable, "DS 干净 → 可用");
    CHECK(o.contact_supported && o.contact_detected, "DS 存在且未脱开");

    /* DS bit5 Low Perfusion */
    buf[5] = 0x20;
    CHECK(ble_spo2_parse(buf, 8, &o) == WD_OK, "LowPerfusion 解析成功");
    CHECK(o.low_perfusion, "low_perfusion 置位");
    CHECK(o.usable, "低灌注仍可用（只降权，不丢弃）");

    /* DS bit11 Sensor Unconnected */
    buf[5] = 0x00;
    buf[6] = 0x08;
    CHECK(ble_spo2_parse(buf, 8, &o) == WD_OK, "Unconnected 解析成功");
    CHECK(o.sensor_unconnected, "sensor_unconnected 置位");
    CHECK(!o.contact_detected, "脱开 → contact_detected=false");
    CHECK(!o.usable, "脱开 → 不可用");

    /* DS bit13 Sensor Displaced */
    buf[6] = 0x20;
    CHECK(ble_spo2_parse(buf, 8, &o) == WD_OK, "Displaced 解析成功");
    CHECK(o.sensor_displaced, "sensor_displaced 置位");
    CHECK(!o.usable, "移位 → 不可用");

    /* MS bit8 Measurement Unavailable */
    buf[0] = 0x01 | 0x08;
    put_u16(buf + 1, mk_sfloat(97, 0));
    put_u16(buf + 3, mk_sfloat(72, 0));
    buf[5] = 0x00;
    buf[6] = 0x01;
    CHECK(ble_spo2_parse(buf, 7, &o) == WD_OK, "MS Unavailable 解析成功");
    CHECK(o.measurement_unavailable, "measurement_unavailable 置位");
    CHECK(!o.usable, "Unavailable → 不可用");

    /* MS bit10 Invalid */
    buf[5] = 0x00;
    buf[6] = 0x04;
    CHECK(ble_spo2_parse(buf, 7, &o) == WD_OK, "MS Invalid 解析成功");
    CHECK(o.invalid_detected, "invalid_detected 置位");
    CHECK(!o.usable, "Invalid → 不可用");
}

/* ---- 5. 字段跳过：Fast / Slow / PAI ---- */
static void test_field_skipping(void) {
    uint8_t buf[24];
    ble_spo2_t o;
    size_t n = 0;

    printf("[5] 字段跳过\n");

    /* flags: normal + fast + slow + MS + DS + PAI */
    buf[n++] = 0x01 | 0x02 | 0x04 | 0x08 | 0x10 | 0x20;
    put_u16(buf + n, mk_sfloat(97, 0)); n += 2;
    put_u16(buf + n, mk_sfloat(72, 0)); n += 2;
    put_u16(buf + n, mk_sfloat(96, 0)); n += 2;  /* fast */
    put_u16(buf + n, mk_sfloat(70, 0)); n += 2;
    put_u16(buf + n, mk_sfloat(98, 0)); n += 2;  /* slow */
    put_u16(buf + n, mk_sfloat(74, 0)); n += 2;
    buf[n++] = 0x00; buf[n++] = 0x00;            /* MS */
    buf[n++] = 0x00; buf[n++] = 0x00; buf[n++] = 0x00; /* DS */
    put_u16(buf + n, mk_sfloat(1000, -2)); n += 2;     /* PAI = 10.00 */

    CHECK(ble_spo2_parse(buf, n, &o) == WD_OK, "六字段全存在时游标正确");
    CHECK(o.spo2_percent == 97 && o.pulse_rate == 72, "normal 取第一对");
    CHECK(o.has_fast && o.spo2_fast == 96 && o.pr_fast == 70, "fast 正确");
    CHECK(o.has_slow && o.spo2_slow == 98 && o.pr_slow == 74, "slow 正确");
    CHECK(o.usable, "可用");

    /* 去掉 PAI 的最后两字节 → 应拒收 */
    CHECK(ble_spo2_parse(buf, n - 2, &o) == WD_ERR_INVALID_ARG, "PAI 截断 → 拒收");

    /* 只有 flags、无任何观测对 */
    buf[0] = 0x00;
    CHECK(ble_spo2_parse(buf, 1, &o) == WD_OK, "空包解析成功（无观测对）");
    CHECK(!o.has_normal && !o.usable, "空包不可用且无 normal");
}

int main(void) {
    printf("=== PLX 0x2A5E 解析测试 ===\n");
    test_basic();
    test_sfloat_specials();
    test_truncation();
    test_status_bits();
    test_field_skipping();
    printf("=== 结果: %d checks, %d failures ===\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
