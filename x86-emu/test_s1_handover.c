/*
 * test_s1_handover.c - N2 移交数据包测试套件（x86）
 *
 * 覆盖：
 *   T1 轨迹段（TELEMETRY 负载）round-trip + 拒载（空段/超限/截断/
 *      容量不足/rr=0/异常码 hr）
 *   T2 包 build/verify 快乐路径 + build 拒载（seq 区间/帧区混入/
 *      seq 断号/超限/空间不足）
 *   T3 验包拒载矩阵：头 CRC / magic / 版本 / frames_len 说谎 /
 *      帧区改字节 / 抽条（头同步伪造版——关门用例）/ 首 prev_hash /
 *      双封印 / seq_to 截尾 / seq_from=0 / 半只包
 *   T4 端到端：5 帧住链（ALARM+TELEMETRY×2+NOTIFY+ALARM）→ reboot →
 *      read_raw_from 收集 → build → verify → 包内帧区解析出六项
 *      数据项（心率轨迹+RR/判决核状态/通知日志）+ 脱离设备视角
 *   T5 尺寸预算：典型 5 帧包 << 16KB 上限（15 秒窄带推送）
 *
 * 构建与运行：
 *   gcc -std=c11 -Wall -Wextra -Wpedantic -I../firmware/inc \
 *       test_s1_handover.c ../firmware/src/wd_handover.c \
 *       ../firmware/src/wd_record.c ../firmware/src/wd_escalate.c \
 *       ../firmware/src/wd_crc32.c ../firmware/src/wd_dwregion.c \
 *       ../firmware/src/wd_anchor.c ../firmware/src/wd_chain.c \
 *       ../firmware/src/wd_sha256.c -o test_s1_handover && ./test_s1_handover
 *
 * 退出码：0 = 全部通过；1 = 有失败。
 */

#include <stdio.h>
#include <string.h>

#include "wd_anchor.h"
#include "wd_crc32.h"
#include "wd_dwregion.h"
#include "wd_escalate.h"
#include "wd_handover.h"
#include "wd_record.h"
#include "wd_sha256.h"
#include "wd_types.h"

#include "fake_media.h"

static int g_checks   = 0;
static int g_failures = 0;

#define CHECK(cond)                                                     \
    do {                                                                \
        g_checks++;                                                     \
        if (!(cond)) {                                                  \
            g_failures++;                                               \
            printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);    \
        }                                                              \
    } while (0)

/* 测试侧小端存取（包头/帧头字段操作用；偏移与实现的对应关系见各
 * 用例注释——黑箱测试不 include .c 私有宏，偏移写死即漂移哨兵）。 */
static uint32_t get_u32_test(const uint8_t *b)
{
    return (uint32_t)b[0] | ((uint32_t)b[1] << 8) |
           ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
}

static void put_u32_test(uint8_t *b, uint32_t v)
{
    b[0] = (uint8_t)(v & 0xFFu);
    b[1] = (uint8_t)((v >> 8) & 0xFFu);
    b[2] = (uint8_t)((v >> 16) & 0xFFu);
    b[3] = (uint8_t)((v >> 24) & 0xFFu);
}

/* =========================================================================
 * T1 轨迹段
 * ====================================================================== */
