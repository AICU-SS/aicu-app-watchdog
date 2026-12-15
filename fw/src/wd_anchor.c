/*
 * wd_anchor.c - 锚点（S1-3）
 *
 * 状态: 已实现（x86 测试见 fw/tests/test_s1_crc_anchor.c）
 * 计划: doc/🟠-decision/01-开发计划.md S1-3
 * 上游: aicu-ss/doc/AICU-SS-AI具身设计路线-收敛版-2026-10-18.md §18.4、§19.3
 *
 * 双槽 ping-pong + CRC 提交点，策略与残留风险见 wd_anchor.h 头注释。
 * 线格式显式序列化（偏移量写死），不依赖 wd_anchor_t 的结构体填充——
 * 换编译器/字长时介质上的字节布局不动。
 */

#include "wd_anchor.h"

#include "wd_crc32.h"

#include <string.h>

/* 槽内线格式偏移 */
#define OFF_MAGIC     0u
#define OFF_VERSION   4u
#define OFF_WRITE_PTR 8u
#define OFF_SEQ       12u
#define OFF_HEAD      16u   /* 32 字节 */
#define OFF_CRC       48u   /* 覆盖 [0, 48) */

static void put_u32(uint8_t *b, uint32_t v)
{
    b[0] = (uint8_t)(v & 0xFFu);
    b[1] = (uint8_t)((v >> 8) & 0xFFu);
    b[2] = (uint8_t)((v >> 16) & 0xFFu);
    b[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static uint32_t get_u32(const uint8_t *b)
{
    return (uint32_t)b[0] | ((uint32_t)b[1] << 8) |
           ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
}

/* 序列化一槽；CRC 由本函数计算并置于 OFF_CRC */
static void anchor_serialize(uint8_t slot[WD_ANCHOR_SLOT_SIZE],
                             const wd_anchor_t *a)
{
    memset(slot, 0, WD_ANCHOR_SLOT_SIZE);
    put_u32(slot + OFF_MAGIC, WD_ANCHOR_MAGIC);
    put_u32(slot + OFF_VERSION, WD_ANCHOR_VERSION);
    put_u32(slot + OFF_WRITE_PTR, a->write_ptr);
    put_u32(slot + OFF_SEQ, a->seq);
    memcpy(slot + OFF_HEAD, a->head_hash, WD_HASH_LEN);
    put_u32(slot + OFF_CRC, wd_crc32(slot, OFF_CRC));
}

/* 反序列化 + 自校验；成功返回 WD_OK */
static wd_status_t anchor_parse(const uint8_t slot[WD_ANCHOR_SLOT_SIZE],
                                wd_anchor_t *out)
{
    uint32_t crc;

    if (get_u32(slot + OFF_MAGIC) != WD_ANCHOR_MAGIC) {
        return WD_ERR_ANCHOR_MISMATCH;
    }
    if (get_u32(slot + OFF_VERSION) != WD_ANCHOR_VERSION) {
        return WD_ERR_ANCHOR_MISMATCH; /* 版本不符拒载，不猜旧布局 */
    }
    crc = get_u32(slot + OFF_CRC);
    if (crc != wd_crc32(slot, OFF_CRC)) {
        return WD_ERR_ANCHOR_MISMATCH;
    }
    out->magic = WD_ANCHOR_MAGIC;
    out->version = WD_ANCHOR_VERSION;
    out->write_ptr = get_u32(slot + OFF_WRITE_PTR);
    out->seq = get_u32(slot + OFF_SEQ);
    memcpy(out->head_hash, slot + OFF_HEAD, WD_HASH_LEN);
    out->crc32 = crc;
    return WD_OK;
}

static wd_status_t slot_read(const wd_small_media_t *m, uint32_t idx,
                             uint8_t slot[WD_ANCHOR_SLOT_SIZE])
{
    return m->read(m->ctx, idx * WD_ANCHOR_SLOT_SIZE, slot,
                   WD_ANCHOR_SLOT_SIZE);
}

static wd_status_t slot_write(const wd_small_media_t *m, uint32_t idx,
                              const uint8_t slot[WD_ANCHOR_SLOT_SIZE])
{
    /* 提交点：数据区先落，CRC 最后落。掉电撕写时 CRC 区仍是旧值，
     * 撕开的槽必然失配（除非恰好拼出合法 CRC，概率 ~2^-32）。 */
    wd_status_t st = m->write(m->ctx, idx * WD_ANCHOR_SLOT_SIZE, slot, OFF_CRC);
    if (st != WD_OK) {
        return st;
    }
    return m->write(m->ctx, idx * WD_ANCHOR_SLOT_SIZE + OFF_CRC,
                    slot + OFF_CRC, 4u);
}

/* 读两槽并各自解析；valid[i]/v[i] 输出。任一 read 失败返 WD_ERR_IO */
static wd_status_t read_both(const wd_small_media_t *m,
                             uint8_t s[2][WD_ANCHOR_SLOT_SIZE],
                             int valid[2], wd_anchor_t v[2])
{
    uint32_t idx;

    for (idx = 0; idx < 2u; idx++) {
        wd_status_t st = slot_read(m, idx, s[idx]);
        if (st != WD_OK) {
            return WD_ERR_IO;
        }
        valid[idx] = (anchor_parse(s[idx], &v[idx]) == WD_OK);
    }
    return WD_OK;
}

wd_status_t wd_anchor_load(const wd_small_media_t *m, wd_anchor_t *out)
{
    uint8_t s[2][WD_ANCHOR_SLOT_SIZE];
    int valid[2];
    wd_anchor_t v[2];
    int have = 0;

    if (m == NULL || m->read == NULL || out == NULL) {
        return WD_ERR_INVALID_ARG;
    }
    if (m->capacity < 2u * WD_ANCHOR_SLOT_SIZE) {
        return WD_ERR_INVALID_ARG; /* 容不下双槽，配置错误而非数据错误 */
    }
    if (read_both(m, s, valid, v) != WD_OK) {
        return WD_ERR_IO;
    }
    if (valid[0] && valid[1]) {
        /* 两槽都有效取 seq 更高者（单调推进，防锚点回退） */
        *out = (v[0].seq >= v[1].seq) ? v[0] : v[1];
        have = 1;
    } else if (valid[0]) {
        *out = v[0];
        have = 1;
    } else if (valid[1]) {
        *out = v[1];
        have = 1;
    }
    return have ? WD_OK : WD_ERR_ANCHOR_MISMATCH;
}

wd_status_t wd_anchor_store(const wd_small_media_t *m, const wd_anchor_t *in)
{
    uint8_t slot[WD_ANCHOR_SLOT_SIZE];
    uint8_t s[2][WD_ANCHOR_SLOT_SIZE];
    int valid[2];
    wd_anchor_t v[2];
    uint32_t target;
    wd_anchor_t fresh;

    if (m == NULL || m->write == NULL || in == NULL) {
        return WD_ERR_INVALID_ARG;
    }
    if (m->capacity < 2u * WD_ANCHOR_SLOT_SIZE) {
        return WD_ERR_INVALID_ARG;
    }
    /* 构造新锚点镜像（CRC 由 serialize 重算，绝不信任调用方填的 crc32） */
    fresh = *in;
    fresh.magic = WD_ANCHOR_MAGIC;
    fresh.version = WD_ANCHOR_VERSION;
    anchor_serialize(slot, &fresh);

    if (read_both(m, s, valid, v) != WD_OK) {
        return WD_ERR_IO;
    }
    /* 目标槽 = 非当前有效基准的那个；两槽皆无效时写槽 0 */
    if (valid[0] && !valid[1]) {
        target = 1u;
    } else if (!valid[0] && valid[1]) {
        target = 0u;
    } else if (valid[0] && valid[1]) {
        /* 两槽都有效：覆写 seq 更低者，高序槽留作旧基准 */
        target = (v[0].seq <= v[1].seq) ? 0u : 1u;
    } else {
        target = 0u;
    }
    return slot_write(m, target, slot);
}

wd_status_t wd_anchor_update(const wd_small_media_t *m,
                             uint32_t write_ptr,
                             uint32_t seq,
                             const uint8_t head_hash[WD_HASH_LEN])
{
    wd_anchor_t a;

    if (head_hash == NULL) {
        return WD_ERR_INVALID_ARG;
    }
    a.magic = WD_ANCHOR_MAGIC;
    a.version = WD_ANCHOR_VERSION;
    a.write_ptr = write_ptr;
    a.seq = seq;
    memcpy(a.head_hash, head_hash, WD_HASH_LEN);
    a.crc32 = 0u; /* store 内重算 */
    return wd_anchor_store(m, &a);
}
