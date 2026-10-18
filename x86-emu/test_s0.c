/*
 * test_s0.c - S0 阶段测试套件（x86）
 *
 * 覆盖三个 S0 缺陷修复与两个新模块：
 *   S0-1 判决核（wd_physic）：轨迹复现、分级判决、S0-4 确定性解除、样本校验
 *   S0-2 HRM 规范解析（ble_parse）：0x2A37 flags 布局全用例 + 猜字节回归
 *   S0-3 可信时间（wd_time）：外推、不可信、毫秒回绕、夜间窗口边界
 *
 * 构建与运行（见 firmware/README.md）：
 *   gcc -std=c11 -Wall -Wextra -Wpedantic -I../firmware/inc \
 *       test_s0.c ../firmware/src/wd_physic.c ../firmware/src/ble_parse.c \
 *       ../firmware/src/wd_time.c -o test_s0 && ./test_s0
 *
 * 退出码：0 = 全部通过；1 = 有失败。
 */

#include <stdio.h>

#include "wd_physic.h"
#include "ble_heart_data.h"
#include "wd_time.h"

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

/* 浮点近似相等（不依赖 math.h） */
static int feq(float a, float b, float tol)
{
    float d = a - b;
    if (d < 0.0f) {
        d = -d;
    }
    return d <= tol;
}

/* =========================================================================
 * S0-1 / S0-4：判决核
 * ======================================================================= */

/* 平稳 → 快速升高 → 高危 → 回落（原 x86-emu/main_test.c 序列） */
static const int k_seq_ramp[] = {
    75, 76, 74, 77, 80, 85, 92, 100, 110, 122, 130, 135,
    128, 120, 105, 90, 82, 78, 75
};
/* 回归后持续平稳（用于验证 S0-4 确定性解除） */
static const int k_seq_tail[] = {
    75, 75, 75, 75, 75, 75, 75, 75, 75, 75, 75, 75
};
#define SEQ_TOTAL (sizeof(k_seq_ramp)/sizeof(k_seq_ramp[0]) + \
                   sizeof(k_seq_tail)/sizeof(k_seq_tail[0]))