static void test_traj(void)
{
    static const wd_traj_point_t pts[3] = {
        { 1755000001u, 72, 833u },
        { 1755000002u, 73, 828u },
        { 1755000003u, -1, 0u },  /* hr=-1 异常码；rr=0 无 RR */
    };
    wd_traj_point_t out[4];
    uint8_t buf[WD_TRAJ_HEAD_SIZE + 3u * WD_TRAJ_POINT_SIZE];
    size_t len = 0;
    size_t n = 4;
    wd_status_t st;

    st = wd_traj_build(pts, 3u, buf, sizeof(buf), &len);
    CHECK(st == WD_OK);
    CHECK(len == WD_TRAJ_HEAD_SIZE + 3u * WD_TRAJ_POINT_SIZE);

    st = wd_traj_parse(buf, len, out, &n);
    CHECK(st == WD_OK);
    CHECK(n == 3u);
    CHECK(out[0].ts == 1755000001u && out[0].hr == 72 && out[0].rr_ms == 833u);
    CHECK(out[1].ts == 1755000002u && out[1].hr == 73 && out[1].rr_ms == 828u);
    CHECK(out[2].ts == 1755000003u && out[2].hr == -1 && out[2].rr_ms == 0u);

    /* 边界值：最大 ts / int16 极值 hr / 最大 rr */
    {
        static const wd_traj_point_t edge[1] = {
            { 0xFFFFFFFFu, -32768, 65535u },
        };
        CHECK(wd_traj_build(edge, 1u, buf, sizeof(buf), &len) == WD_OK);
        n = 4;
        CHECK(wd_traj_parse(buf, len, out, &n) == WD_OK);
        CHECK(out[0].ts == 0xFFFFFFFFu);
        CHECK(out[0].hr == -32768);
        CHECK(out[0].rr_ms == 65535u);
    }

    /* ---- 拒载 ---- */
    /* 空段（写侧严） */
    CHECK(wd_traj_build(pts, 0u, buf, sizeof(buf), &len) ==
          WD_ERR_INVALID_ARG);
    /* 超限（101 点） */
    {
        static wd_traj_point_t big[WD_TRAJ_MAX_POINTS + 1u];
        CHECK(wd_traj_build(big, WD_TRAJ_MAX_POINTS + 1u, buf, sizeof(buf),
                            &len) == WD_ERR_INVALID_ARG);
    }
    /* 恰好上限合法 */
    {
        static wd_traj_point_t big[WD_TRAJ_MAX_POINTS];
        static uint8_t bigbuf[WD_TRAJ_HEAD_SIZE +
                              WD_TRAJ_MAX_POINTS * WD_TRAJ_POINT_SIZE];
        CHECK(wd_traj_build(big, WD_TRAJ_MAX_POINTS, bigbuf, sizeof(bigbuf),
                            &len) == WD_OK);
        n = WD_TRAJ_MAX_POINTS;
        CHECK(wd_traj_parse(bigbuf, len, big, &n) == WD_OK);
        CHECK(n == WD_TRAJ_MAX_POINTS);
    }
    /* NULL 守卫 */
    CHECK(wd_traj_build(NULL, 1u, buf, sizeof(buf), &len) ==
          WD_ERR_INVALID_ARG);
    CHECK(wd_traj_build(pts, 1u, NULL, sizeof(buf), &len) ==
          WD_ERR_INVALID_ARG);
    /* parse：buf 短 / 长度不严丝合缝 / 容量不足（*count 不得被改） */
    CHECK(wd_traj_build(pts, 3u, buf, sizeof(buf), &len) == WD_OK);
    CHECK(wd_traj_parse(buf, WD_TRAJ_HEAD_SIZE - 1u, out, &n) ==
          WD_ERR_INVALID_ARG);
    CHECK(wd_traj_parse(buf, len - 1u, out, &n) == WD_ERR_INVALID_ARG);
    CHECK(wd_traj_parse(buf, len + 1u, out, &n) == WD_ERR_INVALID_ARG);
    CHECK(wd_traj_parse(NULL, len, out, &n) == WD_ERR_INVALID_ARG);
    CHECK(wd_traj_parse(buf, len, out, NULL) == WD_ERR_INVALID_ARG);
    n = 2u; /* 容量 2 < 实际 3 */
    CHECK(wd_traj_parse(buf, len, out, &n) == WD_ERR_NO_SPACE);
    CHECK(n == 2u); /* 失败不出参：*count 保持入参值 */
    /* 恶意大计数（count 字段被改）：长度不匹配先抓，但计数超限单独拒 */
    buf[0] = 0xFFu; buf[1] = 0xFFu; buf[2] = 0u; buf[3] = 0u;
    CHECK(wd_traj_parse(buf, len, out, &n) == WD_ERR_INVALID_ARG);
}

/* =========================================================================
 * 端到端公共：住链 + 收集帧
 * ====================================================================== */
typedef struct {
    fake_bulk_t bulk;
    fake_small_t fram;
    uint8_t bulk_mem[16384];
    uint8_t fram_mem[2u * WD_ANCHOR_SLOT_SIZE];
} ho_env_t;

static void ho_env_init(ho_env_t *e)
{
    memset(e->bulk_mem, 0xFF, sizeof(e->bulk_mem));
    memset(e->fram_mem, 0xFF, sizeof(e->fram_mem));
    fm_bulk_attach(&e->bulk, e->bulk_mem, (uint32_t)sizeof(e->bulk_mem),
                   512u, 1u);
    fm_small_attach(&e->fram, e->fram_mem, (uint32_t)sizeof(e->fram_mem));
}

static wd_status_t ho_env_open(ho_env_t *e, wd_dwregion_t *reg)
{
    return wd_dwregion_open(reg, &e->bulk.media, 0u,
                            (uint32_t)sizeof(e->bulk_mem), &e->fram.media);
}

/* 把一条记录（含负载）封印进链 */
static wd_status_t seal_record(wd_dwregion_t *reg, const wd_record_t *snap,
                               uint32_t type, uint8_t flags,
                               const void *payload, size_t plen)
{
    wd_record_t r = *snap;
    uint8_t buf[WD_RECORD_HEAD_SIZE + WD_RECORD_MAX_PAYLOAD];
    size_t len = 0;
    wd_status_t st;

    r.magic = WD_RECORD_MAGIC;
    r.version = WD_RECORD_VERSION;
    r.type = type;
    r.flags = flags;
    st = wd_record_build(&r, payload, plen, buf, sizeof(buf), &len);
    if (st != WD_OK) {
        return st;
    }
    st = wd_dwregion_append(reg, r.ts, buf, len);
    if (st != WD_OK) {
        return st;
    }
    return wd_dwregion_sync(reg);
}

