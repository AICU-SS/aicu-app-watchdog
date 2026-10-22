/*
 * wd_dwregion.c - 直写持久化区（S1-2）
 *
 * 状态: 已实现（x86 测试见 x86-emu/test_s1_region.c）
 * 计划: docs/开发计划-AI具身见证链.md S1-2
 * 上游: aicu-ss/doc/AICU-SS-AI具身设计路线-收敛版-2026-10-18.md §14.4、§19.1、§19.2
 *
 * 提交点语义（掉电恢复正确性的核心）：
 *   append   = 帧写介质 + 内存态推进（未提交）
 *   sync     = ① media->sync（帧持久）→ ② 锚点原子更新（提交点）
 *   掉电落在 ① 后 ② 前：锚点滞后，恢复时锚点之后的帧按未提交污染丢弃；
 *   掉电落在 ② 中间：锚点双槽保证读到旧锚点或新锚点（见 wd_anchor.c）。
 *
 * 恢复时的两项强校验（锚点路径）：
 *   a) [base, anchor.write_ptr) 必须全部是完整有效帧（连续无洞）——
 *      洞 = 已提交区被篡改/损坏，WD_ERR_CHAIN_BROKEN；
 *   b) 重放验链 + 末帧 self_hash/seq 必须与锚点一致——不一致 =
 *      WD_ERR_ANCHOR_MISMATCH（锚点与介质矛盾，不猜谁对）。
 */

#include "wd_dwregion.h"

#include "wd_crc32.h"
#include "wd_sha256.h"

#include <string.h>

#define HDR_SIZE ((uint32_t)sizeof(wd_frame_hdr_t))

/* 扫描 [start, end)：确认全为完整有效帧。
 * 输出：frontier（第一个非帧位置）、last_seq/last_hash（末帧，无帧时为 0）。
 * 返回 WD_OK 表示 [start, frontier) 是全帧；洞/半帧使 frontier < end。 */
static wd_status_t scan_frames(const wd_media_t *media, uint32_t start,
                               uint32_t end, uint32_t *frontier,
                               uint32_t *last_seq, uint8_t last_hash[WD_HASH_LEN])
{
    uint32_t off = start;
    uint32_t seq = 0;
    uint8_t hash[WD_HASH_LEN];

    memset(hash, 0, WD_HASH_LEN);
    while (end - off >= HDR_SIZE) {
        wd_frame_hdr_t hdr;
        wd_status_t st = media->read(media->ctx, off, &hdr, (size_t)HDR_SIZE);
        if (st != WD_OK) {
            return WD_ERR_IO;
        }
        if (hdr.magic != WD_FRAME_MAGIC) {
            break; /* 未初始化/已擦除区 = 写前沿 */
        }
        if (hdr.len > end - off - HDR_SIZE) {
            break; /* 半帧：断电写一半，属污染 */
        }
        off += HDR_SIZE + hdr.len;
        seq = hdr.seq;
        memcpy(hash, hdr.self_hash, WD_HASH_LEN);
    }
    *frontier = off;
    *last_seq = seq;
    if (last_hash != NULL) {
        memcpy(last_hash, hash, WD_HASH_LEN);
    }
    return WD_OK;
}

/* 无锚点的降级恢复：扫到写前沿为止，重放验链 */
static wd_status_t recover_by_scan(wd_dwregion_t *reg)
{
    uint32_t frontier = reg->base;
    uint32_t last_seq = 0;
    uint8_t last_hash[WD_HASH_LEN];
    uint32_t broken = 0;
    wd_status_t st;

    st = scan_frames(reg->media, reg->base, reg->base + reg->limit,
                     &frontier, &last_seq, last_hash);
    if (st != WD_OK) {
        return st;
    }
    /* 前沿之前的链必须完整（前沿处允许坏 magic/半帧——那是污染不是篡改） */
    st = wd_chain_replay(reg->media, reg->base, frontier, &broken);
    if (st != WD_OK) {
        return st;
    }
    reg->write_ptr = frontier;
    reg->chain.seq = last_seq;
    memcpy(reg->chain.head, last_hash, WD_HASH_LEN);
    reg->anchor_ok = 0; /* 降级口径诚实标记 */
    return WD_OK;
}

