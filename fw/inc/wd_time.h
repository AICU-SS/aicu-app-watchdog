/*
 * wd_time.h - 可信时间与夜间窗口
 *
 * 职责：替代原 .ino 里 `millis()/3600000 % 24` 的假小时（S0-3）。
 *       millis() 是上电以来的毫秒数，除以 3600000 得到的是"上电第几小时"，
 *       与墙上时钟的小时数没有任何关系；再叠加硬编码 20-8 兜底窗口，
 *       断网即判错。本模块只做两件事：
 *       1) NTP 同步成功后，按经过时间外推当前小时（回绕安全）；
 *       2) 从未同步 / 外推超期 → 时间不可信（UNKNOWN），不猜。
 * 阶段：S0-3
 * 上游：doc/🟠-decision/01-开发计划.md S0-3；.ino NetworkTimeManager
 *
 * 调用方策略（本项目判据：漏检致命 > 误报可容忍，见战略定位文档 §2.2）：
 *   UNKNOWN → 设备保持待命（armed），但所有记录打 time_untrusted 标记——
 *   宁可全天待命多几声 chatter，不可因时间不可信而漏判；同时证据链
 *   不得把不可信时间戳当成可信时间戳。
 */

#ifndef WD_TIME_H
#define WD_TIME_H

#include <stdbool.h>
#include <stdint.h>

#include "wd_types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    WD_TIME_NIGHT   = 0,  /* 处于夜间窗口内                    */
    WD_TIME_DAY     = 1,  /* 处于日间                          */
    WD_TIME_UNKNOWN = 2   /* 时间不可信（未同步或外推超期）    */
} wd_night_state_t;

/* 配置（.ino SystemConfig 的可信时间部分） */
typedef struct {
    int32_t  gmt_offset_sec;      /* 时区偏移（秒），默认 +8h = 28800   */
    int16_t  night_start_hour;    /* 夜间开始小时，0-23，默认 23        */
    int16_t  night_end_hour;      /* 夜间结束小时，0-24，默认 7         */
    uint32_t extrapolate_limit_ms;/* 距上次同步超过此值 → UNKNOWN，默认 12h */
} wd_time_cfg_t;

/* 运行态（NTP 同步记录） */
typedef struct {
    bool     time_synced;     /* NTP 是否成功同步过                    */
    int32_t  last_sync_epoch; /* 上次同步时刻的 Unix 时间（秒）        */
    uint32_t last_sync_ms;    /* 上次同步时的 millis()                 */
} wd_time_state_t;

/* 默认配置（对齐 .ino 现状：UTC+8、夜间 23:00-07:00、外推上限 12h） */
void wd_time_cfg_default(wd_time_cfg_t *cfg);

/* 初始化为"从未同步" */
void wd_time_state_init(wd_time_state_t *st);

/* NTP 同步成功时调用。epoch 必须 > 0（Unix 纪元后），否则拒绝并不改变状态。 */
wd_status_t wd_time_mark_synced(wd_time_state_t *st, int32_t epoch,
                                uint32_t now_ms);

/* 当前小时（0-23）。不可信（未同步/外推超期）返回 -1。
 * 外推：epoch ≈ last_sync_epoch + (now_ms - last_sync_ms)/1000，
 * 毫秒 32 位回绕安全（无符号减法）。 */
int wd_time_current_hour(const wd_time_state_t *st, const wd_time_cfg_t *cfg,
                         uint32_t now_ms);

/* 当前是本日第几秒（0-86359，已含时区偏移）。不可信返回 -1。
 * 供诊断输出格式化 HH:MM:SS——估计时间只能来自这一个真相源。 */
int wd_time_sec_of_day(const wd_time_state_t *st, const wd_time_cfg_t *cfg,
                       uint32_t now_ms);

/* 当前估计时刻（Unix 纪元秒）。不可信（未同步/外推超期）返回 -1。
 * 与 sec_of_day 同一外推引擎（同一上限判据），只差在不过时区、不
 * 取模——供见证记录的 ts 使用（记录层另有 clock_trust 三态表达可
 * 信度；本函数只回答「估计值是多少」，不回答「可不可信」，两个问
 * 题不混在一个返回值里）。
 * 注意 int32 纪元 2038 年溢出——产品寿命内不触及，记入技术债。 */
int32_t wd_time_epoch_est(const wd_time_state_t *st, const wd_time_cfg_t *cfg,
                          uint32_t now_ms);

/* 夜间窗口判定。时间不可信 → WD_TIME_UNKNOWN（调用方按"保持待命"处理）。 */
wd_night_state_t wd_time_night_state(const wd_time_state_t *st,
                                     const wd_time_cfg_t *cfg,
                                     uint32_t now_ms);

#ifdef __cplusplus
}
#endif

#endif /* WD_TIME_H */
