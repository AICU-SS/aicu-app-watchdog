/*
 * wd_physic.c - 判决核（PhysicField 迁入版）
 *
 * 状态: 已实现（S0-1/S0-4，x86 测试见 fw/tests/test_s0.c）
 * 计划: doc/🟠-decision/01-开发计划.md S0-1 / S0-4
 * 上游: aicu-ss/doc/AICU-SS-AI具身设计路线-收敛版-2026-10-18.md §16
 *
 * 迁移说明：由 algorithm/physical_algorithm.c 迁入。相对原实现的改动：
 *   1) 参数从模块级 #define 改为 params 结构体（S2 起由阈值契约版本化管理）；
 *   2) 样本合法性校验（越界拒绝，含 .ino 的 -1 哨兵）；
 *   3) S0-4 确定性解除：持续低于阈值 N 帧 → 积分清零、等级归零
 *      （修「提示不解除」——原实现只靠 0.9 衰减，实测回落到 75 仍保持 level 2）；
 *   4) base_threshold 做 NaN/范围钳制。
 * 保留不变：移位时序、差分公式、积分钳制、阈值学习率、分级判据、衰减滞回。
 */

#include "wd_physic.h"

#include <string.h>

/* 默认参数（原 #define：INTEGRAL_K/THETA_LEARN/INTEGRAL_MAX/ALARM_*_THR
 * 及衰减 0.9、解除积分门限 5.0；release_frames 为 S0-4 新增） */
static const wd_physic_params_t wd_physic_default_params = {
    0.8f,    /* integral_k       */
    0.05f,   /* theta_learn      */
    50.0f,   /* integral_max     */
    0.9f,    /* integral_decay   */
    10.0f,   /* warn_thr         */
    25.0f,   /* danger_thr       */
    5.0f,    /* release_integral */
    10u      /* release_frames   */
};

void wd_physic_params_default(wd_physic_params_t *params)
{
    if (params == NULL) {
        return;
    }
    *params = wd_physic_default_params;
}

wd_status_t wd_physic_init(wd_physic_field_t *field, float base_threshold)
{
    if (field == NULL) {
        return WD_ERR_INVALID_ARG;
    }
    /* NaN 检查（NaN 会静默污染全部后续动力学） */
    if (base_threshold != base_threshold) {
        return WD_ERR_INVALID_ARG;
    }

    memset(field, 0, sizeof(*field));

    /* 2026-12-15 Phase 4：环境温度参照默认无效 */
    field->ambient_temp_c = WD_PHYSIC_AMBIENT_INVALID;
    field->ambient_valid = 0;

    /* 阈值是心率量纲，钳制到合法窗口，防止配置错误把判决焊死 */
    if (base_threshold < (float)WD_PHYSIC_HR_MIN) {
        base_threshold = (float)WD_PHYSIC_HR_MIN;
    } else if (base_threshold > (float)WD_PHYSIC_HR_MAX) {
        base_threshold = (float)WD_PHYSIC_HR_MAX;
    }
    field->threshold = base_threshold;

    return WD_OK;
}

wd_status_t wd_physic_update(wd_physic_field_t *field, int new_heart_rate,
                             const wd_physic_params_t *params)
{
    if (field == NULL || params == NULL) {
        return WD_ERR_INVALID_ARG;
    }
    /* 越界样本（含"无数据"哨兵 -1）拒绝进入动力学 */
    if (new_heart_rate < WD_PHYSIC_HR_MIN ||
        new_heart_rate > WD_PHYSIC_HR_MAX) {
        return WD_ERR_INVALID_ARG;
    }

    /* 1. 心率历史时序向后移位 */
    field->phi_2 = field->phi_1;
    field->phi_1 = field->phi;
    field->phi   = (float)new_heart_rate;

    /* 2. 保存上一时刻一阶速度，保证二阶差分时序无错位 */
    field->dot1_prev = field->dot1;

    /* 3. 标准一阶向前差分：瞬时心率变化速度 w(t) */
    field->dot1 = field->phi - field->phi_1;

    /* 4. 标准二阶向前差分：心率变化加速度 u(t) */
    field->dot2 = field->dot1 - field->dot1_prev;

    /* 5. 异常正向偏差时域积分累积 */
    float error = field->phi - field->threshold;
    if (error > 0.0f) {
        field->integral += error * params->integral_k;
        if (field->integral > params->integral_max) {
            field->integral = params->integral_max;
        }
    } else {
        /* 回落：阻尼衰减（滞回，防止抖动误报） */
        field->integral *= params->integral_decay;
        if (field->integral < 0.0f) {
            field->integral = 0.0f;
        }
    }

    /* 6. 动态阈值自适应跟随（指数逼近，从上方向 φ 收敛，不会下穿） */
    field->threshold += params->theta_learn * (field->phi - field->threshold);

    /* 7. S0-4：连续低于阈值帧计数（确定性解除的判据） */
    if (field->phi < field->threshold) {
        if (field->below_frames < 65535u) {
            field->below_frames++;
        }
    } else {
        field->below_frames = 0;
    }

    return WD_OK;
}

