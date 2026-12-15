/*
 * wd_physic.c - 判决核（PhysicField 迁入版）
 *
 * 状态: 已实现（S0-1/S0-4，x86 测试见 html/x86-emu/test_s0.c）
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

    return WD_OK;
}
