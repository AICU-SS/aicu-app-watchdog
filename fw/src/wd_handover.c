/*
 * wd_handover.c - 移交数据包（N2）
 *
 * 状态: 已实现（单元测试见 fw/tests/test_s1_handover.c）
 * 计划: doc/🟠-decision/01-开发计划.md N2
 *
 * 实现要点：
 *   - 帧区不重新序列化：打包只搬运链上原样帧字节，封印才对得准原位；
 *   - 重放验链复用帧线格式偏移（wd_types.h）与 wd_crc32/aicu_seal_chain_hash，
 *     不 import wd_chain_replay——那是介质流式版，这里是内存版；
 *   - 封印双锚（first_prev_hash / last_hash）在 build 时从帧区推导
 *     写入，verify 时重新推导与包头声明值比对——头被改或帧被换都会
 *     现形，双锚缺一不可（只验末端 = 允许抽中段；只验首端 = 允许截尾）。
 */

#include "wd_handover.h"

#include "wd_crc32.h"
#include "aicu_seal.h"   /* 主仓 impl/seal 抄本：aicu_seal_chain_hash（唯一链式内核入口） */
#include "wd_types.h"

#include <string.h>

/* ---- 轨迹段线格式偏移 ---- */
#define OFF_TRAJ_COUNT 0u

_Static_assert(WD_TRAJ_POINT_SIZE == 8u, "traj point size drifted");
_Static_assert(WD_TRAJ_HEAD_SIZE == 4u, "traj head size drifted");

/* ---- 包头线格式偏移 ---- */
#define OFF_H_MAGIC   0u
#define OFF_H_VERSION 4u
#define OFF_H_SEQFROM 8u
#define OFF_H_SEQTO   12u
#define OFF_H_COUNT   16u
#define OFF_H_CTS     20u
#define OFF_H_FLEN    24u
#define OFF_H_FPREV   28u
#define OFF_H_LAST    60u
#define OFF_H_CRC     92u

_Static_assert(WD_HANDOVER_HEAD_SIZE == 96u, "handover head size drifted");
_Static_assert(OFF_H_CRC + 4u == WD_HANDOVER_HEAD_SIZE, "crc must end at head");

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

