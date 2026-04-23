#ifndef __PHYSICAL_ALGORITHM_H
#define __PHYSICAL_ALGORITHM_H

#include <stdint.h>
#include <string.h>

// ==============================
// 物理场全平台通用结构体
// 已新增上一时刻一阶速度，严格标准离散二阶差分物理时序
// ==============================
typedef struct {
    // 心率状态历史 φ(t)
    float phi;        // 当前时刻心率
    float phi_1;      // 上一时刻心率 t-1
    float phi_2;      // 上两时刻心率 t-2

    // 一阶导数：心率变化瞬时速度
    float dot1;
    float dot1_prev;  // 上一时刻一阶速度 t-1，用于标准二阶加速度计算

    // 二阶导数：心率变化加速度（物理严格时序）
    float dot2;

    // 异常偏差时域积分累积能量
    float integral;

    // 自适应跟随动态安全阈值 θ(t)
    float threshold;

    // 分级看门狗状态 0正常 / 1预警 / 2高危紧急报警
    uint8_t alarm_level;

} PhysicField;

// ==============================
// 全局结构体初始化清零
// ==============================
void phy_field_init(PhysicField *field, float base_threshold);

// ==============================
// 单帧全物理模型迭代更新
// ==============================
void phy_field_update(PhysicField *field, int new_heart_rate);

// ==============================
// 分级安全看门狗最终判定
// ==============================
uint8_t phy_watchdog_judge(PhysicField *field);

#endif