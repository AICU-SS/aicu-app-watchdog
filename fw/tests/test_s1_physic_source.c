/*
 * tests/test_s1_physic_source.c - Phase 4 渠道→量纲匹配测试
 *
 * 覆盖：
 *   [A] wd_physic_match_source 查表矩阵（5 metric × 多 source）
 *   [B] ambient 默认无效 + set_ambient 设置 + NaN 防御
 *   [C] 组合升级：WARN + 极寒环境 → DANGER
 *   [D] 纪律：ambient 单独无效（只是辅助，不单独触发报警）
 *
 * 构建与运行（见 ../README.md）：
 *   gcc -std=c11 -Wall -Wextra -Isrc tests/test_s1_physic_source.c \
 *       src/wd_physic.c -o test_s1_physic_source && ./test_s1_physic_source
 */

#include <stdio.h>
#include <math.h>
#include "wd_physic.h"
#include "aicu_bus_protocol.h"  /* 带 SRC_* 枚举值 */

static int g_checks  = 0;
static int g_failures = 0;

#define CHECK(cond)                                                     \
    do {                                                                \
        g_checks++;                                                     \
        if (!(cond)) {                                                  \
            g_failures++;                                               \
            printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);    \
        }                                                               \
    } while (0)

/* =========================================================================
 * [A] match_source 查表矩阵
 *
 * 纪律（F27 §4）：
 *   HR_BPM   ← 只允许 SRC_HRS（0x12，BLE 心率服务）
 *   TEMP_BODY ← 允许 SRC_PLX（0x13，BLE PLX）或 SRC_BLE_PROXY（0x21）
 *   TEMP_AMB  ← 允许 SRC_DHT（0x11）或 SRC_WIFI_API（0x20）
 *   SPO2_PCT  ← 只允许 SRC_PLX（0x13）
 *
 * 关键反例：SRC_WIFI_API 温度不能进体温判决（量纲语义不同）
 * ======================================================================= */
static void test_match_source(void)
{
    printf("[A] match_source 查表矩阵（Phase 4）\n");

    /* --- HR_BPM --- */
    CHECK(wd_physic_match_source(0x12 /* SRC_HRS */, WD_METRIC_HR_BPM) == 1);
    CHECK(wd_physic_match_source(0x13 /* SRC_PLX */, WD_METRIC_HR_BPM) == 0);
    CHECK(wd_physic_match_source(0x20 /* SRC_WIFI_API */, WD_METRIC_HR_BPM) == 0);
    CHECK(wd_physic_match_source(0x03 /* SRC_PIR */, WD_METRIC_HR_BPM) == 0);

    /* --- TEMP_BODY（体温）--- */
    CHECK(wd_physic_match_source(0x13 /* SRC_PLX */, WD_METRIC_TEMP_BODY) == 1);
    CHECK(wd_physic_match_source(0x21 /* SRC_BLE_PROXY */, WD_METRIC_TEMP_BODY) == 1);
    CHECK(wd_physic_match_source(0x11 /* SRC_DHT */, WD_METRIC_TEMP_BODY) == 0);
    CHECK(wd_physic_match_source(0x20 /* SRC_WIFI_API */, WD_METRIC_TEMP_BODY) == 0);  /* ★ 关键反例 */

    /* --- TEMP_AMB（环境温度）--- */
    CHECK(wd_physic_match_source(0x11 /* SRC_DHT */, WD_METRIC_TEMP_AMB) == 1);
    CHECK(wd_physic_match_source(0x20 /* SRC_WIFI_API */, WD_METRIC_TEMP_AMB) == 1);
    CHECK(wd_physic_match_source(0x13 /* SRC_PLX */, WD_METRIC_TEMP_AMB) == 0);
    CHECK(wd_physic_match_source(0x21 /* SRC_BLE_PROXY */, WD_METRIC_TEMP_AMB) == 0);

    /* --- SPO2_PCT --- */
    CHECK(wd_physic_match_source(0x13 /* SRC_PLX */, WD_METRIC_SPO2_PCT) == 1);
    CHECK(wd_physic_match_source(0x12 /* SRC_HRS */, WD_METRIC_SPO2_PCT) == 0);
    CHECK(wd_physic_match_source(0x20 /* SRC_WIFI_API */, WD_METRIC_SPO2_PCT) == 0);

    /* --- UNKNOWN metric / source --- */
    CHECK(wd_physic_match_source(0x13 /* SRC_PLX */, WD_METRIC_UNKNOWN) == 0);
    CHECK(wd_physic_match_source(0x00, WD_METRIC_HR_BPM) == 0);
    CHECK(wd_physic_match_source(0xFF, WD_METRIC_TEMP_BODY) == 0);  /* 未定义 source */
}

/* =========================================================================
 * [B] ambient 默认无效 + set_ambient 设置 + NaN 防御
 * ======================================================================= */
