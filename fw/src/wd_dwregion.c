/*
 * wd_dwregion.c - 直写持久化区（S1-2）
 *
 * 状态: 已实现（x86 测试见 html/x86-emu/test_s1_dwregion.c）
 * 计划: doc/🟠-decision/01-开发计划.md S1-2（N2 派生：帧线格式显式化
 *       与 read_raw_from 整帧导出）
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
 *
 * 帧序列化纪律（N2 加固）：读写一律经显式 put/get（偏移权威在
 * wd_types.h），**不把 wd_frame_hdr_t 结构体内存映像直接落介质**——
 * 移交数据包要能脱离本设备验帧，链格式不能挂在编译器 ABI/填充上。
 */

#include "wd_dwregion.h"

#include "wd_crc32.h"
#include "aicu_seal.h"   /* 主仓 impl/seal 抄本：aicu_seal_chain_hash（唯一链式内核入口） */
#include "wd_types.h"

#include <string.h>

/* 结构体尺寸哨兵：内存态被改大/改序而线格式未同步演进时先红——
 * 「结构体变了」必须是一次显式的格式决策，不许悄悄漂移。 */
_Static_assert(sizeof(wd_frame_hdr_t) == WD_FRAME_HEAD_SIZE,
               "frame hdr struct drifted from wire format");

