#include "physical_algorithm.h"

// ==============================
// 全局可调物理超参数
// ==============================
#define INTEGRAL_K      0.8f    // 积分累积增益系数
#define THETA_LEARN     0.05f   // 动态阈值自适应学习速率
#define INTEGRAL_MAX    50.0f   // 积分能量上限防饱和钳位
#define ALARM_WARN_THR  10.0f   // 一级预警积分阈值
#define ALARM_DANGER_THR 25.0f  // 二级高危报警积分阈值

// ==============================
// 结构体内存初始化清零
// ==============================
void phy_field_init(PhysicField *field, float base_threshold)
{
    memset(field, 0, sizeof(PhysicField));
    field->threshold = base_threshold;
}

// ==============================
// 逐帧严格物理时序迭代计算
// 完全遵循离散差分动力学标准公式
// ==============================
void phy_field_update(PhysicField *field, int new_heart_rate)
{
    // 1. 心率历史时序向后移位
    field->phi_2 = field->phi_1;
    field->phi_1 = field->phi;
    field->phi   = (float)new_heart_rate;

    // 2. 保存上一时刻一阶速度，保证加速度时序无错位
    field->dot1_prev = field->dot1;

    // 3. 标准一阶向前差分：瞬时心率变化速度
    field->dot1 = field->phi - field->phi_1;

    // 4. 标准二阶向前差分：心率变化加速度【最终物理严谨修正版】
    field->dot2 = field->dot1 - field->dot1_prev;

    // 5. 异常正向偏差时域积分累积
    float error = field->phi - field->threshold;
    if (error > 0) {
        // 超出安全基线：持续累积异常能量
        field->integral += error * INTEGRAL_K;
        // 上限饱和钳位，防止数值溢出
        if (field->integral > INTEGRAL_MAX)
            field->integral = INTEGRAL_MAX;
    } else {
        // 心率回落正常区间：积分阻尼自然衰减
        field->integral *= 0.9f;
        if (field->integral < 0)
            field->integral = 0;
    }

    // 6. 动态阈值自适应跟随个人静息心率基线
    field->threshold += THETA_LEARN * (field->phi - field->threshold);
}

// ==============================
// 分级分级看门狗安全判定逻辑
// ==============================
uint8_t phy_watchdog_judge(PhysicField *field)
{
    // 默认复位为正常状态
    field->alarm_level = 0;

    // 二级：高危持续异常，紧急报警触发
    if (field->integral > ALARM_DANGER_THR)
    {
        field->alarm_level = 2;
    }
    // 一级：轻度持续偏离，提前预警提醒
    else if (field->integral > ALARM_WARN_THR)
    {
        field->alarm_level = 1;
    }

    // 完全回落安全区间，积分清零恢复常态
    if (field->phi < field->threshold && field->integral < 5.0f)
    {
        field->alarm_level = 0;
    }

    return field->alarm_level;
}