wd_status_t wd_dwregion_open(wd_dwregion_t *reg,
                             const wd_media_t *media,
                             uint32_t base, uint32_t limit,
                             const wd_small_media_t *anchor_media)
{
    wd_status_t st;

    if (reg == NULL || media == NULL || media->read == NULL ||
        media->write == NULL || media->erase == NULL || media->sync == NULL) {
        return WD_ERR_INVALID_ARG;
    }
    if (limit < HDR_SIZE + 1u || base > media->capacity ||
        limit > media->capacity - base) {
        return WD_ERR_INVALID_ARG; /* 区越界或容不下一帧 */
    }
    if (anchor_media != NULL &&
        anchor_media->capacity < 2u * WD_ANCHOR_SLOT_SIZE) {
        return WD_ERR_INVALID_ARG;
    }

    memset(reg, 0, sizeof(*reg));
    reg->media = media;
    reg->base = base;
    reg->limit = limit;
    reg->write_ptr = base;
    reg->anchor_media = anchor_media;
    reg->anchor_ok = 0;
    st = wd_chain_init(&reg->chain);
    if (st != WD_OK) {
        return st;
    }

    if (anchor_media != NULL) {
        wd_anchor_t a;
        st = wd_anchor_load(anchor_media, &a);
        if (st == WD_OK) {
            uint32_t frontier = base;
            uint32_t last_seq = 0;
            uint8_t last_hash[WD_HASH_LEN];
            uint32_t broken = 0;
            uint8_t zero[WD_HASH_LEN];

            if (a.write_ptr < base || a.write_ptr > base + limit) {
                return WD_ERR_ANCHOR_MISMATCH; /* 锚点指向区外 */
            }
            /* a) 已提交区必须全帧无洞 */
            st = scan_frames(media, base, a.write_ptr, &frontier,
                             &last_seq, last_hash);
            if (st != WD_OK) {
                return st;
            }
            if (frontier != a.write_ptr) {
                return WD_ERR_CHAIN_BROKEN; /* 提交区里有洞 = 篡改/损坏 */
            }
            /* b) 重放验链 + 末帧与锚点一致 */
            st = wd_chain_replay(media, base, a.write_ptr, &broken);
            if (st != WD_OK) {
                return st;
            }
            memset(zero, 0, WD_HASH_LEN);
            if (a.write_ptr == base) {
                /* 空区：锚点必须自认空链（head = genesis 全零）。
                 * seq 可为任意单调值——reclaim 只重置哈希起点、不重排
                 * 序号（见 reclaim 注释），故不得再要求 seq==0。 */
                if (memcmp(a.head_hash, zero, WD_HASH_LEN) != 0) {
                    return WD_ERR_ANCHOR_MISMATCH;
                }
            } else {
                if (a.seq != last_seq ||
                    memcmp(a.head_hash, last_hash, WD_HASH_LEN) != 0) {
                    return WD_ERR_ANCHOR_MISMATCH;
                }
            }
            reg->write_ptr = a.write_ptr;
            reg->chain.seq = a.seq;
            memcpy(reg->chain.head, a.head_hash, WD_HASH_LEN);
            reg->anchor_ok = 1;
            return WD_OK;
        }
        /* 锚点双槽皆坏：降级扫描（锚点保护缺席，见头文件边界说明） */
    }
    st = recover_by_scan(reg);
    if (st == WD_OK && anchor_media != NULL && reg->write_ptr == reg->base) {
        /* 首启引导：FRAM 未编程（双槽皆 0xFF）+ 空区 → 清白之身，允许首写。
         * 与"锚点被擦 + 已有帧"的区别：后者有帧即进入降级（reg->anchor_ok=0），
         * 因为无提交点无法排除"擦锚点+坏中段"的静默截链。 */
        reg->anchor_ok = 1;
    }
    return st;
}

wd_status_t wd_dwregion_append(wd_dwregion_t *reg, uint32_t ts,
                               const void *payload, size_t len)
{
    wd_frame_hdr_t hdr;
    uint32_t need;
    wd_status_t st;

    if (reg == NULL || reg->media == NULL) {
        return WD_ERR_INVALID_ARG;
    }
    if (payload == NULL && len > 0) {
        return WD_ERR_INVALID_ARG;
    }
    if (len > WD_DWREGION_MAX_PAYLOAD) {
        return WD_ERR_INVALID_ARG; /* 永世放不下的长度，不是空间问题 */
    }
    need = HDR_SIZE + (uint32_t)len;
    if (need > reg->limit - (reg->write_ptr - reg->base)) {
        return WD_ERR_NO_SPACE;
    }

    memset(&hdr, 0, sizeof(hdr));
    hdr.magic = WD_FRAME_MAGIC;
    hdr.seq = reg->chain.seq + 1u;
    hdr.len = (uint32_t)len;
    hdr.ts = ts;
    memcpy(hdr.prev_hash, reg->chain.head, WD_HASH_LEN);
    {
        /* self_hash = H(prev || payload)，与 wd_chain_append 同构造 */
        wd_sha256_ctx ctx;
        wd_sha256_init(&ctx);
        wd_sha256_update(&ctx, reg->chain.head, WD_HASH_LEN);
        wd_sha256_update(&ctx, payload, len);
        wd_sha256_final(&ctx, hdr.self_hash);
    }
    hdr.crc32 = wd_crc32(payload, len);

    st = reg->media->write(reg->media->ctx, reg->write_ptr, &hdr,
                           (size_t)HDR_SIZE);
    if (st == WD_OK && len > 0) {
        st = reg->media->write(reg->media->ctx, reg->write_ptr + HDR_SIZE,
                               payload, (size_t)len);
    }
    if (st != WD_OK) {
        /* 写失败：内存态不推进。介质上的残帧留在旧提交点之后，
         * 恢复时按未提交污染丢弃/覆写。 */
        return WD_ERR_IO;
    }

    memcpy(reg->chain.head, hdr.self_hash, WD_HASH_LEN);
    reg->chain.seq = hdr.seq;
    reg->write_ptr += need;
    return WD_OK;
}