/* 帧线格式小端存取（偏移权威见 wd_types.h） */
static void fr_put_u32(uint8_t *b, uint32_t v)
{
    b[0] = (uint8_t)(v & 0xFFu);
    b[1] = (uint8_t)((v >> 8) & 0xFFu);
    b[2] = (uint8_t)((v >> 16) & 0xFFu);
    b[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static uint32_t fr_get_u32(const uint8_t *b)
{
    return (uint32_t)b[0] | ((uint32_t)b[1] << 8) |
           ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
}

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
    uint8_t fh[WD_FRAME_HEAD_SIZE];

    memset(hash, 0, WD_HASH_LEN);
    while (end - off >= WD_FRAME_HEAD_SIZE) {
        uint32_t len;
        wd_status_t st = media->read(media->ctx, off, fh, WD_FRAME_HEAD_SIZE);
        if (st != WD_OK) {
            return WD_ERR_IO;
        }
        if (fr_get_u32(fh + WD_FRAME_OFF_MAGIC) != WD_FRAME_MAGIC) {
            break; /* 未初始化/已擦除区 = 写前沿 */
        }
        len = fr_get_u32(fh + WD_FRAME_OFF_LEN);
        if (len > end - off - WD_FRAME_HEAD_SIZE) {
            break; /* 半帧：断电写一半，属污染 */
        }
        off += WD_FRAME_HEAD_SIZE + len;
        seq = fr_get_u32(fh + WD_FRAME_OFF_SEQ);
        memcpy(hash, fh + WD_FRAME_OFF_SELF, WD_HASH_LEN);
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

/* 读路径前置校验：全量验链 + 提交区连续性强校验。
 * 洞 = 静默截断取证/年检视图，必须报错而非少吐（read_from 的洞用例
 * 与 vbus 活总线 D4 攻击测试都压在这上面）。 */
static wd_status_t verify_region(wd_dwregion_t *reg, uint32_t *broken)
{
    uint32_t frontier = reg->base;
    uint32_t last_seq = 0;
    uint8_t last_hash[WD_HASH_LEN];
    wd_status_t st;

    st = wd_chain_replay(reg->media, reg->base, reg->write_ptr, broken);
    if (st != WD_OK) {
        return st;
    }
    st = scan_frames(reg->media, reg->base, reg->write_ptr, &frontier,
                     &last_seq, last_hash);
    if (st != WD_OK) {
        return st;
    }
    if (frontier != reg->write_ptr) {
        return WD_ERR_CHAIN_BROKEN;
    }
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
    if (limit < WD_FRAME_HEAD_SIZE + 1u || base > media->capacity ||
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
    uint8_t fh[WD_FRAME_HEAD_SIZE];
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
    need = WD_FRAME_HEAD_SIZE + (uint32_t)len;
    if (need > reg->limit - (reg->write_ptr - reg->base)) {
        return WD_ERR_NO_SPACE;
    }

    /* 显式序列化帧头（勿直接落结构体内存映像，见文件头纪律） */
    memset(fh, 0, sizeof(fh));
    fr_put_u32(fh + WD_FRAME_OFF_MAGIC, WD_FRAME_MAGIC);
    fr_put_u32(fh + WD_FRAME_OFF_SEQ, reg->chain.seq + 1u);
    fr_put_u32(fh + WD_FRAME_OFF_LEN, (uint32_t)len);
    fr_put_u32(fh + WD_FRAME_OFF_TS, ts);
    memcpy(fh + WD_FRAME_OFF_PREV, reg->chain.head, WD_HASH_LEN);
    {
        /* self_hash = H(prev || payload)，与 wd_chain_append 同构造；
         * 治理轮起统一走主仓链式内核 aicu_seal_chain_hash（原 wd_sha256 已删） */
        if (aicu_seal_chain_hash(reg->chain.head, payload, len,
                                 fh + WD_FRAME_OFF_SELF) != AICU_SEAL_OK) {
            return WD_ERR_INVALID_ARG;
        }
    }
    fr_put_u32(fh + WD_FRAME_OFF_CRC, wd_crc32(payload, len));

    st = reg->media->write(reg->media->ctx, reg->write_ptr, fh,
                           WD_FRAME_HEAD_SIZE);
    if (st == WD_OK && len > 0) {
        st = reg->media->write(reg->media->ctx,
                               reg->write_ptr + WD_FRAME_HEAD_SIZE,
                               payload, (size_t)len);
    }
    if (st != WD_OK) {
        /* 写失败：内存态不推进。介质上的残帧留在旧提交点之后，
         * 恢复时按未提交污染丢弃/覆写。 */
        return WD_ERR_IO;
    }

    memcpy(reg->chain.head, fh + WD_FRAME_OFF_SELF, WD_HASH_LEN);
    reg->chain.seq = reg->chain.seq + 1u;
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
    /* 先全量验链 + 连续性强校验：可疑数据一概不吐 */
    st = verify_region(reg, &broken);
    if (st != WD_OK) {
        return st;
    }

    off = reg->base;
    while (off < reg->write_ptr) {
        uint8_t fh[WD_FRAME_HEAD_SIZE];
        uint8_t payload[WD_DWREGION_MAX_PAYLOAD];
        uint32_t seq;
        uint32_t ts;
        uint32_t len;

        st = reg->media->read(reg->media->ctx, off, fh, WD_FRAME_HEAD_SIZE);
        if (st != WD_OK) {
            return WD_ERR_IO;
        }
        seq = fr_get_u32(fh + WD_FRAME_OFF_SEQ);
        ts = fr_get_u32(fh + WD_FRAME_OFF_TS);
        len = fr_get_u32(fh + WD_FRAME_OFF_LEN);
        if (seq >= from_seq) {
            if (len > 0) {
                st = reg->media->read(reg->media->ctx,
                                      off + WD_FRAME_HEAD_SIZE, payload,
                                      (size_t)len);
                if (st != WD_OK) {
                    return WD_ERR_IO;
                }
            }
            cb(seq, ts, (len > 0) ? payload : NULL, len,
               fh + WD_FRAME_OFF_SELF, user);
        }
        off += WD_FRAME_HEAD_SIZE + len;
    }
    return WD_OK;
}

wd_status_t wd_dwregion_read_raw_from(wd_dwregion_t *reg, uint32_t from_seq,
                                      wd_frame_raw_cb cb, void *user)
{
    uint32_t off;
    uint32_t broken = 0;
    wd_status_t st;

    if (reg == NULL || reg->media == NULL || cb == NULL) {
        return WD_ERR_INVALID_ARG;
    }
    /* 与 read_from 同纪律：先全量验链 + 连续性强校验 */
    st = verify_region(reg, &broken);
    if (st != WD_OK) {
        return st;
    }

    off = reg->base;
    while (off < reg->write_ptr) {
        /* 整帧原样字节（帧头 + payload + CRC 尾）。栈缓冲按最大帧
         * 尺寸分配；帧区字节不重新序列化——包里看到的与链上写的
         * 逐字节一致，封印哈希才对得准链上原位。 */
        uint8_t frame[WD_FRAME_HEAD_SIZE + WD_DWREGION_MAX_PAYLOAD];
        uint32_t seq;
        uint32_t ts;
        uint32_t len;
        uint32_t total;

        st = reg->media->read(reg->media->ctx, off, frame,
                              WD_FRAME_HEAD_SIZE);
        if (st != WD_OK) {
            return WD_ERR_IO;
        }
        seq = fr_get_u32(frame + WD_FRAME_OFF_SEQ);
        ts = fr_get_u32(frame + WD_FRAME_OFF_TS);
        len = fr_get_u32(frame + WD_FRAME_OFF_LEN);
        total = WD_FRAME_HEAD_SIZE + len;
        if (len > 0) {
            st = reg->media->read(reg->media->ctx,
                                  off + WD_FRAME_HEAD_SIZE,
                                  frame + WD_FRAME_HEAD_SIZE, (size_t)len);
            if (st != WD_OK) {
                return WD_ERR_IO;
            }
        }
        if (seq >= from_seq) {
            cb(seq, ts, frame, total, user);
        }
        off += total;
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
     * 若锚点写 seq=0，旧槽残留高 seq 会在 load 时胜出（单调规则），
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
