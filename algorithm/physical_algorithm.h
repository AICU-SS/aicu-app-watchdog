#ifndef __PHYSICAL_ALGORITHM_H
#define __PHYSICAL_ALGORITHM_H

#include <stdint.h>
#include <string.h>

// ==============================
// 物理场结构体（全平台通用核心）
// ==============================
typedef struct {
    // 状态场 φ(t)
    float phi;        // 当前心率
    float phi_1;      // 上一时刻心率
    float phi_2;      // 上两时刻心率

    // 一阶导数（变化速度）
    float dot1;

    // 二阶导数（变化加速度）
    float dot2;

    // 积分累积（异常持续能量）
    float integral;

    // 动态阈值 θ(t)
    float threshold;

    // 报警等级 0=正常 1=预警 2=报警
    uint8_t alarm_level;

} PhysicField;

// ==============================
// 全局初始化
// ==============================
void phy_field_init(PhysicField *field, float base_threshold);

// ==============================
// 核心数学运算（全部在这里）
// ==============================
void phy_field_update(PhysicField *field, int new_heart_rate);

// ==============================
// 看门狗判断（返回是否报警）
// ==============================
uint8_t phy_watchdog_judge(PhysicField *field);

#endif