/* 帧收集器：read_raw_from 的回调把整帧原样字节收集成连续帧区 */
typedef struct {
    uint8_t buf[WD_HANDOVER_MAX_PACKET];
    size_t len;
    uint32_t first_seq;
    uint32_t last_seq;
    int overflow;
} frame_sink_t;

static void sink_cb(uint32_t seq, uint32_t ts, const uint8_t *frame,
                    size_t frame_len, void *user)
{
    frame_sink_t *s = (frame_sink_t *)user;

    (void)ts;
    if (s->len == 0u) {
        s->first_seq = seq;
    }
    s->last_seq = seq;
    if (s->len + frame_len > sizeof(s->buf)) {
        s->overflow = 1;
        return;
    }
    memcpy(s->buf + s->len, frame, frame_len);
    s->len += frame_len;
}

static wd_status_t collect_frames(ho_env_t *e, uint32_t from_seq,
                                  frame_sink_t *sink)
{
    wd_dwregion_t reg;
    wd_status_t st;

    memset(sink, 0, sizeof(*sink));
    st = ho_env_open(e, &reg);
    if (st != WD_OK) {
        return st;
    }
    return wd_dwregion_read_raw_from(&reg, from_seq, sink_cb, sink);
}

/* =========================================================================
 * T2 包 build/verify（含 build 拒载）
 * ====================================================================== */
static void test_build_verify(void)
{
    ho_env_t e;
    wd_dwregion_t reg;
    wd_record_t snap;
    frame_sink_t sink;
    static uint8_t pkg[WD_HANDOVER_MAX_PACKET];
    size_t pkg_len = 0;
    wd_handover_info_t info;
    const uint8_t *frames = NULL;
    size_t frames_len = 0;
    wd_status_t st;

    ho_env_init(&e);
    CHECK(ho_env_open(&e, &reg) == WD_OK);

    /* 住 3 帧 */
    memset(&snap, 0, sizeof(snap));
    snap.clock_trust = (uint8_t)WD_CLOCK_SYNCED;
    snap.ts = 1755000001u;
    snap.hr = 72;
    snap.below_frames = 5u;
    snap.alarm_level = 1u;
    CHECK(seal_record(&reg, &snap, WD_REC_TYPE_ALARM, 0u, NULL, 0u) == WD_OK);
    snap.ts = 1755000002u;
    snap.hr = 73;
    CHECK(seal_record(&reg, &snap, WD_REC_TYPE_ALARM, 0u, "t", 1u) == WD_OK);
    snap.ts = 1755000003u;
    CHECK(seal_record(&reg, &snap, WD_REC_TYPE_ALARM, 0u, NULL, 0u) == WD_OK);

    /* reboot 后收集帧区（与四方推送同路径：从链上原样导出） */
    CHECK(collect_frames(&e, 0u, &sink) == WD_OK);
    CHECK(sink.overflow == 0);
    CHECK(sink.len > 0u);
    CHECK(sink.first_seq == 1u && sink.last_seq == 3u);

    /* build + verify 快乐路径 */
    st = wd_handover_build(sink.first_seq, sink.last_seq, 1755000099u,
                           sink.buf, sink.len, pkg, sizeof(pkg), &pkg_len);
    CHECK(st == WD_OK);
    CHECK(pkg_len == WD_HANDOVER_HEAD_SIZE + sink.len);

    memset(&info, 0, sizeof(info));
    st = wd_handover_verify(pkg, pkg_len, &info, &frames, &frames_len);
    CHECK(st == WD_OK);
    CHECK(info.seq_from == 1u);
    CHECK(info.seq_to == 3u);
    CHECK(info.frame_count == 3u);
    CHECK(info.created_ts == 1755000099u);
    CHECK(frames == pkg + WD_HANDOVER_HEAD_SIZE);
    CHECK(frames_len == sink.len);
    /* 帧区与链上逐字节一致（包里看到的 = 链上写的） */
    CHECK(memcmp(frames, sink.buf, frames_len) == 0);
    /* 封印双锚：首截点 = genesis 全零（链头起打）；末封印非零 */
    {
        uint8_t zero[WD_HASH_LEN];
        memset(zero, 0, sizeof(zero));
        CHECK(memcmp(info.first_prev_hash, zero, WD_HASH_LEN) == 0);
        CHECK(memcmp(info.last_hash, zero, WD_HASH_LEN) != 0);
    }
    /* info/frames 出参均可空 */
    CHECK(wd_handover_verify(pkg, pkg_len, NULL, NULL, NULL) == WD_OK);

    /* ---- build 拒载 ---- */
    st = wd_handover_build(0u, 3u, 0u, sink.buf, sink.len, pkg, sizeof(pkg),
                           &pkg_len);
    CHECK(st == WD_ERR_INVALID_ARG); /* seq_from=0 */
    st = wd_handover_build(3u, 1u, 0u, sink.buf, sink.len, pkg, sizeof(pkg),
                           &pkg_len);
    CHECK(st == WD_ERR_INVALID_ARG); /* to < from */
    st = wd_handover_build(2u, 3u, 0u, sink.buf, sink.len, pkg, sizeof(pkg),
                           &pkg_len);
    /* 首帧 seq 与声明不符：帧区内容层不一致归完整性类（CHAIN_BROKEN） */
    CHECK(st == WD_ERR_CHAIN_BROKEN);
    st = wd_handover_build(1u, 2u, 0u, sink.buf, sink.len, pkg, sizeof(pkg),
                           &pkg_len);
    CHECK(st == WD_ERR_INVALID_ARG); /* 末帧 seq 与声明不符 */
    st = wd_handover_build(1u, 3u, 0u, sink.buf, 10u, pkg, sizeof(pkg),
                           &pkg_len);
    CHECK(st == WD_ERR_INVALID_ARG); /* 帧区截断（不足一帧） */
    st = wd_handover_build(1u, 3u, 0u, NULL, sink.len, pkg, sizeof(pkg),
                           &pkg_len);
    CHECK(st == WD_ERR_INVALID_ARG); /* NULL 帧区 */
    st = wd_handover_build(1u, 3u, 0u, sink.buf, sink.len, NULL,
                           sizeof(pkg), &pkg_len);
    CHECK(st == WD_ERR_INVALID_ARG); /* NULL out */
    st = wd_handover_build(1u, 3u, 0u, sink.buf, sink.len, pkg,
                           WD_HANDOVER_HEAD_SIZE + sink.len - 1u, &pkg_len);
    CHECK(st == WD_ERR_NO_SPACE); /* 容量差 1B */
    /* 帧区混入非帧字节：抹掉第 2 帧的 magic。
     * 帧1 = 84 + 56（无负载 ALARM 记录），故帧2 起始 = 140。 */
    {
        size_t f2_off = WD_FRAME_HEAD_SIZE + WD_RECORD_HEAD_SIZE;
        sink.buf[f2_off + WD_FRAME_OFF_MAGIC] ^= 0xFFu;
        st = wd_handover_build(1u, 3u, 0u, sink.buf, sink.len, pkg,
                               sizeof(pkg), &pkg_len);
        CHECK(st == WD_ERR_INVALID_ARG); /* 帧区混入非帧字节 */
        sink.buf[f2_off + WD_FRAME_OFF_MAGIC] ^= 0xFFu;
    }
    /* 超限包：frames_len 超过 MAX-96 → INVALID_ARG（永世放不下） */
    st = wd_handover_build(1u, 1u, 0u, sink.buf,
                           WD_HANDOVER_MAX_PACKET - WD_HANDOVER_HEAD_SIZE + 1u,
                           pkg, sizeof(pkg), &pkg_len);
    CHECK(st == WD_ERR_INVALID_ARG);
}

