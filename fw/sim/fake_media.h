/*
 * fake_media.h - x86 测试用假介质（RAM + 故障注入）
 *
 * 用途：为 wd_dwregion / wd_anchor / wd_vbus 的掉电恢复测试提供可编程
 *       介质模型。header-only（全 static），被各 test_s1_*.c 包含。
 *
 * 两种故障注入（模拟真机掉电/介质异常，均为一次性——掉电只发生一次，
 * 命中后自动清除，"重启"即恢复正常）：
 *
 *   1) io_fail：下一次 write/erase/sync 返回 WD_ERR_IO（介质硬故障，
 *      调用方可见——与撕写的区别在于调用方能感知失败）；
 *   2) 撕写（tear）：write 范围与 [tear_off, tear_off+tear_len) 相交时，
 *      只落相交【之前】的字节并返回 OK——模拟"掉电时前半段已落盘、
 *      后半段没落，而调用方以为写成功了"。这正是锚点双槽要防的场景：
 *      提交点看似完成，介质上却是半个新值。
 *
 * erase 语义：NAND 风格，擦后全 0xFF（与真机一致：scan_frames 把
 *      0xFF 区的坏 magic 视为写前沿）。
 */

#ifndef X86_FAKE_MEDIA_H
#define X86_FAKE_MEDIA_H

#include <stdint.h>
#include <string.h>

#include "wd_types.h"
#include "wd_anchor.h"   /* wd_small_media_t（FRAM/MRAM 锚点介质抽象） */
#include "wd_chain.h"

/* 各测试只用到本头的部分 helper；未使用者标 unused 保零警告 */
#if defined(__GNUC__) || defined(__clang__)
#define FM_UNUSED __attribute__((unused))
#else
#define FM_UNUSED
#endif

/* -------------------------------------------------------------------------
 * 大容量假介质（TF 卡 / NAND：read/write/erase/sync）
 * ---------------------------------------------------------------------- */
typedef struct {
    wd_media_t media;      /* 固件看到的介质抽象（指针指向本结构） */
    uint8_t *mem;          /* 测试分配的 RAM，容量 = media.capacity   */
    int io_fail;           /* 一次性：下次 write/erase/sync 失败      */
    int tear_active;
    uint32_t tear_off;     /* 撕写区 [tear_off, tear_off+tear_len)    */
    uint32_t tear_len;
} fake_bulk_t;

static FM_UNUSED wd_status_t fm_bulk_read(void *ctx, uint32_t off, void *buf, size_t len)
{
    fake_bulk_t *f = (fake_bulk_t *)ctx;
    if ((size_t)off + len > (size_t)f->media.capacity) {
        return WD_ERR_IO;
    }
    memcpy(buf, f->mem + off, len);
    return WD_OK;
}

static FM_UNUSED wd_status_t fm_bulk_write(void *ctx, uint32_t off, const void *buf,
                                 size_t len)
{
    fake_bulk_t *f = (fake_bulk_t *)ctx;

    if ((size_t)off + len > (size_t)f->media.capacity) {
        return WD_ERR_IO;
    }
    if (f->io_fail) {
        f->io_fail = 0;
        return WD_ERR_IO;
    }
#ifndef FM_NO_TEAR /* 反向验证：-DFM_NO_TEAR 禁用撕写，掉电用例须精确红 */
    if (f->tear_active) {
        /* 掉电点 tear_off：本次写若跨越掉电点，只落其前的部分
         * （off 已过掉电点则一字节不落）；不相交则正常落盘且撕写配置
         * 保留——掉电是一次事件，跨越它的写被截断，未跨越的不受影响。
         * 这正是 slot_write「数据区先落、CRC 后落」两段式写的关键：
         * 掉电点在 CRC 区中段时，数据区整段落盘、CRC 只落前半。 */
        if ((size_t)off + len > (size_t)f->tear_off &&
            off < f->tear_off + f->tear_len) {
            size_t cut = (off >= f->tear_off) ? 0u
                                              : (size_t)(f->tear_off - off);
            if (cut > len) {
                cut = len;
            }
            f->tear_active = 0;
            if (cut > 0u) {
                memcpy(f->mem + off, buf, cut);
            }
            return WD_OK; /* 调用方无感知：它以为整段都写成功了 */
        }
    }
#endif /* !FM_NO_TEAR */
    memcpy(f->mem + off, buf, len);
    return WD_OK;
}

static FM_UNUSED wd_status_t fm_bulk_erase(void *ctx, uint32_t off, size_t len)
{
    fake_bulk_t *f = (fake_bulk_t *)ctx;

    if ((size_t)off + len > (size_t)f->media.capacity) {
        return WD_ERR_IO;
    }
    if (f->io_fail) {
        f->io_fail = 0;
        return WD_ERR_IO;
    }
    memset(f->mem + off, 0xFF, len);
    return WD_OK;
}

static FM_UNUSED wd_status_t fm_bulk_sync(void *ctx)
{
    fake_bulk_t *f = (fake_bulk_t *)ctx;

    if (f->io_fail) {
        f->io_fail = 0;
        return WD_ERR_IO;
    }
    return WD_OK; /* RAM 写入立即可见，sync 是空操作 */
}

static FM_UNUSED void fm_bulk_attach(fake_bulk_t *f, uint8_t *mem, uint32_t cap,
                           uint32_t erase_block, uint32_t write_unit)
{
    memset(f, 0, sizeof(*f));
    f->mem = mem;
    f->media.read = fm_bulk_read;
    f->media.write = fm_bulk_write;
    f->media.erase = fm_bulk_erase;
    f->media.sync = fm_bulk_sync;
    f->media.ctx = f;
    f->media.capacity = cap;
    f->media.erase_block = erase_block;
    f->media.write_unit = write_unit;
}