static void put_u16(uint8_t *b, uint16_t v)
{
    b[0] = (uint8_t)(v & 0xFFu);
    b[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static uint16_t get_u16(const uint8_t *b)
{
    return (uint16_t)((uint16_t)b[0] | ((uint16_t)b[1] << 8));
}

/* =========================================================================
 * 轨迹段
 * ====================================================================== */
wd_status_t wd_traj_build(const wd_traj_point_t *pts, size_t count,
                          uint8_t *out, size_t out_size, size_t *out_len)
{
    size_t need;
    size_t i;

    if (pts == NULL || out == NULL) {
        return WD_ERR_INVALID_ARG;
    }
    if (count == 0u) {
        return WD_ERR_INVALID_ARG; /* 空段入链浪费链位（写侧严） */
    }
    if (count > WD_TRAJ_MAX_POINTS) {
        return WD_ERR_INVALID_ARG; /* 段超限：永世放不进记录 */
    }
    need = WD_TRAJ_HEAD_SIZE + count * WD_TRAJ_POINT_SIZE;
    if (out_size < need) {
        return WD_ERR_NO_SPACE;
    }

    memset(out, 0, need);
    put_u32(out + OFF_TRAJ_COUNT, (uint32_t)count);
    for (i = 0; i < count; i++) {
        uint8_t *p = out + WD_TRAJ_HEAD_SIZE + i * WD_TRAJ_POINT_SIZE;

        put_u32(p + 0u, pts[i].ts);
        put_u16(p + 4u, (uint16_t)pts[i].hr);
        put_u16(p + 6u, pts[i].rr_ms);
    }
    if (out_len != NULL) {
        *out_len = need;
    }
    return WD_OK;
}

wd_status_t wd_traj_parse(const uint8_t *buf, size_t buf_len,
                          wd_traj_point_t *pts, size_t *count)
{
    uint32_t n;
    size_t cap;
    size_t i;

    if (buf == NULL || count == NULL) {
        return WD_ERR_INVALID_ARG;
    }
    if (buf_len < WD_TRAJ_HEAD_SIZE) {
        return WD_ERR_INVALID_ARG; /* 连计数都没有 */
    }
    n = get_u32(buf + OFF_TRAJ_COUNT);
    if (n > WD_TRAJ_MAX_POINTS) {
        return WD_ERR_INVALID_ARG; /* 恶意大计数：不猜 */
    }
    if (buf_len != WD_TRAJ_HEAD_SIZE + (size_t)n * WD_TRAJ_POINT_SIZE) {
        return WD_ERR_INVALID_ARG; /* 定长段，长度必须严丝合缝 */
    }
    cap = *count; /* 入参 = 容量 */
    if (n > cap) {
        return WD_ERR_NO_SPACE; /* 调用方数组不够大 */
    }
    for (i = 0; i < (size_t)n; i++) {
        const uint8_t *p = buf + WD_TRAJ_HEAD_SIZE + i * WD_TRAJ_POINT_SIZE;

        pts[i].ts = get_u32(p + 0u);
        pts[i].hr = (int16_t)get_u16(p + 4u);
        pts[i].rr_ms = get_u16(p + 6u);
    }
    *count = (size_t)n;
    return WD_OK;
}

/* =========================================================================
 * 帧区重放（内存版）
 * =================================================================----- */
/* 逐帧校验 + 重放验链。输入 frames[0, frames_len) 必须是连续整帧原样
 * 字节。输出：frame_count、first_prev（首帧帧内 prev_hash）、
 * last_hash（重放末帧 self_hash）、last_seq（末帧 seq）。
 * expect_seq_from：首帧期望 seq（0 = 不校验 seq 连续性）；seq 断号返回
 * CHAIN_BROKEN 而非 INVALID_ARG——帧区内容层不一致是完整性事件：
 * verify 语境 = 头被改/帧被抽，build 语境 = 喂进了断链，两语境同口径。
 * 帧尾 CRC 一并校验——帧区可能经传输损坏，与哈希链互补（CRC 抓随机
 * 损坏，哈希抓定向篡改）。 */
static wd_status_t replay_frames(const uint8_t *frames, size_t frames_len,
                                 uint32_t expect_seq_from,
                                 uint32_t *frame_count,
                                 uint8_t first_prev[WD_HASH_LEN],
                                 uint8_t last_hash[WD_HASH_LEN],
                                 uint32_t *last_seq)
{
    uint8_t prev[WD_HASH_LEN];
    uint32_t n = 0;
    uint32_t last = 0;
    size_t off = 0;

    if (frames == NULL || frames_len < WD_FRAME_HEAD_SIZE) {
        return WD_ERR_INVALID_ARG; /* 至少一帧 */
    }
    memset(prev, 0, WD_HASH_LEN);

    while (off < frames_len) {
        const uint8_t *fh = frames + off;
        uint32_t magic = get_u32(fh + WD_FRAME_OFF_MAGIC);
        uint32_t seq = get_u32(fh + WD_FRAME_OFF_SEQ);
        uint32_t len = get_u32(fh + WD_FRAME_OFF_LEN);
        uint32_t crc = get_u32(fh + WD_FRAME_OFF_CRC);
        uint8_t got[WD_HASH_LEN];

        if (frames_len - off < WD_FRAME_HEAD_SIZE) {
            return WD_ERR_INVALID_ARG; /* 帧头被截断 */
        }
        if (magic != WD_FRAME_MAGIC) {
            return WD_ERR_INVALID_ARG; /* 帧区里混入非帧字节 */
        }
        if (len > frames_len - off - WD_FRAME_HEAD_SIZE) {
            return WD_ERR_INVALID_ARG; /* 帧体被截断 */
        }
        if (crc != wd_crc32(fh + WD_FRAME_HEAD_SIZE, len)) {
            return WD_ERR_CHAIN_BROKEN; /* 帧尾 CRC 失配 = 传输损坏 */
        }
        if (expect_seq_from != 0u) {
            if (n == 0u) {
                if (seq != expect_seq_from) {
                    return WD_ERR_CHAIN_BROKEN; /* 首帧 seq 与声明不符 */
                }
            } else if (seq != last + 1u) {
                return WD_ERR_CHAIN_BROKEN; /* seq 断号 = 抽条 */
            }
        }
        /* 校验一：帧内 prev_hash 链接到链上携带值（首帧为截取点基准） */
        if (memcmp(fh + WD_FRAME_OFF_PREV, prev, WD_HASH_LEN) != 0) {
            return WD_ERR_CHAIN_BROKEN;
        }
        /* 校验二：重算 self_hash 与帧内封印比对
         * 治理轮起统一走主仓链式内核 aicu_seal_chain_hash（原 wd_sha256 已删）。
         * 包内 payload 已在内存连续（fh 指向整帧缓冲），故可用一次性接口。 */
        if (aicu_seal_chain_hash(prev, fh + WD_FRAME_HEAD_SIZE, len, got) != AICU_SEAL_OK) {
            return WD_ERR_INVALID_ARG;
        }
        if (memcmp(got, fh + WD_FRAME_OFF_SELF, WD_HASH_LEN) != 0) {
            return WD_ERR_CHAIN_BROKEN;
        }
        if (n == 0u) {
            memcpy(first_prev, fh + WD_FRAME_OFF_PREV, WD_HASH_LEN);
        }
        memcpy(prev, fh + WD_FRAME_OFF_SELF, WD_HASH_LEN);
        last = seq;
        n++;
        off += WD_FRAME_HEAD_SIZE + len;
    }

    if (frame_count != NULL) {
        *frame_count = n;
    }
    if (last_hash != NULL) {
        memcpy(last_hash, prev, WD_HASH_LEN);
    }
    if (last_seq != NULL) {
        *last_seq = last;
    }
    return WD_OK;
}

/* =========================================================================
 * 打包 / 验包
 * ====================================================================== */
wd_status_t wd_handover_build(uint32_t seq_from, uint32_t seq_to,
                              uint32_t created_ts,
                              const uint8_t *frames, size_t frames_len,
                              uint8_t *out, size_t out_size, size_t *out_len)
{
    uint8_t first_prev[WD_HASH_LEN];
    uint8_t last_hash[WD_HASH_LEN];
    uint32_t frame_count = 0;
    uint32_t last_seq = 0;
    wd_status_t st;

    if (out == NULL) {
        return WD_ERR_INVALID_ARG;
    }
    if (seq_from == 0u || seq_to < seq_from) {
        return WD_ERR_INVALID_ARG; /* seq 从 1 起；to < from 无意义 */
    }
    /* 超限先于容量判（同 wd_record 口径：「永世放不下」不是空间问题）；
     * 减法写法防 size_t 回绕。 */
    if (frames_len > WD_HANDOVER_MAX_PACKET - WD_HANDOVER_HEAD_SIZE) {
        return WD_ERR_INVALID_ARG;
    }
    if (out_size < WD_HANDOVER_HEAD_SIZE + frames_len) {
        return WD_ERR_NO_SPACE;
    }

    /* 重放帧区：seq 连续 + 哈希链 + 帧 CRC，封印从帧区推导 */
    st = replay_frames(frames, frames_len, seq_from, &frame_count,
                       first_prev, last_hash, &last_seq);
    if (st != WD_OK) {
        return st;
    }
    if (last_seq != seq_to) {
        return WD_ERR_INVALID_ARG; /* 末帧 seq 与声明不符 */
    }

    memset(out, 0, WD_HANDOVER_HEAD_SIZE);
    put_u32(out + OFF_H_MAGIC, WD_HANDOVER_MAGIC);
    put_u32(out + OFF_H_VERSION, WD_HANDOVER_VERSION);
    put_u32(out + OFF_H_SEQFROM, seq_from);
    put_u32(out + OFF_H_SEQTO, seq_to);
    put_u32(out + OFF_H_COUNT, frame_count);
    put_u32(out + OFF_H_CTS, created_ts);
    put_u32(out + OFF_H_FLEN, (uint32_t)frames_len);
    memcpy(out + OFF_H_FPREV, first_prev, WD_HASH_LEN);
    memcpy(out + OFF_H_LAST, last_hash, WD_HASH_LEN);
    put_u32(out + OFF_H_CRC, wd_crc32(out, OFF_H_CRC));
    if (frames_len > 0) {
        memcpy(out + WD_HANDOVER_HEAD_SIZE, frames, frames_len);
    }
    if (out_len != NULL) {
        *out_len = WD_HANDOVER_HEAD_SIZE + frames_len;
    }
    return WD_OK;
}

wd_status_t wd_handover_verify(const uint8_t *pkg, size_t pkg_len,
                               wd_handover_info_t *info,
                               const uint8_t **frames, size_t *frames_len)
{
    uint8_t first_prev[WD_HASH_LEN];
    uint8_t last_hash[WD_HASH_LEN];
    uint32_t seq_from;
    uint32_t seq_to;
    uint32_t frame_count = 0;
    uint32_t last_seq = 0;
    uint32_t flen;
    wd_status_t st;

    if (pkg == NULL) {
        return WD_ERR_INVALID_ARG;
    }
    if (pkg_len < WD_HANDOVER_HEAD_SIZE) {
        return WD_ERR_INVALID_ARG; /* 半只包 */
    }
    if (get_u32(pkg + OFF_H_MAGIC) != WD_HANDOVER_MAGIC) {
        return WD_ERR_INVALID_ARG; /* 不是移交包（放错容器） */
    }
    if (get_u32(pkg + OFF_H_VERSION) != WD_HANDOVER_VERSION) {
        /* 版本不符拒载，不猜旧布局（与锚点/记录同纪律） */
        return WD_ERR_VERSION_MISMATCH;
    }
    if (get_u32(pkg + OFF_H_CRC) != wd_crc32(pkg, OFF_H_CRC)) {
        return WD_ERR_CHAIN_BROKEN; /* 头被改/搬坏 */
    }
    flen = get_u32(pkg + OFF_H_FLEN);
    if (pkg_len != WD_HANDOVER_HEAD_SIZE + (size_t)flen) {
        return WD_ERR_INVALID_ARG; /* 头声称的帧区长度与实际不符 */
    }

    seq_from = get_u32(pkg + OFF_H_SEQFROM);
    seq_to = get_u32(pkg + OFF_H_SEQTO);
    if (seq_from == 0u || seq_to < seq_from) {
        /* seq 从 1 起（链纪律）；区间颠倒/为空 = 头自相矛盾。
         * seq_from==0 必须拒——否则 replay 的 seq 连续性检查被跳过，
         * 双校验缺一半。 */
        return WD_ERR_INVALID_ARG;
    }
    /* 重放帧区（封印与 build 同口径推导） */
    st = replay_frames(pkg + WD_HANDOVER_HEAD_SIZE, flen, seq_from,
                       &frame_count, first_prev, last_hash, &last_seq);
    if (st != WD_OK) {
        return st;
    }
    if (last_seq != seq_to) {
        return WD_ERR_INVALID_ARG; /* 末端不对齐 = 截尾 */
    }
    /* 封印双锚比对：包头声明值 vs 帧区推导值——头被改或帧被换都现形 */
    if (memcmp(first_prev, pkg + OFF_H_FPREV, WD_HASH_LEN) != 0 ||
        memcmp(last_hash, pkg + OFF_H_LAST, WD_HASH_LEN) != 0) {
        return WD_ERR_CHAIN_BROKEN;
    }
    if (frame_count != get_u32(pkg + OFF_H_COUNT)) {
        return WD_ERR_INVALID_ARG; /* 头内计数与实际不符 */
    }

    if (info != NULL) {
        info->seq_from = seq_from;
        info->seq_to = seq_to;
        info->frame_count = frame_count;
        info->created_ts = get_u32(pkg + OFF_H_CTS);
        memcpy(info->first_prev_hash, first_prev, WD_HASH_LEN);
        memcpy(info->last_hash, last_hash, WD_HASH_LEN);
    }
    if (frames != NULL) {
        *frames = (flen > 0) ? pkg + WD_HANDOVER_HEAD_SIZE : NULL;
    }
    if (frames_len != NULL) {
        *frames_len = flen;
    }
    return WD_OK;
}