/* =========================================================================
 * T3 验包拒载矩阵（含抽条关门用例）
 * ====================================================================== */
static void build_ref_pkg(ho_env_t *e, uint8_t *pkg, size_t *pkg_len)
{
    wd_dwregion_t reg;
    wd_record_t snap;
    frame_sink_t sink;

    ho_env_init(e);
    CHECK(ho_env_open(e, &reg) == WD_OK);
    memset(&snap, 0, sizeof(snap));
    snap.clock_trust = (uint8_t)WD_CLOCK_SYNCED;
    snap.ts = 1755000001u;
    snap.hr = 72;
    snap.below_frames = 5u;
    snap.alarm_level = 1u;
    CHECK(seal_record(&reg, &snap, WD_REC_TYPE_ALARM, 0u, NULL, 0u) == WD_OK);
    snap.ts = 1755000002u;
    CHECK(seal_record(&reg, &snap, WD_REC_TYPE_ALARM, 0u, "xy", 2u) == WD_OK);
    snap.ts = 1755000003u;
    CHECK(seal_record(&reg, &snap, WD_REC_TYPE_ALARM, 0u, NULL, 0u) == WD_OK);
    snap.ts = 1755000004u;
    CHECK(seal_record(&reg, &snap, WD_REC_TYPE_ALARM, 0u, "z", 1u) == WD_OK);
    CHECK(collect_frames(e, 0u, &sink) == WD_OK);
    CHECK(wd_handover_build(sink.first_seq, sink.last_seq, 1755000099u,
                            sink.buf, sink.len, pkg,
                            WD_HANDOVER_MAX_PACKET, pkg_len) == WD_OK);
}