/* 故障注入 helpers */
static FM_UNUSED void fm_fail_next_io(fake_bulk_t *f) { f->io_fail = 1; }
static FM_UNUSED void fm_tear_at(fake_bulk_t *f, uint32_t off, uint32_t len)
{
    f->tear_active = 1;
    f->tear_off = off;
    f->tear_len = len;
}
static FM_UNUSED void fm_tear_clear(fake_bulk_t *f) { f->tear_active = 0; }

/* -------------------------------------------------------------------------
 * 小容量假介质（FRAM / MRAM：字节级 read/write，无需擦除）
 * ---------------------------------------------------------------------- */
typedef struct {
    wd_small_media_t media;
    uint8_t *mem;
    int io_fail;
    int tear_active;
    uint32_t tear_off;
    uint32_t tear_len;
} fake_small_t;

static FM_UNUSED wd_status_t fm_small_read(void *ctx, uint32_t off, void *buf, size_t len)
{
    fake_small_t *f = (fake_small_t *)ctx;
    if ((size_t)off + len > (size_t)f->media.capacity) {
        return WD_ERR_IO;
    }
    memcpy(buf, f->mem + off, len);
    return WD_OK;
}

static FM_UNUSED wd_status_t fm_small_write(void *ctx, uint32_t off, const void *buf,
                                  size_t len)
{
    fake_small_t *f = (fake_small_t *)ctx;

    if ((size_t)off + len > (size_t)f->media.capacity) {
        return WD_ERR_IO;
    }
    if (f->io_fail) {
        f->io_fail = 0;
        return WD_ERR_IO;
    }
#ifndef FM_NO_TEAR
    if (f->tear_active) {
        /* 同 fm_bulk_write：跨越掉电点的写被截断，不相交的写正常落盘 */
        if ((size_t)off + len > (size_t)f->tear_off &&
            off < f->tear_off + f->tear_len) {
            size_t cut = (off >= f->tear_off) ? 0u
                                              : (size_t)(f->tear_off - off);
            if (cut > len) {
                cut = len;
            }
            f->tear_active = 0;
            if (cut > 0u) {
                memcpy(f->mem + off, buf, cut);
            }
            return WD_OK;
        }
    }
#endif /* !FM_NO_TEAR */
    memcpy(f->mem + off, buf, len);
    return WD_OK;
}

static FM_UNUSED void fm_small_attach(fake_small_t *f, uint8_t *mem, uint32_t cap)
{
    memset(f, 0, sizeof(*f));
    f->mem = mem;
    f->media.read = fm_small_read;
    f->media.write = fm_small_write;
    f->media.ctx = f;
    f->media.capacity = cap;
}

static FM_UNUSED void fm_small_fail_next_io(fake_small_t *f) { f->io_fail = 1; }
static FM_UNUSED void fm_small_tear_at(fake_small_t *f, uint32_t off, uint32_t len)
{
    f->tear_active = 1;
    f->tear_off = off;
    f->tear_len = len;
}

/* -------------------------------------------------------------------------
 * read_from 深验回调：逐帧核对 seq 连续 + ts 连续 + 哈希链自洽
 * （read_from 内部已全量 replay，这里再用 wd_chain_verify 独立复核一遍）
 *
 * expect_seq 基准：reset 时传 0 = 以首帧实际 seq 为基准（reclaim 后续写
 * 的首帧 seq 不必是 1——序号全局单调不回退）；传非 0 = 显式期望首帧 seq。
 * 定基准后逐帧 +1，跳号/断档仍会红。
 * skip_hash：1 = 不验哈希链——read_from 的半路接入视图（from_seq 过滤）
 *   没有 prev_hash 起点，无从验起；该场景的链完整性由 read_from 内部
 *   对 [base, write_ptr) 的全量 replay 保证，本回调只验计数/连续性/内容。
 * ---------------------------------------------------------------------- */
typedef struct {
    uint32_t expect_seq;   /* 下一帧期望 seq（0 = 首帧定基准）           */
    uint32_t base_ts;      /* ts = base_ts + (seq-1)，调用方给           */
    uint32_t count;
    int ok;                /* 1 = 所有断言满足                           */
    int skip_hash;         /* 1 = 跳过哈希链深验（半路接入视图）         */
    uint8_t prev[WD_HASH_LEN]; /* 链上携带的上一帧 self_hash             */
} fm_collect_t;

static FM_UNUSED void fm_collect_reset(fm_collect_t *c, uint32_t first_seq,
                             uint32_t base_ts, int skip_hash)
{
    memset(c, 0, sizeof(*c));
    c->expect_seq = first_seq;
    c->base_ts = base_ts;
    c->ok = 1;
    c->skip_hash = skip_hash;
}

static FM_UNUSED void fm_collect_cb(uint32_t seq, uint32_t ts, const void *payload,
                          size_t len, const uint8_t hash[WD_HASH_LEN],
                          void *user)
{
    fm_collect_t *c = (fm_collect_t *)user;

    c->count++;
    if (c->count == 1u && c->expect_seq == 0u) {
        c->expect_seq = seq; /* 首帧定基准 */
    }
    if (seq != c->expect_seq) {
        c->ok = 0; /* 序号断档/跳号 */
    }
    if (ts != c->base_ts + (seq - 1u)) {
        c->ok = 0; /* 时间戳断档 */
    }
    if (!c->skip_hash &&
        wd_chain_verify(c->prev, payload, len, hash) != WD_OK) {
        c->ok = 0; /* 哈希链断 */
    }
    memcpy(c->prev, hash, WD_HASH_LEN);
    c->expect_seq = seq + 1u;
}

#endif /* X86_FAKE_MEDIA_H */