static void test_wd_physic(void)
{
    printf("[wd_physic] 判决核（S0-1/S0-4）\n");

    wd_physic_params_t params;
    wd_physic_params_default(&params);
    CHECK(params.integral_k == 0.8f);
    CHECK(params.theta_learn == 0.05f);
    CHECK(params.integral_max == 50.0f);
    CHECK(params.release_frames == 10u);

    /* --- 初始化与参数钳制 --- */
    wd_physic_field_t f;
    volatile float zero = 0.0f;      /* volatile 防编译期折叠 */
    float nan_thr = zero / zero;     /* NaN */
    CHECK(wd_physic_init(&f, nan_thr) == WD_ERR_INVALID_ARG);
    CHECK(wd_physic_init(&f, 0.0f) == WD_OK);
    CHECK(f.threshold == 30.0f);               /* 下限钳制 */
    CHECK(wd_physic_init(&f, 1000.0f) == WD_OK);
    CHECK(f.threshold == 250.0f);              /* 上限钳制 */
    CHECK(wd_physic_init(&f, 100.0f) == WD_OK);
    CHECK(f.threshold == 100.0f);
    CHECK(f.integral == 0.0f && f.below_frames == 0 && f.alarm_level == 0);

    /* --- 轨迹复现（前 10 帧为手算值，见 algorithm_verification.md §3）--- */
    CHECK(wd_physic_update(&f, k_seq_ramp[0], &params) == WD_OK);   /* 75  */
    CHECK(feq(f.dot1, 75.0f, 0.001f));
    CHECK(feq(f.dot2, 75.0f, 0.001f));
    CHECK(feq(f.threshold, 98.75f, 0.001f));
    CHECK(f.integral == 0.0f);
    CHECK(f.below_frames == 1);

    CHECK(wd_physic_update(&f, k_seq_ramp[1], &params) == WD_OK);   /* 76  */
    CHECK(feq(f.dot2, -74.0f, 0.001f));

    for (size_t i = 2; i < 7; i++) {                                /* 74..92 */
        CHECK(wd_physic_update(&f, k_seq_ramp[i], &params) == WD_OK);
    }
    CHECK(f.integral == 0.0f);                       /* 未越阈，不累积 */

    CHECK(wd_physic_update(&f, k_seq_ramp[7], &params) == WD_OK);   /* 100 */
    CHECK(feq(f.integral, 4.7258f, 0.01f));
    CHECK(wd_physic_judge(&f, &params) == WD_OK);
    CHECK(f.alarm_level == WD_PHYSIC_LEVEL_NORMAL);

    CHECK(wd_physic_update(&f, k_seq_ramp[8], &params) == WD_OK);   /* 110 */
    CHECK(feq(f.integral, 17.2152f, 0.01f));
    CHECK(wd_physic_judge(&f, &params) == WD_OK);
    CHECK(f.alarm_level == WD_PHYSIC_LEVEL_WARN);

    CHECK(wd_physic_update(&f, k_seq_ramp[9], &params) == WD_OK);   /* 122 */
    CHECK(feq(f.integral, 38.6802f, 0.01f));
    CHECK(wd_physic_judge(&f, &params) == WD_OK);
    CHECK(f.alarm_level == WD_PHYSIC_LEVEL_DANGER);

    CHECK(wd_physic_update(&f, k_seq_ramp[10], &params) == WD_OK);  /* 130 */
    CHECK(f.integral == 50.0f);                       /* 积分钳制 */

    for (size_t i = 11; i < sizeof(k_seq_ramp)/sizeof(k_seq_ramp[0]); i++) {
        CHECK(wd_physic_update(&f, k_seq_ramp[i], &params) == WD_OK);
        CHECK(wd_physic_judge(&f, &params) == WD_OK);
    }
    /* f19（心率回到 75）：复现缺陷报告现场——integral≈32.8、等级仍为高危。
     * 这正是 S0-4 之前"报警不解除"的状态。 */
    CHECK(feq(f.integral, 32.8f, 0.1f));
    CHECK(f.alarm_level == WD_PHYSIC_LEVEL_DANGER);

    /* --- S0-4 确定性解除：持续低于阈值第 10 帧必须归零 --- */
    /* below 从 f16（心率 90 首次低于阈值）开始计数；尾部第 6 帧（总第 25 帧）
     * below 累计到 10，judge 必须在该帧解除。 */
    {
        int release_frame = -1;
        for (size_t i = 0;
             i < sizeof(k_seq_tail) / sizeof(k_seq_tail[0]);
             i++) {
            CHECK(wd_physic_update(&f, k_seq_tail[i], &params) == WD_OK);
            CHECK(wd_physic_judge(&f, &params) == WD_OK);
            if (release_frame < 0 &&
                f.alarm_level == WD_PHYSIC_LEVEL_NORMAL) {
                release_frame = (int)i;
            }
        }
        CHECK(release_frame == 5);
        CHECK(f.alarm_level == WD_PHYSIC_LEVEL_NORMAL);
        CHECK(f.integral == 0.0f);
    }

    /* 解除后继续平稳：不得重新触发 */
    for (int i = 0; i < 30; i++) {
        CHECK(wd_physic_update(&f, 75, &params) == WD_OK);
        CHECK(wd_physic_judge(&f, &params) == WD_OK);
        CHECK(f.alarm_level == WD_PHYSIC_LEVEL_NORMAL);
    }

    /* --- 样本校验：越界（含 .ino 的 -1 哨兵）拒绝且不改变状态 --- */
    wd_physic_field_t snapshot = f;
    CHECK(wd_physic_update(&f, -1, &params) == WD_ERR_INVALID_ARG);
    CHECK(wd_physic_update(&f, 0, &params) == WD_ERR_INVALID_ARG);
    CHECK(wd_physic_update(&f, 251, &params) == WD_ERR_INVALID_ARG);
    CHECK(wd_physic_update(&f, 300, &params) == WD_ERR_INVALID_ARG);
    CHECK(f.phi == snapshot.phi && f.integral == snapshot.integral &&
          f.threshold == snapshot.threshold &&
          f.below_frames == snapshot.below_frames);
    CHECK(wd_physic_update(&f, WD_PHYSIC_HR_MIN, &params) == WD_OK);
    CHECK(wd_physic_update(&f, WD_PHYSIC_HR_MAX, &params) == WD_OK);

    /* --- 参数为空 --- */
    CHECK(wd_physic_update(&f, 80, NULL) == WD_ERR_INVALID_ARG);
    CHECK(wd_physic_judge(&f, NULL) == WD_ERR_INVALID_ARG);
    CHECK(wd_physic_update(NULL, 80, &params) == WD_ERR_INVALID_ARG);
    CHECK(wd_physic_judge(NULL, &params) == WD_ERR_INVALID_ARG);

    /* --- release_frames=0 的防御：按 1 处理，不会"永真解除" --- */
    wd_physic_params_t bad = params;
    bad.release_frames = 0;
    wd_physic_field_t g2;
    CHECK(wd_physic_init(&g2, 100.0f) == WD_OK);
    for (int i = 0; i < 10; i++) {
        CHECK(wd_physic_update(&g2, 160, &bad) == WD_OK);
    }
    CHECK(wd_physic_judge(&g2, &bad) == WD_OK);
    CHECK(g2.alarm_level == WD_PHYSIC_LEVEL_DANGER);
}