wd_status_t wd_dwregion_sync(wd_dwregion_t *reg)
{
    wd_status_t st;

    if (reg == NULL || reg->media == NULL) {
        return WD_ERR_INVALID_ARG;
    }
    /* ① 帧先持久 */
    st = reg->media->sync(reg->media->ctx);
    if (st != WD_OK) {
        return WD_ERR_IO; /* 锚点不更新——旧提交点仍是权威 */
    }
    /* ② 锚点提交（commit point） */
    if (reg->anchor_media != NULL) {
        st = wd_anchor_update(reg->anchor_media, reg->write_ptr,
                              reg->chain.seq, reg->chain.head);
        if (st != WD_OK) {
            return WD_ERR_IO; /* 介质领先锚点：下次 sync 重试，恢复丢弃未提交 */
        }
    }
    return WD_OK;
}

wd_status_t wd_dwregion_read_from(wd_dwregion_t *reg, uint32_t from_seq,
                                  wd_record_cb cb, void *user)
{
    uint32_t off;
    uint32_t broken = 0;
    wd_status_t st;

    if (reg == NULL || reg->media == NULL || cb == NULL) {
        return WD_ERR_INVALID_ARG;
    }
    /* 先全量验链：可疑数据一概不吐 */
    st = wd_chain_replay(reg->media, reg->base, reg->write_ptr, &broken);
    if (st != WD_OK) {
        return st;
    }
    /* 连续性强校验：提交区内有洞 = 静默截断取证，必须报错而非少吐 */
    {
        uint32_t frontier = reg->base;
        uint32_t last_seq = 0;
        uint8_t last_hash[WD_HASH_LEN];
        st = scan_frames(reg->media, reg->base, reg->write_ptr, &frontier,
                         &last_seq, last_hash);
        if (st != WD_OK) {
            return st;
        }
        if (frontier != reg->write_ptr) {
            return WD_ERR_CHAIN_BROKEN;
        }
    }

    off = reg->base;
    while (off < reg->write_ptr) {
        wd_frame_hdr_t hdr;
        uint8_t payload[WD_DWREGION_MAX_PAYLOAD];

        st = reg->media->read(reg->media->ctx, off, &hdr, (size_t)HDR_SIZE);
        if (st != WD_OK) {
            return WD_ERR_IO;
        }
        if (hdr.seq >= from_seq) {
            if (hdr.len > 0) {
                st = reg->media->read(reg->media->ctx, off + HDR_SIZE,
                                      payload, (size_t)hdr.len);
                if (st != WD_OK) {
                    return WD_ERR_IO;
                }
            }
            cb(hdr.seq, hdr.ts, (hdr.len > 0) ? payload : NULL, hdr.len,
               hdr.self_hash, user);
        }
        off += HDR_SIZE + hdr.len;
    }
    return WD_OK;
}

wd_status_t wd_dwregion_reclaim(wd_dwregion_t *reg, uint32_t upto_seq)
{
    uint32_t off;
    uint32_t end;
    uint8_t zero[WD_HASH_LEN];
    wd_status_t st;

    if (reg == NULL || reg->media == NULL) {
        return WD_ERR_INVALID_ARG;
    }
    if (upto_seq < reg->chain.seq) {
        /* 部分回收会连 genesis 一起擦掉，使验链失去基准——原型不支持 */
        return WD_ERR_INVALID_ARG;
    }
    if (reg->base % reg->media->erase_block != 0 ||
        reg->limit % reg->media->erase_block != 0) {
        return WD_ERR_INVALID_ARG; /* NAND 擦除必须块对齐，配置错误 */
    }
    end = reg->base + reg->limit;
    for (off = reg->base; off < end; ) {
        uint32_t take = end - off;
        if (take > reg->media->erase_block) {
            take = reg->media->erase_block;
        }
        st = reg->media->erase(reg->media->ctx, off, (size_t)take);
        if (st != WD_OK) {
            return WD_ERR_IO; /* 半擦状态：锚点仍旧，调用方须整区重来或重初始化 */
        }
        off += take;
    }
    /* 区重置为全新 genesis：head 归零、write_ptr 回 base。
     * seq 维持不回退——序号是全局单调量（审计意义），reclaim 只重置
     * 哈希起点。⚠️ 锚点必须同步写（head=zero 即「空链」权威表示）：
     * 若锚点写 seq=0，旧槽残留的高 seq 会在 load 时胜出（单调规则），
     * 重启后读到旧锚点指向已擦区 → CHAIN_BROKEN 锁死（本规则由
     * test_s1_dwregion C9 掉电矩阵实测抓出）。 */
    memset(reg->chain.head, 0, WD_HASH_LEN);
    reg->write_ptr = reg->base;
    if (reg->anchor_media != NULL) {
        memset(zero, 0, WD_HASH_LEN);
        st = wd_anchor_update(reg->anchor_media, reg->base, reg->chain.seq,
                              zero);
        if (st != WD_OK) {
            return WD_ERR_IO;
        }
    }
    return WD_OK;
}
