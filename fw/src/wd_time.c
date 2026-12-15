/*
 * wd_time.c - 可信时间与夜间窗口（S0-3）
 *
 * 状态: 已实现（x86 测试见 html/x86-emu/test_s0.c）
 * 计划: doc/🟠-decision/01-开发计划.md S0-3
 */

#include "wd_time.h"

#include <stddef.h>

#define WD_TIME_SEC_PER_DAY 86400

void wd_time_cfg_default(wd_time_cfg_t *cfg)
{
    if (cfg == NULL) {
        return;
    }
    cfg->gmt_offset_sec       = 8 * 3600;              /* UTC+8            */
    cfg->night_start_hour     = 23;                    /* 23:00            */
    cfg->night_end_hour       = 7;                     /* 07:00            */
    cfg->extrapolate_limit_ms = 12u * 3600u * 1000u;   /* 12h              */
}

void wd_time_state_init(wd_time_state_t *st)
{
    if (st == NULL) {
        return;
    }
    st->time_synced     = false;
    st->last_sync_epoch = 0;
    st->last_sync_ms    = 0;
}

wd_status_t wd_time_mark_synced(wd_time_state_t *st, int32_t epoch,
                                uint32_t now_ms)
{
    if (st == NULL || epoch <= 0) {
        return WD_ERR_INVALID_ARG;
    }
    st->time_synced     = true;
    st->last_sync_epoch = epoch;
    st->last_sync_ms    = now_ms;
    return WD_OK;
}

int wd_time_current_hour(const wd_time_state_t *st, const wd_time_cfg_t *cfg,
                         uint32_t now_ms)
{
    int sec = wd_time_sec_of_day(st, cfg, now_ms);
    return (sec < 0) ? -1 : sec / 3600;
}

int wd_time_sec_of_day(const wd_time_state_t *st, const wd_time_cfg_t *cfg,
                       uint32_t now_ms)
{
    if (st == NULL || cfg == NULL || !st->time_synced) {
        return -1;
    }

    /* 无符号减法：32 位毫秒回绕（约 49.7 天）后仍得到正确的经过时间，
     * 只要真实经过时间 < 2^32 ms——超期情况反正会被下面的上限判掉。 */
    uint32_t elapsed_ms = now_ms - st->last_sync_ms;
    if (elapsed_ms > cfg->extrapolate_limit_ms) {
        return -1;
    }

    int32_t epoch = st->last_sync_epoch + (int32_t)(elapsed_ms / 1000u);
    int32_t local = epoch + cfg->gmt_offset_sec;

    /* 向下取整的模（防止 local 为负时截断除法的坑） */
    int32_t sec_of_day = ((local % WD_TIME_SEC_PER_DAY) + WD_TIME_SEC_PER_DAY)
                         % WD_TIME_SEC_PER_DAY;
    return (int)sec_of_day;
}

int32_t wd_time_epoch_est(const wd_time_state_t *st, const wd_time_cfg_t *cfg,
                          uint32_t now_ms)
{
    if (st == NULL || cfg == NULL || !st->time_synced) {
        return -1;
    }
    /* 无符号减法：32 位毫秒回绕后仍得到正确的经过时间（同 sec_of_day）；
     * 外推超期与 sec_of_day 同一判据——超过上限即不可信，不给估计值。 */
    uint32_t elapsed_ms = now_ms - st->last_sync_ms;
    if (elapsed_ms > cfg->extrapolate_limit_ms) {
        return -1;
    }
    return st->last_sync_epoch + (int32_t)(elapsed_ms / 1000u);
}

static bool wd_time_in_window(int hour, const wd_time_cfg_t *cfg)
{
    int start = (int)cfg->night_start_hour;
    int end   = (int)cfg->night_end_hour;

    if (start == 0 && end == 24) {
        return true;            /* 全天窗口（.ino 的 NIGHT ON） */
    }
    if (start < end) {
        return hour >= start && hour < end;
    }
    if (start > end) {
        return hour >= start || hour < end;   /* 跨午夜 */
    }
    return false;               /* start == end（非 0/24）→ 空窗口 */
}

wd_night_state_t wd_time_night_state(const wd_time_state_t *st,
                                     const wd_time_cfg_t *cfg,
                                     uint32_t now_ms)
{
    int hour = wd_time_current_hour(st, cfg, now_ms);
    if (hour < 0) {
        return WD_TIME_UNKNOWN;
    }
    return wd_time_in_window(hour, cfg) ? WD_TIME_NIGHT : WD_TIME_DAY;
}