wd_status_t wd_physic_judge(wd_physic_field_t *field,
                            const wd_physic_params_t *params)
{
    if (field == NULL || params == NULL) {
        return WD_ERR_INVALID_ARG;
    }

    /* release_frames 至少为 1，否则解除条件永真、报警永远触发不了 */
    uint16_t release_frames =
        (params->release_frames < 1u) ? 1u : params->release_frames;

    /* S0-4 确定性解除：持续低于阈值达 release_frames 帧 →
     * 积分清零、等级归零。与原衰减路径（integral < release_integral）
     * 并存，先到先生效；保证解除有确定上界（1 Hz 数据下 ≤ release_frames 秒）。 */
    if (field->below_frames >= release_frames) {
        field->integral     = 0.0f;
        field->below_frames = 0;
        field->alarm_level  = WD_PHYSIC_LEVEL_NORMAL;
        return WD_OK;
    }

    /* 分级判决 */
    field->alarm_level = WD_PHYSIC_LEVEL_NORMAL;
    if (field->integral > params->danger_thr) {
        field->alarm_level = WD_PHYSIC_LEVEL_DANGER;
    } else if (field->integral > params->warn_thr) {
        field->alarm_level = WD_PHYSIC_LEVEL_WARN;
    }

    /* 完全回落安全区间：积分低于解除门限 → 归零 */
    if (field->phi < field->threshold &&
        field->integral < params->release_integral) {
        field->alarm_level = WD_PHYSIC_LEVEL_NORMAL;
    }

    /* 2026-12-15 Phase 4：组合升级——体温偏低（已经在 WARN 或 DANGER）
     * 且有有效环境参照显示极寒（< -5°C）→ 直接升级到 DANGER
     *
     * 理论来源：F27 §4 量纲语义匹配 + 体温偏低 + 极寒环境是失温症前兆的
     * 高特异性组合信号，置信度高于单独体温偏低。
     *
     * 注意：环境参照不会**单独**触发报警（它只是辅助升级条件）。
     * 只有当判决核已经因为心率异常进入 WARN/DANGER 时，
     * 极寒环境参照才会进一步升级。 */
    if (field->alarm_level >= WD_PHYSIC_LEVEL_WARN &&
        field->ambient_valid &&
        field->ambient_temp_c < -5.0f) {
        field->alarm_level = WD_PHYSIC_LEVEL_DANGER;
    }

    return WD_OK;
}

/* 2026-12-15 Phase 4：渠道→量纲匹配表
 *
 * 纪律（来自 F27 §4）：
 *   - 硬件渠道（0x01-0x1F）可以进任意量纲判决
 *   - 通信渠道（0x20-0x2F）只能进"非体温"量纲（环境温度、风速、预警等）
 *     原因：WiFi API 温度 = 室外气象数据 ≠ 人体温度；
 *          BLE_PROXY 体温虽然是体温，但它是硬件 PLX 的转发（m(Θ) 要增大），
 *          所以 match 表只允许 BLE_PROXY 进 BODY 量纲，但加权时要注意独立性
 *
 * 当前实现：固定查表，不做独立性分析（独立性在判决层加权时处理）。
 * 后续可以加 weighted_match() 变体返回 [match, weight] 两元组。 */
uint8_t wd_physic_match_source(uint8_t source, wd_metric_t metric)
{
    if (metric == WD_METRIC_UNKNOWN) return 0;

    switch (metric) {
    case WD_METRIC_HR_BPM:
        // 心率量纲只能来自 HR 硬件渠道（BLE 0x2A37 心率服务）
        return (source == 0x12 /* SRC_HRS */) ? 1 : 0;

    case WD_METRIC_TEMP_BODY:
        // 体温量纲：硬件 PLX（BLE 0x2A5E）或 BLE 代理转发（手机 App）
        // WiFi API 温度不能直接进体温判决
        return (source == 0x13 /* SRC_PLX */ || source == 0x21 /* SRC_BLE_PROXY */) ? 1 : 0;

    case WD_METRIC_TEMP_AMB:
        // 环境温度量纲：DHT 硬件或 WiFi API 都可以
        return (source == 0x11 /* SRC_DHT */ || source == 0x20 /* SRC_WIFI_API */) ? 1 : 0;

    case WD_METRIC_SPO2_PCT:
        // 血氧量纲：硬件 PLX
        return (source == 0x13 /* SRC_PLX */) ? 1 : 0;

    default:
        return 0;
    }
}

void wd_physic_set_ambient(wd_physic_field_t *field, float temp_c)
{
    if (field == NULL) return;

    // NaN 检查
    if (temp_c != temp_c) {
        field->ambient_valid = 0;
        return;
    }

    if (temp_c == WD_PHYSIC_AMBIENT_INVALID) {
        field->ambient_valid = 0;
    } else {
        field->ambient_temp_c = temp_c;
        field->ambient_valid = 1;
    }
}