/* =========================================================================
 * S0-2：HRM 规范解析
 * ======================================================================= */

static void test_ble_hrm(void)
{
    printf("[ble_parse] HRM 0x2A37 规范解析（S0-2）\n");

    ble_hrm_t h;

    /* 最小包：uint8 心率、无接触/EE/RR */
    {
        const uint8_t pkt[] = {0x00, 0x48};
        CHECK(ble_hrm_parse(pkt, sizeof(pkt), &h) == WD_OK);
        CHECK(h.heart_rate == 72);
        CHECK(!h.contact_supported && !h.contact_detected);
        CHECK(!h.has_energy && h.rr_count == 0 && !h.rr_truncated);
    }

    /* 接触被支持且已检测 */
    {
        const uint8_t pkt[] = {0x06, 0x48};
        CHECK(ble_hrm_parse(pkt, sizeof(pkt), &h) == WD_OK);
        CHECK(h.heart_rate == 72);
        CHECK(h.contact_supported && h.contact_detected);
    }

    /* bit1 单独置位：supported=false（此时 detected 无意义，见规范） */
    {
        const uint8_t pkt[] = {0x02, 0x48};
        CHECK(ble_hrm_parse(pkt, sizeof(pkt), &h) == WD_OK);
        CHECK(!h.contact_supported && h.contact_detected);
    }

    /* bit2 单独置位：supported=true, detected=false */
    {
        const uint8_t pkt[] = {0x04, 0x48};
        CHECK(ble_hrm_parse(pkt, sizeof(pkt), &h) == WD_OK);
        CHECK(h.contact_supported && !h.contact_detected);
    }

    /* uint16 心率（小端）：0x0104 = 260 */
    {
        const uint8_t pkt[] = {0x01, 0x04, 0x01};
        CHECK(ble_hrm_parse(pkt, sizeof(pkt), &h) == WD_OK);
        CHECK(h.heart_rate == 260);
    }

    /* EE(kJ) + RR 批量（Polar H10 型） */
    {
        const uint8_t pkt[] = {0x18, 0x3C, 0x40, 0x00, 0x40, 0x00,
                               0x40, 0x00};
        CHECK(ble_hrm_parse(pkt, sizeof(pkt), &h) == WD_OK);
        CHECK(h.heart_rate == 60);
        CHECK(h.has_energy && h.energy_expended == 64);   /* kJ */
        CHECK(h.rr_count == 2);
        CHECK(h.rr_ms[0] == 63 && h.rr_ms[1] == 63);      /* 64/1024 s ≈ 62.5ms */
        CHECK(!h.rr_truncated);
    }

    /* 接触 + RR */
    {
        const uint8_t pkt[] = {0x16, 0x3C, 0x00, 0x00, 0x00, 0x00};
        CHECK(ble_hrm_parse(pkt, sizeof(pkt), &h) == WD_OK);
        CHECK(h.heart_rate == 60);
        CHECK(h.contact_supported && h.contact_detected);
        CHECK(h.rr_count == 2 && h.rr_ms[0] == 0);
    }

    /* 保留位置位：忽略，不断言为 0 */
    {
        const uint8_t pkt[] = {0xE0, 0x48};
        CHECK(ble_hrm_parse(pkt, sizeof(pkt), &h) == WD_OK);
        CHECK(h.heart_rate == 72);
    }

    /* 截断包：声明 RR（0x10）但一个都没有 */
    {
        const uint8_t pkt[] = {0x10, 0x48};
        CHECK(ble_hrm_parse(pkt, sizeof(pkt), &h) == WD_ERR_INVALID_ARG);
        CHECK(h.heart_rate == 0);      /* 失败即清零，无部分结果 */
    }

    /* 截断包：声明 EE（0x08）但长度不够 */
    {
        const uint8_t pkt[] = {0x08, 0x48};
        CHECK(ble_hrm_parse(pkt, sizeof(pkt), &h) == WD_ERR_INVALID_ARG);
        CHECK(h.heart_rate == 0);
    }

    /* 畸形包：RR 剩余字节为奇数 */
    {
        const uint8_t pkt[] = {0x10, 0x48, 0x00, 0x00, 0x00};
        CHECK(ble_hrm_parse(pkt, sizeof(pkt), &h) == WD_ERR_INVALID_ARG);
    }

    /* 截断包：声明 uint16 但只给 1 字节 */
    {
        const uint8_t pkt[] = {0x01, 0x48};
        CHECK(ble_hrm_parse(pkt, sizeof(pkt), &h) == WD_ERR_INVALID_ARG);
    }

    /* 截断包：声明 EE 但只给 1 字节 */
    {
        const uint8_t pkt[] = {0x08, 0x48, 0x00};
        CHECK(ble_hrm_parse(pkt, sizeof(pkt), &h) == WD_ERR_INVALID_ARG);
    }

    /* 长度不足最小包 */
    {
        const uint8_t pkt[] = {0x00};
        CHECK(ble_hrm_parse(pkt, sizeof(pkt), &h) == WD_ERR_INVALID_ARG);
        CHECK(ble_hrm_parse(pkt, 0, &h) == WD_ERR_INVALID_ARG);
    }

    /* NULL 数据 */
    {
        CHECK(ble_hrm_parse(NULL, 4, &h) == WD_ERR_INVALID_ARG);
    }

    /* ★ 猜字节回归案例（S0-2 的教训）：
     * 厂商私有数据 {5A 60 5C 61}，其中 0x5A=90 落在 40-220 内，
     * 旧逻辑会把它当心率。按规范它是畸形包（flags 声明 EE+RR 但长度不够），
     * 必须拒绝。 */
    {
        const uint8_t pkt[] = {0x5A, 0x60, 0x5C, 0x61};
        CHECK(ble_hrm_parse(pkt, sizeof(pkt), &h) == WD_ERR_INVALID_ARG);
    }

    /* RR 超过容量：截断并诚实标记 */
    {
        uint8_t pkt[2 + 18];          /* flags + HR + 9×uint16 */
        pkt[0] = 0x10;                /* RR present */
        pkt[1] = 0x48;                /* HR = 72 */
        for (int i = 0; i < 18; i++) {
            pkt[2 + i] = 0x40;        /* 每个 RR = 0x4040 */
        }
        CHECK(ble_hrm_parse(pkt, sizeof(pkt), &h) == WD_OK);
        CHECK(h.heart_rate == 72);
        CHECK(h.rr_count == BLE_HRM_MAX_RR);
        CHECK(h.rr_truncated);
        CHECK(h.rr_ms[0] == (uint16_t)(((uint32_t)0x4040u * 1000u + 512u) / 1024u));
    }
}

