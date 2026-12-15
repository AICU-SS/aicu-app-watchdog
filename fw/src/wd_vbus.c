/*
 * wd_vbus.c - 虚拟总线（S1-4）
 *
 * 状态: 已实现（x86 测试见 html/x86-emu/test_s1_region.c）
 * 计划: doc/🟠-decision/01-开发计划.md S1-4
 * 上游: aicu-ss/doc/AICU-SS-AI具身设计路线-收敛版-2026-10-18.md §14.1、§18.6、§19.4
 *
 * 组合而非继承：reg（bulk 介质 + 帧 + 链）+ anchor（FRAM 提交点）。
 * 写入唯一入口 = seal；提交点 = sync（先帧后锚，见 wd_dwregion.c）。
 * 降级只读纪律见 wd_vbus.h 头注释。
 */

#include "wd_vbus.h"

#include <string.h>

/* 计数回调（verify ② 用）：不吐数据，只数帧 */
static void vbus_count_cb(uint32_t seq, uint32_t ts, const void *payload,
                          size_t len, const uint8_t hash[WD_HASH_LEN],
                          void *user)
{
    uint32_t *count = (uint32_t *)user;
    (void)seq; (void)ts; (void)payload; (void)len; (void)hash;
    if (count != NULL) {
        (*count)++;
    }
}

wd_status_t wd_vbus_init(wd_vbus_t *bus,
                         const wd_media_t *bulk,
                         uint32_t base, uint32_t limit,
                         const wd_small_media_t *anchor_media)
{
    wd_status_t st;

    if (bus == NULL) {
        return WD_ERR_INVALID_ARG;
    }
    memset(bus, 0, sizeof(*bus));
    bus->anchor_media = anchor_media;

    st = wd_dwregion_open(&bus->reg, bulk, base, limit, anchor_media);
    if (st != WD_OK) {
        if (st == WD_ERR_ANCHOR_MISMATCH) {
            /* 锚点本身不可信（双槽皆坏/被擦/与介质矛盾）但介质可能完好：
             * 退回扫描模式争取只读访问（洞盲区见 wd_dwregion.h 边界说明）。 */
            wd_status_t st2 = wd_dwregion_open(&bus->reg, bulk, base, limit,
                                               NULL);
            if (st2 == WD_OK) {
                bus->read_only = 1; /* 可读不可写 */
                return WD_OK;
            }
            bus->read_only = 1;
            bus->init_error = st2;
            return st2;
        }
        /* CHAIN_BROKEN 等：提交区已证损坏——不退回扫描模式静默服务前缀，
         * 整体锁死等运维（ reclaim 也拒绝：断链是取证对象不是垃圾）。 */
        bus->read_only = 1;
        bus->init_error = st;
        return st;
    }
    if (!bus->reg.anchor_ok) {
        bus->read_only = 1; /* 扫描降级：禁写（见头文件纪律） */
    }
    if (anchor_media != NULL) {
        /* 锚点镜像（best-effort：open 已载入过，此处失败只影响镜像展示） */
        (void)wd_anchor_load(anchor_media, &bus->anchor);
    }
    return WD_OK;
}

wd_status_t wd_vbus_seal(wd_vbus_t *bus, uint32_t ts,
                         const void *payload, size_t len)
{
    if (bus == NULL) {
        return WD_ERR_INVALID_ARG;
    }
    if (bus->init_error != WD_OK) {
        return bus->init_error;
    }
    if (bus->read_only) {
        return WD_ERR_DEGRADED;
    }
    return wd_dwregion_append(&bus->reg, ts, payload, len);
}

wd_status_t wd_vbus_sync(wd_vbus_t *bus)
{
    wd_status_t st;

    if (bus == NULL) {
        return WD_ERR_INVALID_ARG;
    }
    if (bus->init_error != WD_OK) {
        return bus->init_error;
    }
    if (bus->read_only) {
        return WD_ERR_DEGRADED;
    }
    st = wd_dwregion_sync(&bus->reg);
    if (st == WD_OK && bus->anchor_media != NULL) {
        (void)wd_anchor_load(bus->anchor_media, &bus->anchor); /* 刷新镜像 */
    }
    return st;
}

wd_status_t wd_vbus_read(wd_vbus_t *bus, uint32_t from_seq,
                         wd_record_cb cb, void *user)
{
    if (bus == NULL) {
        return WD_ERR_INVALID_ARG;
    }
    if (bus->init_error != WD_OK) {
        return bus->init_error;
    }
    return wd_dwregion_read_from(&bus->reg, from_seq, cb, user);
}

wd_status_t wd_vbus_verify(wd_vbus_t *bus, uint32_t *broken_seq)
{
    uint32_t broken = 0;
    wd_status_t st;

    if (bus == NULL) {
        return WD_ERR_INVALID_ARG;
    }
    if (bus->init_error != WD_OK) {
        return bus->init_error;
    }
    /* ① 重放：哈希失配可定位到 seq */
    st = wd_chain_replay(bus->reg.media, bus->reg.base, bus->reg.write_ptr,
                         &broken);
    if (st != WD_OK) {
        if (broken_seq != NULL) {
            *broken_seq = broken;
        }
        return st;
    }
    /* ② 连续性强校验：read_from 内部会查洞（replay 的"坏 magic=前沿"
     *    语义放过的中段洞，在这里现形）——用计数回调空转一遍 */
    {
        uint32_t count = 0;
        st = wd_vbus_read(bus, 0u, vbus_count_cb, &count);
        if (st != WD_OK) {
            if (broken_seq != NULL) {
                *broken_seq = 0; /* 洞型损坏无法定位序号，诚实置 0 */
            }
            return st;
        }
    }
    if (broken_seq != NULL) {
        *broken_seq = 0;
    }
    return WD_OK;
}

wd_status_t wd_vbus_reclaim(wd_vbus_t *bus, uint32_t upto_seq)
{
    wd_status_t st;
    uint8_t zero[WD_HASH_LEN];

    if (bus == NULL) {
        return WD_ERR_INVALID_ARG;
    }
    if (bus->init_error != WD_OK) {
        /* 锁死态（扫描也救不回）不擦证据——断链是取证对象，不是垃圾 */
        return bus->init_error;
    }
    st = wd_dwregion_reclaim(&bus->reg, upto_seq);
    if (st != WD_OK) {
        return st;
    }
    /* 降级扫描模式下 reg 未持锚点句柄，这里补重基（立即自愈，不等首写）。
     * seq 沿用 reg.chain.seq（不归零）：序号全局单调，锚点同步写「空链」
     * 权威值，避免旧槽残留高 seq 在 load 时胜出（同 wd_dwregion_reclaim）。 */
    if (bus->anchor_media != NULL && bus->reg.anchor_media == NULL) {
        memset(zero, 0, WD_HASH_LEN);
        st = wd_anchor_update(bus->anchor_media, bus->reg.base,
                              bus->reg.chain.seq, zero);
        if (st != WD_OK) {
            return WD_ERR_IO;
        }
        bus->reg.anchor_media = bus->anchor_media;
        bus->reg.anchor_ok = 1;
    }
    bus->read_only = 0; /* 重锚完成，自愈退出降级 */
    return WD_OK;
}
