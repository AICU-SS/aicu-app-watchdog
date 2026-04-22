#include "physical_algorithm.h"

// 积分系数
#define INTEGRAL_K 0.8f

// 动态阈值学习率
#define THETA_LEARN 0.05f

// 最大积分上限
#define INTEGRAL_MAX 50.0f

void phy_field_init(PhysicField *field, float base_threshold)
{
    memset(field, 0, sizeof(PhysicField));
    field->threshold = base_threshold;
}

void phy_field_update(PhysicField *field, int new_heart_rate)
{
    // 历史数据移位
    field->phi_2 = field->phi_1;
    field->phi_1 = field->phi;
    field->phi = new_heart_rate;

    // 一阶导数（变化率）
    field->dot1 = field->phi - field->phi_1;

    // 二阶导数（加速度）
    field->dot2 = field->dot1 - (field->phi_1 - field->phi_2);

    // 积分：累积异常偏差
    float error = field->phi - field->threshold;
    if (error > 0) {
        field->integral += error * INTEGRAL_K;
        if (field->integral > INTEGRAL_MAX)
            field->integral = INTEGRAL_MAX;
    } else {
        // 心率回落，积分缓慢衰减
        field->integral *= 0.9f;
        if (field->integral < 0)
            field->integral = 0;
    }

    // 动态阈值缓慢跟随心率
    field->threshold += THETA_LEARN * (field->phi - field->threshold);
}

uint8_t phy_watchdog_judge(PhysicField *field)
{
    // 预警条件
    if (field->phi > field->threshold && field->integral > 10) {
        field->alarm_level = 1;
    }

    // 报警条件
    if (field->integral > 25) {
        field->alarm_level = 2;
    }

    // 恢复正常
    if (field->phi < field->threshold && field->integral < 5) {
        field->alarm_level = 0;
    }

    return field->alarm_level;
}