static void test_verify_rejects(void)
{
    static uint8_t pkg[WD_HANDOVER_MAX_PACKET];
    static uint8_t pkg2[WD_HANDOVER_MAX_PACKET];
    ho_env_t e;
    size_t pkg_len = 0;
    wd_handover_info_t info;
    uint32_t flen = 0;

    build_ref_pkg(&e, pkg, &pkg_len);
    flen = get_u32_test(pkg + 24); /* 帧区字节数（包头 OFF_H_FLEN=24） */
    /* 参考包先自证可验 */
    CHECK(wd_handover_verify(pkg, pkg_len, &info, NULL, NULL) == WD_OK);
    CHECK(info.frame_count == 4u);

    /* 半只包 */
    CHECK(wd_handover_verify(pkg, WD_HANDOVER_HEAD_SIZE - 1u, NULL, NULL,
                             NULL) == WD_ERR_INVALID_ARG);
    CHECK(wd_handover_verify(NULL, pkg_len, NULL, NULL, NULL) ==
          WD_ERR_INVALID_ARG);

    /* magic 错（放错容器） */
    memcpy(pkg2, pkg, pkg_len);
    pkg2[0] ^= 0xFFu;
    CHECK(wd_handover_verify(pkg2, pkg_len, NULL, NULL, NULL) ==
          WD_ERR_INVALID_ARG);

    /* 版本不符（version 检查先于 CRC：只改 version 一字节，CRC 区外
     * 也会先被版本拒——不猜旧布局） */
    memcpy(pkg2, pkg, pkg_len);
    pkg2[4] = (uint8_t)(WD_HANDOVER_VERSION + 1u);
    CHECK(wd_handover_verify(pkg2, pkg_len, NULL, NULL, NULL) ==
          WD_ERR_VERSION_MISMATCH);

    /* 头 CRC 失配（改 created_ts，CRC 区内） */
    memcpy(pkg2, pkg, pkg_len);
    pkg2[20] ^= 0x01u;
    CHECK(wd_handover_verify(pkg2, pkg_len, NULL, NULL, NULL) ==
          WD_ERR_CHAIN_BROKEN);

    /* frames_len 说谎（头内改大 1，头 CRC 不同步 → 先被 CRC 抓；
     * 同步重算 CRC 后 → 长度不符拒载） */
    memcpy(pkg2, pkg, pkg_len);
    pkg2[24] = (uint8_t)(pkg2[24] + 1u);
    CHECK(wd_handover_verify(pkg2, pkg_len, NULL, NULL, NULL) ==
          WD_ERR_CHAIN_BROKEN);
    /* 同步版：改 frames_len 并重算头 CRC */
    memcpy(pkg2, pkg, pkg_len);
    {
        uint32_t flen = get_u32_test(pkg2 + 24);
        put_u32_test(pkg2 + 24, flen + 1u);
        put_u32_test(pkg2 + 92, wd_crc32(pkg2, 92));
    }
    CHECK(wd_handover_verify(pkg2, pkg_len, NULL, NULL, NULL) ==
          WD_ERR_INVALID_ARG);

    /* 帧区改一字节：抹帧1 payload（记录 magic）——帧尾 CRC 抓传输损坏 */
    memcpy(pkg2, pkg, pkg_len);
    pkg2[WD_HANDOVER_HEAD_SIZE + WD_FRAME_HEAD_SIZE] ^= 0x01u;
    CHECK(wd_handover_verify(pkg2, pkg_len, NULL, NULL, NULL) ==
          WD_ERR_CHAIN_BROKEN);

    /* 首帧 prev_hash 被改成链外值（非 genesis）→ 重放断 */
    memcpy(pkg2, pkg, pkg_len);
    pkg2[WD_HANDOVER_HEAD_SIZE + WD_FRAME_OFF_PREV] ^= 0xFFu;
    CHECK(wd_handover_verify(pkg2, pkg_len, NULL, NULL, NULL) ==
          WD_ERR_CHAIN_BROKEN);

    /* 封印 last_hash 被换（头 CRC 同步重算）→ 封印比对现形 */
    memcpy(pkg2, pkg, pkg_len);
    pkg2[60] ^= 0xFFu;
    put_u32_test(pkg2 + 92, wd_crc32(pkg2, 92));
    CHECK(wd_handover_verify(pkg2, pkg_len, NULL, NULL, NULL) ==
          WD_ERR_CHAIN_BROKEN);

    /* 封印 first_prev_hash 被换（同样同步 CRC） */
    memcpy(pkg2, pkg, pkg_len);
    pkg2[28] ^= 0xFFu;
    put_u32_test(pkg2 + 92, wd_crc32(pkg2, 92));
    CHECK(wd_handover_verify(pkg2, pkg_len, NULL, NULL, NULL) ==
          WD_ERR_CHAIN_BROKEN);

    /* 高级篡改「全同步差一步」：改末帧 payload → 同步重算 self_hash →
     * 同步封印 last_hash → 同步头 CRC，**只忘重算帧尾 CRC**——
     * 哈希链与封印都已自洽，唯一破绽是帧尾 CRC（它的独有失败面）。
     * 已知边界（记账，非缺陷）：若攻击者连帧 CRC 也同步（全同步重构），
     * 包内验证无法分辨——「包自洽」不等于「与链上位一致」，后者需
     * 锚点对拍/签名（S3/N6），超出 N2 范围。 */
    {
        /* 定位末帧：遍历帧区 */
        const uint8_t *f = pkg + WD_HANDOVER_HEAD_SIZE;
        size_t off = 0;
        size_t last_off = 0;
        while (off < flen) {
            last_off = off;
            off += WD_FRAME_HEAD_SIZE +
                   get_u32_test(f + off + WD_FRAME_OFF_LEN);
        }
        memcpy(pkg2, pkg, pkg_len);
        {
            size_t fh_off = WD_HANDOVER_HEAD_SIZE + last_off;
            size_t pl_off = fh_off + WD_FRAME_HEAD_SIZE;
            uint32_t len = get_u32_test(pkg2 + fh_off + WD_FRAME_OFF_LEN);
            wd_sha256_ctx ctx;
            uint8_t got[WD_HASH_LEN];

            CHECK(len > 0u); /* 参考包末帧有负载（"z" 1B） */
            pkg2[pl_off] ^= 0x01u; /* 改 payload 一字节 */
            /* 同步重算 self_hash = H(prev || payload) */
            wd_sha256_init(&ctx);
            wd_sha256_update(&ctx, pkg2 + fh_off + WD_FRAME_OFF_PREV,
                             WD_HASH_LEN);
            wd_sha256_update(&ctx, pkg2 + pl_off, len);
            wd_sha256_final(&ctx, got);
            memcpy(pkg2 + fh_off + WD_FRAME_OFF_SELF, got, WD_HASH_LEN);
            /* 同步封印 last_hash（OFF_H_LAST=60）与头 CRC（OFF_H_CRC=92） */
            memcpy(pkg2 + 60, got, WD_HASH_LEN);
            put_u32_test(pkg2 + 92, wd_crc32(pkg2, 92));
            /* 帧尾 CRC 不重算——它兜底 */
        }
        CHECK(wd_handover_verify(pkg2, pkg_len, NULL, NULL, NULL) ==
              WD_ERR_CHAIN_BROKEN);
    }

    /* seq_to 改大（截尾谎报，头 CRC 同步）→ 末端不对齐 */
    memcpy(pkg2, pkg, pkg_len);
    put_u32_test(pkg2 + 12, 5u);
    put_u32_test(pkg2 + 92, wd_crc32(pkg2, 92));
    CHECK(wd_handover_verify(pkg2, pkg_len, NULL, NULL, NULL) ==
          WD_ERR_INVALID_ARG);

    /* seq_from=0（头 CRC 同步）→ 拒载（不许跳过 seq 连续性检查） */
    memcpy(pkg2, pkg, pkg_len);
    put_u32_test(pkg2 + 8, 0u);
    put_u32_test(pkg2 + 92, wd_crc32(pkg2, 92));
    CHECK(wd_handover_verify(pkg2, pkg_len, NULL, NULL, NULL) ==
          WD_ERR_INVALID_ARG);

    /* ---- 抽条关门用例：抽掉中间一帧，且包头同步伪造 ---- */
    /* 攻击者拿走合法包，删掉第 2 帧（84+56+2B 帧），把 frame_count、
     * seq_to、frames_len 全部改好并重算头 CRC——「看起来完全合法」。
     * 唯一破绽：第 3 帧的 prev_hash 仍指向被抽帧的 self_hash。 */
    {
        /* 帧1 = 84 + 56（无负载记录）；帧2 = 84 + 58；帧3 = 84 + 56；
         * 帧4 = 84 + 57。先量出每帧长。 */
        const uint8_t *f = pkg + WD_HANDOVER_HEAD_SIZE;
        size_t off = 0;
        size_t f2_off = 0, f2_len = 0;
        uint32_t frame_count = get_u32_test(pkg + 16);
        size_t i;

        for (i = 0; i < frame_count; i++) {
            uint32_t l = get_u32_test(f + off + WD_FRAME_OFF_LEN);
            if (i == 1u) {
                f2_off = off;
                f2_len = WD_FRAME_HEAD_SIZE + l;
            }
            off += WD_FRAME_HEAD_SIZE + l;
        }
        CHECK(off == flen); /* 参考包自洽 */
        /* 拼装抽条包：头（改三字段 + 重算 CRC）+ 帧区去掉帧2 */
        memcpy(pkg2, pkg, pkg_len);
        put_u32_test(pkg2 + 16, frame_count - 1u);
        put_u32_test(pkg2 + 12, 4u); /* 末帧 seq 仍是 4 */
        put_u32_test(pkg2 + 24, flen - (uint32_t)f2_len);
        put_u32_test(pkg2 + 92, wd_crc32(pkg2, 92));
        memmove(pkg2 + WD_HANDOVER_HEAD_SIZE + f2_off,
                pkg2 + WD_HANDOVER_HEAD_SIZE + f2_off + f2_len,
                flen - f2_off - f2_len);
        CHECK(wd_handover_verify(pkg2,
                                 WD_HANDOVER_HEAD_SIZE + flen - f2_len,
                                 NULL, NULL, NULL) == WD_ERR_CHAIN_BROKEN);
    }
}