/* =========================================================================
 * S0-3：可信时间与夜间窗口
 * ======================================================================= */

/* 由目标本地小时构造 epoch（UTC+8）：local = epoch + 28800 */
static int32_t epoch_for_local_hour(int hour)
{
    return 86400 + hour * 3600 - 28800;
}

static void test_wd_time(void)
{
    printf("[wd_time] 可信时间与夜间窗口（S0-3）\n");

    wd_time_cfg_t cfg;
    wd_time_cfg_default(&cfg);
    CHECK(cfg.gmt_offset_sec == 28800);
    CHECK(cfg.night_start_hour == 23 && cfg.night_end_hour == 7);
    CHECK(cfg.extrapolate_limit_ms == 12u * 3600u * 1000u);

    /* 从未同步：不可信 */
    {
        wd_time_state_t st;
        wd_time_state_init(&st);
        CHECK(wd_time_current_hour(&st, &cfg, 1000) == -1);
        CHECK(wd_time_night_state(&st, &cfg, 1000) == WD_TIME_UNKNOWN);
    }

    /* 同步在本地 02:00 → NIGHT；本地 12:00 → DAY */
    {
        wd_time_state_t st;
        wd_time_state_init(&st);
        CHECK(wd_time_mark_synced(&st, epoch_for_local_hour(2), 1000) == WD_OK);
        CHECK(wd_time_current_hour(&st, &cfg, 1000) == 2);
        CHECK(wd_time_night_state(&st, &cfg, 1000) == WD_TIME_NIGHT);

        wd_time_state_t st2;
        wd_time_state_init(&st2);
        CHECK(wd_time_mark_synced(&st2, epoch_for_local_hour(12), 500) == WD_OK);
        CHECK(wd_time_current_hour(&st2, &cfg, 500) == 12);
        CHECK(wd_time_night_state(&st2, &cfg, 500) == WD_TIME_DAY);
    }

    /* sec_of_day：本地 02:00 → 7200 秒；未同步 → -1 */
    {
        wd_time_state_t st;
        wd_time_state_init(&st);
        CHECK(wd_time_mark_synced(&st, epoch_for_local_hour(2), 1000) == WD_OK);
        CHECK(wd_time_sec_of_day(&st, &cfg, 1000) == 7200);
        CHECK(wd_time_sec_of_day(&st, &cfg, 1000 + 60u * 1000u) == 7260);
        wd_time_state_t st2;
        wd_time_state_init(&st2);
        CHECK(wd_time_sec_of_day(&st2, &cfg, 1000) == -1);
    }

    /* 外推：本地 22:00 同步，6 小时后 → 04:00，仍在夜间窗口内 */
    {
        wd_time_state_t st;
        wd_time_state_init(&st);
        CHECK(wd_time_mark_synced(&st, epoch_for_local_hour(22), 0) == WD_OK);
        uint32_t after6h = 6u * 3600u * 1000u;
        CHECK(wd_time_current_hour(&st, &cfg, after6h) == 4);
        CHECK(wd_time_night_state(&st, &cfg, after6h) == WD_TIME_NIGHT);
    }

    /* 外推超期：13 小时 > 12h 上限 → 不可信（不猜） */
    {
        wd_time_state_t st;
        wd_time_state_init(&st);
        CHECK(wd_time_mark_synced(&st, epoch_for_local_hour(22), 0) == WD_OK);
        uint32_t after13h = 13u * 3600u * 1000u;
        CHECK(wd_time_current_hour(&st, &cfg, after13h) == -1);
        CHECK(wd_time_night_state(&st, &cfg, after13h) == WD_TIME_UNKNOWN);
    }

    /* 边界：恰好等于上限仍可信（12h）；多 1ms 即不可信 */
    {
        wd_time_state_t st;
        wd_time_state_init(&st);
        CHECK(wd_time_mark_synced(&st, epoch_for_local_hour(22), 0) == WD_OK);
        uint32_t limit = cfg.extrapolate_limit_ms;
        CHECK(wd_time_current_hour(&st, &cfg, limit) == 10);
        CHECK(wd_time_night_state(&st, &cfg, limit) == WD_TIME_DAY);
        CHECK(wd_time_night_state(&st, &cfg, limit + 1u) == WD_TIME_UNKNOWN);
    }

    /* 毫秒 32 位回绕：last_sync_ms 在回绕点前，now_ms 在回绕点后 */
    {
        wd_time_state_t st;
        wd_time_state_init(&st);
        uint32_t before_wrap = 0xFFFFFF00u;
        uint32_t after_wrap  = 0x00000400u;   /* 经过 0x500 = 1280ms */
        CHECK(wd_time_mark_synced(&st, epoch_for_local_hour(23), before_wrap) == WD_OK);
        CHECK(wd_time_current_hour(&st, &cfg, after_wrap) == 23);
        CHECK(wd_time_night_state(&st, &cfg, after_wrap) == WD_TIME_NIGHT);
    }

    /* 夜间窗口 23-7 的边界小时 */
    {
        const int hours[] = {22, 23, 0, 6, 7, 12};
        const wd_night_state_t expect[] = {
            WD_TIME_DAY, WD_TIME_NIGHT, WD_TIME_NIGHT, WD_TIME_NIGHT,
            WD_TIME_DAY, WD_TIME_DAY
        };
        for (size_t i = 0; i < sizeof(hours)/sizeof(hours[0]); i++) {
            wd_time_state_t st;
            wd_time_state_init(&st);
            CHECK(wd_time_mark_synced(&st, epoch_for_local_hour(hours[i]), 0) == WD_OK);
            CHECK(wd_time_current_hour(&st, &cfg, 0) == hours[i]);
            CHECK(wd_time_night_state(&st, &cfg, 0) == expect[i]);
        }
    }

    /* 全天窗口（0-24，对应 .ino NIGHT ON） */
    {
        wd_time_cfg_t all_day = cfg;
        all_day.night_start_hour = 0;
        all_day.night_end_hour = 24;
        wd_time_state_t st;
        wd_time_state_init(&st);
        CHECK(wd_time_mark_synced(&st, epoch_for_local_hour(12), 0) == WD_OK);
        CHECK(wd_time_night_state(&st, &all_day, 0) == WD_TIME_NIGHT);
    }

    /* mark_synced 拒绝非法 epoch 且不改变状态 */
    {
        wd_time_state_t st;
        wd_time_state_init(&st);
        CHECK(wd_time_mark_synced(&st, 0, 100) == WD_ERR_INVALID_ARG);
        CHECK(wd_time_mark_synced(&st, -1, 100) == WD_ERR_INVALID_ARG);
        CHECK(!st.time_synced);
        CHECK(wd_time_night_state(&st, &cfg, 100) == WD_TIME_UNKNOWN);
    }

    /* 负时区：UTC-5，UTC 20:00 → 本地 15:00 → DAY */
    {
        wd_time_cfg_t utc5 = cfg;
        utc5.gmt_offset_sec = -5 * 3600;
        wd_time_state_t st;
        wd_time_state_init(&st);
        CHECK(wd_time_mark_synced(&st, 86400 + 20 * 3600, 0) == WD_OK);
        CHECK(wd_time_current_hour(&st, &utc5, 0) == 15);
        CHECK(wd_time_night_state(&st, &utc5, 0) == WD_TIME_DAY);
    }
}

int main(void)
{
    printf("=== S0 test suite ===\n");
    test_wd_physic();
    test_ble_hrm();
    test_wd_time();
    printf("=== %d checks, %d failures ===\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
