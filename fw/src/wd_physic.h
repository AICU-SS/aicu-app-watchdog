/*
 * wd_physic.h - 判决核（PhysicField 迁入版）
 *
 * 职责：心率数值的判决核心——一阶/二阶差分 + 异常偏差积分 +
 *       自适应动态阈值 θ(t) + 分级判决 + 确定性解除（S0-4）。
 * 阶段：S0-1（判决核，由 algorithm/physical_algorithm.{h,c} 迁入并按 wd_ 约定改名）；
 *       S0-4（解除逻辑）
 * 上游：aicu-ss/doc/AICU-SS-AI具身设计路线-收敛版-2026-10-18.md §16
 *      （原 PhysicField 结构体是宪法数学模型 θ(t)=a+b·w(t)+c·u(t) 的四项同源原型）
 * 计划：doc/🟠-decision/01-开发计划.md S0-1 / S0-4
 *
 * 历史：原 algorithm/physical_algorithm.h（struct PhysicField / phy_* 函数）。
 *       S0-1 迁入 fw/ 并改名；域外引用（主仓 README、战略定位文档 §1.1）
 *       以改名前的形式记录，追溯时以本文件为准。
 *
 * 实现约定：本模块为已实现模块（非占位），全部函数有真实语义与测试
 *          （fw/tests/test_s0.c）。禁止为"对齐旧行为"而保留猜测式逻辑。
 */
#ifndef WD_PHYSIC_H
#define WD_PHYSIC_H

#include <stdint.h>
#include "wd_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* -------------------------------------------------------------------------
 * 判决等级（沿用原 alarm_level 语义：0 正常 / 1 预警 / 2 高危）
 * ---------------------------------------------------------------------- */
#define WD_PHYSIC_LEVEL_NORMAL 0u
#define WD_PHYSIC_LEVEL_WARN   1u
#define WD_PHYSIC_LEVEL_DANGER 2u

/* 心率合法性窗口：超出视为传感器故障，拒绝进入动力学
 * （.ino 的"无数据"哨兵值 -1 亦落在窗外） */
#define WD_PHYSIC_HR_MIN 30
#define WD_PHYSIC_HR_MAX 250

/* 2026-12-15 Phase 4：量纲类型（渠道→量纲匹配用） */
typedef enum {
    WD_METRIC_UNKNOWN    = 0,
    WD_METRIC_HR_BPM     = 1,   /* 心率 BPM */
    WD_METRIC_TEMP_BODY  = 2,   /* 体温 °C（皮肤表面） */
    WD_METRIC_TEMP_AMB   = 3,   /* 环境温度 °C（室内/室外） */
    WD_METRIC_SPO2_PCT   = 4    /* 血氧 % */
} wd_metric_t;

/* 2026-12-15 Phase 4：环境温度参照无效哨兵 */
#define WD_PHYSIC_AMBIENT_INVALID (-999.0f)

/* -------------------------------------------------------------------------
 * 判决场（原 PhysicField）
 * ---------------------------------------------------------------------- */
typedef struct {
    /* 心率状态历史 φ(t) */
    float phi;        /* 当前时刻心率                    */
    float phi_1;      /* 上一时刻 t-1                    */
    float phi_2;      /* 上两时刻 t-2                    */

    /* 一阶导数：瞬时变化速度 w(t) */
    float dot1;
    float dot1_prev;  /* 上一时刻一阶速度（保证二阶差分时序无错位）*/

    /* 二阶导数：变化加速度 u(t) */
    float dot2;

    /* 异常偏差时域积分（累积能量） */
    float integral;

    /* 自适应跟随的动态安全阈值 θ(t) */
    float threshold;

    /* 分级判决结果（由 wd_physic_judge 写入） */
    uint8_t alarm_level;

    /* S0-4：连续低于阈值的帧数（确定性解除用） */
    uint16_t below_frames;

    /* 2026-12-15 Phase 4：环境温度参照（WiFi API 或 DHT 来的室外/室内温度）
     * 用于"体温偏低 + 极寒环境 → 升级 L2"组合判决。
     * 默认 WD_PHYSIC_AMBIENT_INVALID(-999) 表示无有效环境参照，不触发组合升级。 */
    float ambient_temp_c;
    uint8_t ambient_valid;     /* 0=无效, 1=有效 */
} wd_physic_field_t;

/* -------------------------------------------------------------------------
 * 可调参数（默认值见 wd_physic.c；S2 起由阈值契约 wd_contract 版本化管理）
 * ---------------------------------------------------------------------- */
typedef struct {
    float    integral_k;        /* 积分累积增益，默认 0.8              */
    float    theta_learn;       /* 动态阈值学习率，默认 0.05           */
    float    integral_max;      /* 积分上限（防饱和），默认 50.0       */
    float    integral_decay;    /* 回落衰减系数（每帧），默认 0.9      */
    float    warn_thr;          /* 预警积分阈值，默认 10.0             */
    float    danger_thr;        /* 高危积分阈值，默认 25.0             */
    float    release_integral;  /* 解除积分门限，默认 5.0              */
    uint16_t release_frames;    /* 持续低于阈值多少帧后强制解除，默认 10 */
} wd_physic_params_t;

/* 默认参数（原模块级 #define 的参数化） */
void wd_physic_params_default(wd_physic_params_t *params);

/* 初始化判决场：清零 + 设定基础阈值 θ(0)。
 * params 为 NULL 时使用默认参数副本（存入 field 不可见，调用方持有 params）。 */
wd_status_t wd_physic_init(wd_physic_field_t *field, float base_threshold);

/* 喂入一个新样本（1 Hz 量级）。样本越界返回 WD_ERR_INVALID_ARG 且不改变场状态
 * ——"无数据"绝不能进入动力学（否则积分/导数被假值污染）。 */
wd_status_t wd_physic_update(wd_physic_field_t *field, int new_heart_rate,
                             const wd_physic_params_t *params);

/* 分级判决。结果写入 field->alarm_level（0/1/2），并落实解除判定：
 * 持续低于阈值达 params->release_frames 帧 → 积分清零、等级归零
 * （S0-4 修「提示不解除」；与原衰减滞回路径并存，先到先生效）。 */
wd_status_t wd_physic_judge(wd_physic_field_t *field,
                            const wd_physic_params_t *params);

/* 2026-12-15 Phase 4：渠道→量纲匹配（纯查询，不改变量）
 * 调用方在喂数据进判决核之前先过这一关：
 *   - wd_physic_match_source(SRC_WIFI_API, WD_METRIC_TEMP_BODY)  → false
 *     （WiFi 温度不能进体温判决）
 *   - wd_physic_match_source(SRC_WIFI_API, WD_METRIC_TEMP_AMB)   → true
 *     （WiFi 温度进环境参照分支）
 *   - wd_physic_match_source(SRC_PLX, WD_METRIC_TEMP_BODY)       → true
 *     （硬件 PLX 直接进体温判决）
 * 返回值：1=匹配, 0=不匹配；source 或 metric 为 UNKNOWN 时返回 0 */
uint8_t wd_physic_match_source(uint8_t source, wd_metric_t metric);

/* 2026-12-15 Phase 4：设置环境温度参照（判决核之外的辅助信息）
 * 触发"体温偏低 + 极寒环境 → 升级 L2"组合判决。
 * temp_c = WD_PHYSIC_AMBIENT_INVALID 时标记为无效（ambient_valid=0） */
void wd_physic_set_ambient(wd_physic_field_t *field, float temp_c);

#ifdef __cplusplus
}
#endif

#endif /* WD_PHYSIC_H */