static void test_ambient_default(void)
{
    printf("[B] ambient 默认值与 set_ambient（Phase 4）\n");

    wd_physic_field_t f;
    wd_physic_init(&f, 100.0f);

    /* init 后 ambient_valid 默认 0（无效） */
    CHECK(f.ambient_valid == 0);
    CHECK(f.ambient_temp_c == WD_PHYSIC_AMBIENT_INVALID);

    /* set_ambient 正常设置 */
    wd_physic_set_ambient(&f, -3.5f);
    CHECK(f.ambient_valid == 1);
    CHECK(f.ambient_temp_c == -3.5f);

    /* 设成哨兵值 → 回到无效 */
    wd_physic_set_ambient(&f, WD_PHYSIC_AMBIENT_INVALID);
    CHECK(f.ambient_valid == 0);

    /* NULL field → 安全返回（不崩） */
    wd_physic_set_ambient(NULL, -5.0f);  /* 无 CHECK：能跑过去就算对 */

    /* NaN 防御：用 0.0/0.0 生成 NaN */
    volatile float zero = 0.0f;
    float nan_val = zero / zero;
    wd_physic_set_ambient(&f, nan_val);
    CHECK(f.ambient_valid == 0);
}

/* =========================================================================
 * [C] 组合升级：已经 WARN/DANGER + 极寒环境 → 强制 DANGER
 * ======================================================================= */
static void test_combo_upgrade(void)
{
    printf("[C] 组合升级：WARN + 极寒 → DANGER（Phase 4）\n");

    wd_physic_params_t params;
    wd_physic_params_default(&params);
    wd_physic_field_t f;
    wd_physic_init(&f, 100.0f);

    /* 先通过一条心率序列把判决推到 WARN（用 test_s0 的 ramp 序列） */
    const int ramp[] = {
        75, 76, 74, 77, 80, 85, 92, 100, 110, 122, 130, 135,
        128, 120, 105, 90, 82, 78, 75
    };
    for (size_t i = 0; i < sizeof(ramp)/sizeof(ramp[0]); i++) {
        wd_physic_update(&f, ramp[i], &params);
        wd_physic_judge(&f, &params);
    }

    /* 此时已在 DANGER（和 test_s0 对齐） */
    CHECK(f.alarm_level == WD_PHYSIC_LEVEL_DANGER);

    /* --- 极寒环境 < -5°C --- */
    wd_physic_set_ambient(&f, -8.0f);
    wd_physic_judge(&f, &params);
    CHECK(f.alarm_level == WD_PHYSIC_LEVEL_DANGER);  /* 已经是 DANGER，保持 */

    /* --- 常温环境（不满足极寒条件）--- */
    wd_physic_set_ambient(&f, 15.0f);
    wd_physic_judge(&f, &params);
    CHECK(f.alarm_level == WD_PHYSIC_LEVEL_DANGER);  /* 仍然 DANGER（心率本身的原因） */
}

/* =========================================================================
 * [C-2] 组合升级：刚好在 WARN 边界 + 极寒 → 强制 DANGER
 * ======================================================================= */
static void test_combo_upgrade_from_warn(void)
{
    printf("[C-2] 组合升级：WARN 边界 + 极寒 → DANGER（Phase 4）\n");

    wd_physic_params_t params;
    wd_physic_params_default(&params);
    wd_physic_field_t f;
    wd_physic_init(&f, 100.0f);

    /* 构造一个 WARN（积分在 warn_threshold 附近）*/
    /* 快速冲几次到 WARN 边界 */
    int heart_rates[] = {140, 145, 150, 148, 142, 135, 128, 122};
    for (int i = 0; i < 8; i++) {
        wd_physic_update(&f, heart_rates[i], &params);
        wd_physic_judge(&f, &params);
    }

    /* 确认已经在 WARN 或 DANGER */
    CHECK(f.alarm_level >= WD_PHYSIC_LEVEL_WARN);

    /* 用极寒环境强制 DANGER */
    wd_physic_set_ambient(&f, -10.0f);
    wd_physic_judge(&f, &params);
    CHECK(f.alarm_level == WD_PHYSIC_LEVEL_DANGER);  /* ★ 关键断言：极寒强制升级 */
}

/* =========================================================================
 * [D] 纪律：ambient 单独无效（只是辅助升级，不单独触发报警）
 * ======================================================================= */
static void test_ambient_no_solo_trigger(void)
{
    printf("[D] ambient 单独无效（Phase 4）\n");

    wd_physic_params_t params;
    wd_physic_params_default(&params);
    wd_physic_field_t f;
    wd_physic_init(&f, 100.0f);

    /* 极寒环境但心率一直平稳在 75 */
    wd_physic_set_ambient(&f, -10.0f);
    for (int i = 0; i < 100; i++) {
        wd_physic_update(&f, 75, &params);
        wd_physic_judge(&f, &params);
    }

    /* alarm_level 应该还是 NORMAL——ambient 不会单独触发报警 */
    CHECK(f.alarm_level == WD_PHYSIC_LEVEL_NORMAL);
    CHECK(f.integral < params.warn_thr);  /* 积分不会因为 ambient 而涨 */
}

int main(void)
{
    printf("=== test_s1_physic_source（Phase 4 渠道→量纲匹配）===\n");
    test_match_source();
    test_ambient_default();
    test_combo_upgrade();
    test_combo_upgrade_from_warn();
    test_ambient_no_solo_trigger();
    printf("=== %d checks, %d failures ===\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