/* =========================================================================
 * T4 端到端：六项数据项 + 脱离设备视角
 * ====================================================================== */
static void test_end_to_end(void)
{
    ho_env_t e;
    wd_dwregion_t reg;
    wd_record_t snap;
    frame_sink_t sink;
    static uint8_t pkg[WD_HANDOVER_MAX_PACKET];
    static uint8_t detached[WD_HANDOVER_MAX_PACKET];
    size_t pkg_len = 0;
    wd_handover_info_t info;
    const uint8_t *frames = NULL;
    size_t frames_len = 0;
    uint8_t trajbuf[WD_TRAJ_HEAD_SIZE + 3u * WD_TRAJ_POINT_SIZE];
    size_t trajlen = 0;
    uint8_t notbuf[WD_ESC_NOTIFY_SIZE];
    size_t notlen = 0;
    wd_esc_notify_t notify;
    wd_esc_ack_t ack;
    int saw_alarm1 = 0, saw_traj = 0, saw_notify = 0, saw_ack = 0;
    int saw_alarm2 = 0;
    uint32_t ts_seen[8];
    int ts_n = 0;

    /* 轨迹段（心率 + RR） */
    {
        static const wd_traj_point_t pts[3] = {
            { 1755000001u, 72, 833u },
            { 1755000002u, 71, 845u },
            { 1755000003u, 70, 857u },
        };
        CHECK(wd_traj_build(pts, 3u, trajbuf, sizeof(trajbuf), &trajlen) ==
              WD_OK);
    }
    /* 通知负载（N1） */
    memset(&notify, 0, sizeof(notify));
    notify.notify_seq = 7u;
    notify.level = 1u;
    notify.channel_mask = WD_ESC_CHANNEL_APP | WD_ESC_CHANNEL_SMS;
    memset(notify.target_hash, 0xC3, WD_HASH_LEN);
    notify.sent_ts = 1755000005u;
    CHECK(wd_esc_notify_build(&notify, notbuf, sizeof(notbuf), &notlen) ==
          WD_OK);

    /* 住 5 帧：ALARM → TELEMETRY → TELEMETRY → NOTIFY(+应答) → ALARM */
    ho_env_init(&e);
    CHECK(ho_env_open(&e, &reg) == WD_OK);
    memset(&snap, 0, sizeof(snap));
    snap.clock_trust = (uint8_t)WD_CLOCK_SYNCED;
    snap.ts = 1755000001u;
    snap.hr = 72;
    snap.below_frames = 5u;
    snap.alarm_level = 1u;
    CHECK(seal_record(&reg, &snap, WD_REC_TYPE_ALARM, 0u, NULL, 0u) == WD_OK);
    snap.ts = 1755000002u;
    CHECK(seal_record(&reg, &snap, WD_REC_TYPE_TELEMETRY, 0u, trajbuf,
                      trajlen) == WD_OK);
    snap.ts = 1755000003u;
    CHECK(seal_record(&reg, &snap, WD_REC_TYPE_TELEMETRY, 0u, trajbuf,
                      trajlen) == WD_OK);
    snap.ts = 1755000004u;
    snap.alarm_level = 2u;
    snap.below_frames = 10u;
    CHECK(seal_record(&reg, &snap, WD_REC_TYPE_NOTIFY, 0u, notbuf,
                      notlen) == WD_OK);
    {
        uint8_t ackbuf[WD_ESC_ACK_SIZE];
        size_t acklen = 0;
        memset(&ack, 0, sizeof(ack));
        ack.notify_seq = 7u;
        ack.acked_ts = 1755000006u;
        memset(ack.ack_by_hash, 0x7E, WD_HASH_LEN);
        ack.method = WD_ESC_ACK_METHOD_APP;
        CHECK(wd_esc_ack_build(&ack, ackbuf, sizeof(ackbuf), &acklen) ==
              WD_OK);
        CHECK(seal_record(&reg, &snap, WD_REC_TYPE_NOTIFY,
                          WD_NOTIFY_FLAG_ACK, ackbuf, acklen) == WD_OK);
    }
    snap.ts = 1755000007u;
    CHECK(seal_record(&reg, &snap, WD_REC_TYPE_ALARM, 0u, NULL, 0u) == WD_OK);

    /* reboot → 收集 → 打包 → 验证（四方推送同路径） */
    CHECK(collect_frames(&e, 0u, &sink) == WD_OK);
    CHECK(sink.overflow == 0);
    CHECK(sink.first_seq == 1u && sink.last_seq == 6u);
    CHECK(wd_handover_build(sink.first_seq, sink.last_seq, 1755000099u,
                            sink.buf, sink.len, pkg, sizeof(pkg),
                            &pkg_len) == WD_OK);
    CHECK(wd_handover_verify(pkg, pkg_len, &info, &frames, &frames_len) ==
          WD_OK);
    CHECK(info.seq_from == 1u && info.seq_to == 6u);
    CHECK(info.frame_count == 6u);

    /* 脱离设备视角：包字节拷贝进独立缓冲区，只凭包自身验证
     * （不引用任何 dwregion/介质状态——这就是急救方收到的形态） */
    memcpy(detached, pkg, pkg_len);
    CHECK(wd_handover_verify(detached, pkg_len, NULL, &frames,
                             &frames_len) == WD_OK);
    CHECK(frames_len == sink.len);

    /* 从包内帧区逐帧解析，验证六项数据项齐整可读 */
    {
        size_t off = 0;
        while (off < frames_len) {
            const uint8_t *fh = frames + off;
            uint32_t len = get_u32_test(fh + WD_FRAME_OFF_LEN);
            wd_record_t rec;
            const uint8_t *pl = NULL;
            size_t plen = 0;

            CHECK(wd_record_parse(fh + WD_FRAME_HEAD_SIZE, len, &rec, &pl,
                                  &plen) == WD_OK);
            if (ts_n < 8) {
                ts_seen[ts_n++] = rec.ts;
            }
            if (rec.type == WD_REC_TYPE_ALARM && rec.alarm_level == 1u &&
                rec.below_frames == 5u && rec.hr == 72) {
                saw_alarm1 = 1; /* 判决核内部状态（初值） */
            }
            if (rec.type == WD_REC_TYPE_ALARM && rec.alarm_level == 2u &&
                rec.below_frames == 10u) {
                saw_alarm2 = 1; /* 判决核内部状态（升级后） */
            }
            if (rec.type == WD_REC_TYPE_TELEMETRY) {
                wd_traj_point_t pts[WD_TRAJ_MAX_POINTS];
                size_t n = WD_TRAJ_MAX_POINTS;
                CHECK(wd_traj_parse(pl, plen, pts, &n) == WD_OK);
                CHECK(n == 3u);
                CHECK(pts[0].hr == 72 && pts[0].rr_ms == 833u);
                CHECK(pts[2].hr == 70 && pts[2].rr_ms == 857u);
                saw_traj = 1; /* 心率轨迹 + RR */
            }
            if (rec.type == WD_REC_TYPE_NOTIFY &&
                (rec.flags & WD_NOTIFY_FLAG_ACK) == 0u) {
                wd_esc_notify_t n;
                CHECK(wd_esc_notify_parse(pl, plen, &n) == WD_OK);
                CHECK(n.notify_seq == 7u);
                CHECK(n.level == 1u);
                saw_notify = 1; /* 通知日志 */
            }
            if (rec.type == WD_REC_TYPE_NOTIFY &&
                (rec.flags & WD_NOTIFY_FLAG_ACK) != 0u) {
                wd_esc_ack_t a;
                CHECK(wd_esc_ack_parse(pl, plen, &a) == WD_OK);
                CHECK(a.notify_seq == 7u); /* 与通知配对 */
                CHECK(a.method == WD_ESC_ACK_METHOD_APP);
                saw_ack = 1; /* 应答 */
            }
            off += WD_FRAME_HEAD_SIZE + len;
        }
    }
    CHECK(saw_alarm1 && saw_alarm2); /* 判决核内部状态 */
    CHECK(saw_traj);                 /* 心率轨迹 + RR */
    CHECK(saw_notify && saw_ack);    /* 通知日志 + 应答 */
    /* 激活时间线 = 记录 ts 序列（无新格式，按序即得） */
    CHECK(ts_n == 6);
    CHECK(ts_seen[0] == 1755000001u);
    CHECK(ts_seen[5] == 1755000007u);
    {
        int mono = 1;
        int i;
        for (i = 1; i < ts_n; i++) {
            if (ts_seen[i] < ts_seen[i - 1]) {
                mono = 0;
            }
        }
        CHECK(mono);
    }
    /* 哈希封印已在 verify 中比对（双锚），此处验 info 非零 */
    {
        uint8_t zero[WD_HASH_LEN];
        memset(zero, 0, sizeof(zero));
        CHECK(memcmp(info.first_prev_hash, zero, WD_HASH_LEN) == 0);
        CHECK(memcmp(info.last_hash, zero, WD_HASH_LEN) != 0);
    }

    /* T5 尺寸预算：典型 6 帧包远小于上限（15 秒窄带推送） */
    CHECK(pkg_len < WD_HANDOVER_MAX_PACKET / 4u);
}

int main(void)
{
    printf("=== N2 测试：移交数据包 ===\n");
    test_traj();
    test_build_verify();
    test_verify_rejects();
    test_end_to_end();
    printf("=== 结果: %d checks, %d failures ===\n", g_checks, g_failures);
    return (g_failures == 0) ? 0 : 1;
}
