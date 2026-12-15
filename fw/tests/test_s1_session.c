/*
 * tests/test_s1_session.c - S1 集成层「见证会话」测试套件（x86）
 *
 * 覆盖：
 *   G0 时钟可信度映射（wd_time 三态 → 记录三态）+ epoch 估计
 *   G1 样本住链闭环：真判决核动力学喂 20 样本 → reboot → 全量重放
 *      验证（S1 验收「连续写入 N 条后断电，重启后链式哈希校验通过」）
 *   G2 ALARM 沿迹去重：跃迁才记（含首条基线），重复等级不重发
 *   G3 升级阶梯端到端：直发高级 / 应答配对 / 超时升级（不抢跑）/
 *      时钟回退保守 / 解除后重发作 / 未设目标拒载
 *   G4 应答守卫：无待应答 / 双应答 / method 未知位 / 空哈希 /
 *      信任值域——失败不得留痕（链上计数不变）
 *   G5 降级只读与 reclaim 自愈：锚点被擦 → 扫描降级禁写 →
 *      reclaim 后恢复且序号单调不回退
 *   G6 参数守卫 + 自定义判据表（含 0 级条目跳过、空表配置拒载）
 *   G7 掉电重启集成：运行态统计归零（会话级）、升级态从零开始
 *      （重启即异常事件，条件仍满足则重新通知——漏通知致命）
 *
 * 构建与运行：
 *   cd fw && make test_s1_session   （或 make testrun 跑全套）
 *
 * 退出码：0 = 全部通过；1 = 有失败。
 *
 * 反向验证记录（变异 src/wd_session.c 后本套件须变红）：
 *   RV-1 删 seal_record 里的 per-record sync → 红：G1 重启后降级
 *     （read_only）、G5 reclaim 后未提交帧被丢弃（head 4≠6）、G7 降级
 *     拒写。锁「先封印后落盘、未提交 = 未发生」。
 *   RV-2 删 ALARM 沿迹去重 → 红：G1 逐样本 alarm_sealed、G2 计数与
 *     跃迁序列。锁「链上沿迹 = 跃迁序列」。
 *   RV-3 删应答 pending 守卫 → 【未变红，已知覆盖边界】：无待应答时
 *     pending_seq=0，下层 wd_esc_ack_build 拒 notify_seq==0（配对键
 *     0 = 无所指）形成纵深防御，把本层变异掩盖。可观测契约（无待应答
 *     / 迟到应答拒载）由 G4/G3e 锁定，但拒绝无法归因到会话层——两层
 *     守卫在当前线格式下不可区分，不伪造测试。
 *   RV-4 删升级级比较（step.level > esc_level）→ 红：G3a 已应答同级
 *     不重发。锁「不降级、不重发」。
 *   RV-5 删通知目标未设拒载 → 红：G3f 拒载 + 部分成功语义。锁「通知
 *     了谁必须可回答」。
 */

#include <stdio.h>
#include <string.h>

#include "wd_anchor.h"
#include "wd_chain.h"
#include "wd_crc32.h"
#include "wd_dwregion.h"
#include "wd_escalate.h"
#include "wd_handover.h"
#include "wd_physic.h"
#include "wd_record.h"
#include "wd_session.h"
#include "aicu_seal.h"
#include "sha256.h"
#include "wd_time.h"
#include "wd_vbus.h"

#include "fake_media.h"

static int g_checks   = 0;
static int g_failures = 0;

#define CHECK(cond)                                                     \
    do {                                                                \
        g_checks++;                                                     \
        if (!(cond)) {                                                  \
            g_failures++;                                               \
            printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);    \
        }                                                               \
    } while (0)

/* =========================================================================
 * 公共夹具：假介质 + 会话 + 链上记录收集
 * ====================================================================== */
#define SS_BULK_BYTES 65536u
#define SS_MAX_RECS   64u
/* 回调拿到的是【整条记录】（56B 定长头 + 负载）：TELEMETRY 带 1 个
 * 轨迹点 = 68B；NOTIFY/ACK = 56+44 = 100B。取 128 留余量。 */
#define SS_PL_COPY    128u

typedef struct {
    fake_bulk_t   bulk;
    fake_small_t  fram;
    uint8_t       bulk_mem[SS_BULK_BYTES];
    uint8_t       fram_mem[2u * WD_ANCHOR_SLOT_SIZE];
} ss_env_t;

static void ss_env_init(ss_env_t *e)
{
    memset(e->bulk_mem, 0xFF, sizeof(e->bulk_mem));
    memset(e->fram_mem, 0xFF, sizeof(e->fram_mem));
    fm_bulk_attach(&e->bulk, e->bulk_mem, (uint32_t)sizeof(e->bulk_mem),
                   512u, 1u);
    fm_small_attach(&e->fram, e->fram_mem, (uint32_t)sizeof(e->fram_mem));
}

/* 「开机」：以当前盘面初始化会话（fake media 内容即盘面——重复调用
 * 同一 env 就是一次 reboot） */
static wd_status_t ss_boot(ss_env_t *e, wd_session_t *s)
{
    return wd_session_init(s, &e->bulk.media, 0u,
                           (uint32_t)sizeof(e->bulk_mem), &e->fram.media);
}

/* 链上记录收集（read_from 内部已全量重放验链；这里再逐条 parse 复核） */
typedef struct {
    uint32_t    seq[SS_MAX_RECS];
    wd_record_t rec[SS_MAX_RECS];
    uint8_t     pl[SS_MAX_RECS][SS_PL_COPY];
    size_t      pl_len[SS_MAX_RECS];
    size_t      n;
    int         ok;
} rec_log_t;

static void rec_log_cb(uint32_t seq, uint32_t ts, const void *payload,
                       size_t len, const uint8_t hash[WD_HASH_LEN],
                       void *user)
{
    rec_log_t *l = (rec_log_t *)user;

    (void)ts;
    (void)hash;
    if (l->n >= SS_MAX_RECS || len > SS_PL_COPY) {
        l->ok = 0;
        return;
    }
    if (wd_record_parse((const uint8_t *)payload, len, &l->rec[l->n], NULL,
                        NULL) != WD_OK) {
        l->ok = 0;
        return;
    }
    if (len > 0u) {
        memcpy(l->pl[l->n], payload, len);
    }
    l->pl_len[l->n] = len;
    l->seq[l->n] = seq;
    l->n++;
}

/* 全量重放收集；返回 WD_OK 即链完整（read_from 全量验链的语义） */
static wd_status_t ss_replay(wd_session_t *s, rec_log_t *l)
{
    memset(l, 0, sizeof(*l));
    l->ok = 1;
    return wd_vbus_read(&s->vbus, 0u, rec_log_cb, l);
}

/* escalate 负载段助手：回调收到的是【整条记录】，notify/ack 解析要的
 * 是 56B 定长头之后的负载段（与 G1 轨迹解析同一口径） */
static void rec_esc_load(const rec_log_t *l, size_t idx,
                         const uint8_t **buf, size_t *len)
{
    *buf = l->pl[idx] + WD_RECORD_HEAD_SIZE;
    *len = l->pl_len[idx] - WD_RECORD_HEAD_SIZE;
}

/* 角色身份哈希（.ino 同法：明文身份不入链，链上只有哈希；主仓 sha256 内核） */
static void ss_role_hash(const char *role, uint8_t out[WD_HASH_LEN])
{
    sha256((const uint8_t *)role, strlen(role), out);
}

static void ss_set_targets(wd_session_t *s)
{
    uint8_t h[WD_HASH_LEN];

    ss_role_hash("family", h);
    CHECK(wd_session_set_target(s, 1u, h) == WD_OK);
    ss_role_hash("emergency", h);
    CHECK(wd_session_set_target(s, 2u, h) == WD_OK);
}

/* 标准 update 输入（信任 SYNCED、PPG+TIME 依据、2ms 归因） */
static void ss_fill_in(wd_session_in_t *in, uint32_t ts,
                       const wd_physic_field_t *field, wd_traj_point_t *pt,
                       int16_t hr, uint16_t rr)
{
    memset(in, 0, sizeof(*in));
    in->ts            = ts;
    in->clock_trust   = (uint8_t)WD_CLOCK_SYNCED;
    in->attrib_basis  = WD_ATTRIB_BASIS_PPG | WD_ATTRIB_BASIS_TIME;
    in->attrib_time_ms = 2u;
    in->attrib_tokens = 0u; /* 规则判决无词元消耗——诚实零值 */
    in->field         = field;
    if (pt != NULL) {
        pt->ts   = ts;
        pt->hr   = hr;
        pt->rr_ms = rr;
        in->traj  = pt;
        in->traj_n = 1u;
    }
}

/* 直接构造判决场（G2/G3 精确控制等级与持续帧用） */
static void ss_make_field(wd_physic_field_t *f, uint8_t level,
                          uint16_t below, int hr)
{
    memset(f, 0, sizeof(*f));
    f->phi          = (float)hr;
    f->dot1         = 0.5f;
    f->dot2         = -0.25f;
    f->integral     = 12.5f;
    f->threshold    = 100.0f;
    f->alarm_level  = level;
    f->below_frames = below;
}

/* =========================================================================
 * G0 时钟可信度映射 + epoch 估计
 * ====================================================================== */
static void test_clock_trust(void)
{
    wd_time_state_t tst;
    wd_time_cfg_t   tcfg;
    uint32_t        t0 = 1000u;

    wd_time_cfg_default(&tcfg);
    wd_time_state_init(&tst);

    /* 未同步 → UNTRUSTED / 无 epoch */
    CHECK(wd_session_clock_trust(&tst, &tcfg, t0) ==
          (uint8_t)WD_CLOCK_UNTRUSTED);
    CHECK(wd_time_epoch_est(&tst, &tcfg, t0) == -1);

    CHECK(wd_time_mark_synced(&tst, 1755000000, t0) == WD_OK);

    /* 同步后 1h（限内）→ EXTRAPOLATED（样本时刻都是外推值，不借
     * SYNCED 之名——SYNCED 保留给直接取自同步瞬间的记录） */
    CHECK(wd_session_clock_trust(&tst, &tcfg, t0 + 3600u * 1000u) ==
          (uint8_t)WD_CLOCK_EXTRAPOLATED);
    CHECK(wd_time_epoch_est(&tst, &tcfg, t0 + 3600u * 1000u) ==
          1755000000 + 3600);

    /* 恰好 12h（上限本身）→ 仍可信；12h+1s → 超期不可信 */
    CHECK(wd_session_clock_trust(&tst, &tcfg,
                                 t0 + 12u * 3600u * 1000u) ==
          (uint8_t)WD_CLOCK_EXTRAPOLATED);
    CHECK(wd_session_clock_trust(&tst, &tcfg,
                                 t0 + 12u * 3600u * 1000u + 1000u) ==
          (uint8_t)WD_CLOCK_UNTRUSTED);
    CHECK(wd_time_epoch_est(&tst, &tcfg,
                            t0 + 12u * 3600u * 1000u + 1000u) == -1);

    /* NULL 守卫（映射函数对缺失输入保守判不可信） */
    CHECK(wd_session_clock_trust(NULL, &tcfg, t0) ==
          (uint8_t)WD_CLOCK_UNTRUSTED);
    CHECK(wd_session_clock_trust(&tst, NULL, t0) ==
          (uint8_t)WD_CLOCK_UNTRUSTED);
    CHECK(wd_time_epoch_est(NULL, &tcfg, t0) == -1);
    CHECK(wd_time_epoch_est(&tst, NULL, t0) == -1);
}

/* =========================================================================
 * G1 样本住链闭环（真判决核动力学）
 * ====================================================================== */
static void test_sample_loop(void)
{
    static ss_env_t e;
    wd_session_t s;
    wd_physic_params_t params;
    wd_physic_field_t field;
    wd_record_t exp[20];
    wd_traj_point_t pt[20];
    rec_log_t log;
    wd_session_info_t info;
    size_t i;

    ss_env_init(&e);
    CHECK(ss_boot(&e, &s) == WD_OK);
    ss_set_targets(&s);

    wd_physic_params_default(&params);
    wd_physic_init(&field, 100.0f); /* θ(0) = 100，样本全程在阈下 */

    /* 20 个新鲜样本：70 → 89 次/分（阈值下爬升，等级恒 0） */
    for (i = 0; i < 20u; i++) {
        wd_session_in_t in;
        wd_session_out_t out;
        int hr = 70 + (int)i;
        uint32_t ts = 1755000000u + (uint32_t)i;

        CHECK(wd_physic_update(&field, hr, &params) == WD_OK);
        CHECK(wd_physic_judge(&field, &params) == WD_OK);
        CHECK(field.alarm_level == WD_PHYSIC_LEVEL_NORMAL);

        ss_fill_in(&in, ts, &field, &pt[i], (int16_t)hr,
                   (uint16_t)(800u + i));
        CHECK(wd_session_update(&s, &in, &out) == WD_OK);
        CHECK(out.telemetry_sealed == 1);
        /* 首条之后等级无跃迁 → 不再发 ALARM */
        CHECK(out.alarm_sealed == (i == 0u) ? 1 : 0);
        CHECK(out.notify_level == 0u); /* 恒 0 级：不升级 */

        /* 独立重算期望快照（公开转换器，防实现自证） */
        memset(&exp[i], 0, sizeof(exp[i]));
        exp[i].type           = WD_REC_TYPE_TELEMETRY;
        exp[i].clock_trust    = (uint8_t)WD_CLOCK_SYNCED;
        exp[i].ts             = ts;
        exp[i].hr             = (int16_t)field.phi;
        exp[i].dot1_x100      = wd_record_fixed16(field.dot1);
        exp[i].dot2_x100      = wd_record_fixed16(field.dot2);
        exp[i].threshold_x100 = wd_record_fixed16(field.threshold);
        exp[i].integral_x100  = wd_record_fixed32(field.integral);
        exp[i].below_frames   = field.below_frames;
        exp[i].alarm_level    = field.alarm_level;
        exp[i].attrib_basis   = WD_ATTRIB_BASIS_PPG | WD_ATTRIB_BASIS_TIME;
        exp[i].attrib_time_ms = 2u;
        exp[i].attrib_tokens  = 0u;
        exp[i].attrib_result  = field.alarm_level;
    }

    wd_session_get_info(&s, &info);
    CHECK(info.head_seq == 21u);
    CHECK(info.n_telemetry == 20u);
    CHECK(info.n_alarm == 1u);
    CHECK(info.sealed_total == 21u);

    /* ---- 掉电重上电：同一盘面重新开机，全量重放验证 ---- */
    CHECK(ss_boot(&e, &s) == WD_OK);
    CHECK(ss_replay(&s, &log) == WD_OK);
    CHECK(log.ok == 1);
    CHECK(log.n == 21u);
    wd_session_get_info(&s, &info);
    CHECK(info.head_seq == 21u);
    CHECK(info.read_only == 0); /* 每条记录都提交过锚点：干净恢复，非降级 */

    /* 链上顺序：TEL(1) ALARM(2) TEL(3) TEL(4) ... TEL(21) */
    for (i = 0; i < 21u; i++) {
        CHECK(log.seq[i] == (uint32_t)(i + 1u));
    }
    /* 首条 ALARM = 基线（等级 0、样本 0 的快照） */
    CHECK(log.rec[0].type == WD_REC_TYPE_TELEMETRY);
    CHECK(log.rec[1].type == WD_REC_TYPE_ALARM);
    CHECK(log.rec[1].alarm_level == 0u);
    CHECK(log.rec[1].hr == 70);
    CHECK(log.rec[1].ts == 1755000000u);

    /* 每条 TELEMETRY：快照逐字段比对 + 轨迹负载 round-trip。
     * 走查而非下标公式——沿迹去重使 ALARM 只在跃迁处出现，链上布局
     * 不是严格 TEL/ALARM 交替；第 k 条 TELEMETRY 对应第 k 个样本。 */
    {
        size_t k = 0; /* 已核对的 TELEMETRY 条数 = 样本号 */
        size_t j;

        for (j = 0; j < log.n; j++) {
            const wd_record_t *r = &log.rec[j];
            wd_traj_point_t pts[WD_TRAJ_MAX_POINTS];
            size_t n = WD_TRAJ_MAX_POINTS;

            if (r->type != WD_REC_TYPE_TELEMETRY) {
                continue; /* ALARM 沿迹记录：跃迁序列由 G2 专测 */
            }
            CHECK(r->clock_trust == exp[k].clock_trust);
            CHECK(r->ts == exp[k].ts);
            CHECK(r->hr == exp[k].hr);
            CHECK(r->dot1_x100 == exp[k].dot1_x100);
            CHECK(r->dot2_x100 == exp[k].dot2_x100);
            CHECK(r->threshold_x100 == exp[k].threshold_x100);
            CHECK(r->integral_x100 == exp[k].integral_x100);
            CHECK(r->below_frames == exp[k].below_frames);
            CHECK(r->alarm_level == exp[k].alarm_level);
            CHECK(r->attrib_basis == exp[k].attrib_basis);
            CHECK(r->attrib_time_ms == exp[k].attrib_time_ms);
            CHECK(r->attrib_tokens == exp[k].attrib_tokens);
            CHECK(r->attrib_result == exp[k].attrib_result);

            /* 轨迹负载 = 记录负载段（56B 定长头之后的那段） */
            CHECK(wd_traj_parse(log.pl[j] + WD_RECORD_HEAD_SIZE,
                                log.pl_len[j] - WD_RECORD_HEAD_SIZE, pts,
                                &n) == WD_OK);
            CHECK(n == 1u);
            CHECK(pts[0].ts == pt[k].ts);
            CHECK(pts[0].hr == pt[k].hr);
            CHECK(pts[0].rr_ms == pt[k].rr_ms);
            k++;
        }
        CHECK(k == 20u); /* 20 个样本 = 20 条 TELEMETRY */
    }
}

/* =========================================================================
 * G2 ALARM 沿迹去重
 * ====================================================================== */
static void test_alarm_edge(void)
{
    static ss_env_t e;
    wd_session_t s;
    wd_physic_field_t f;
    wd_traj_point_t pt;
    rec_log_t log;
    static const uint8_t levels[8] = { 0, 0, 1, 1, 2, 2, 1, 0 };
    static const uint8_t edges[5]   = { 0, 1, 2, 1, 0 }; /* 期望跃迁序列 */
    size_t i;

    ss_env_init(&e);
    CHECK(ss_boot(&e, &s) == WD_OK);
    ss_set_targets(&s);

    /* below_frames 恒 0 → evaluate 恒 0 级（无通知），隔离沿迹行为 */
    for (i = 0; i < 8u; i++) {
        wd_session_in_t in;
        wd_session_out_t out;

        ss_make_field(&f, levels[i], 0u, (int)(90 + i));
        ss_fill_in(&in, 1755000100u + (uint32_t)i, &f, &pt,
                   (int16_t)(90 + i), 0u);
        CHECK(wd_session_update(&s, &in, &out) == WD_OK);
        CHECK(out.telemetry_sealed == 1);
        CHECK(out.notify_level == 0u);
        /* 跃迁样本（0/2/4/6/7）才发 ALARM；重复等级（1/3/5）不发 */
        CHECK(out.alarm_sealed ==
              ((i == 0u || i == 2u || i == 4u || i == 6u || i == 7u) ? 1 : 0));
    }

    CHECK(ss_replay(&s, &log) == WD_OK);
    CHECK(log.ok == 1);
    CHECK(log.n == 13u); /* 8 TELEMETRY + 5 ALARM */

    /* 抽出 ALARM 记录，核对跃迁序列（含首条基线 0） */
    {
        size_t ai = 0;
        for (i = 0; i < log.n; i++) {
            if (log.rec[i].type == WD_REC_TYPE_ALARM) {
                CHECK(ai < 5u);
                if (ai < 5u) {
                    CHECK(log.rec[i].alarm_level == edges[ai]);
                }
                ai++;
            }
        }
        CHECK(ai == 5u);
    }
}

/* =========================================================================
 * G3 升级阶梯端到端
 * ====================================================================== */

/* G3a 直发高级：alarm=2 且持续 30 帧 → evaluate 取最高匹配级（L2），
 * 不等从 L1 爬起（取满足条件的最高级，与表顺序解耦） */
static void test_esc_direct_l2(void)
{
    static ss_env_t e;
    wd_session_t s;
    wd_physic_field_t f;
    wd_traj_point_t pt;
    wd_session_in_t in;
    wd_session_out_t out;
    rec_log_t log;
    wd_esc_notify_t n;
    uint8_t h[WD_HASH_LEN];

    ss_env_init(&e);
    CHECK(ss_boot(&e, &s) == WD_OK);
    ss_set_targets(&s);

    ss_make_field(&f, 2u, 30u, 165);
    ss_fill_in(&in, 1755000200u, &f, &pt, 165, 0u);
    CHECK(wd_session_update(&s, &in, &out) == WD_OK);
    CHECK(out.telemetry_sealed == 1);
    CHECK(out.alarm_sealed == 1);         /* 首条基线即等级 2 */
    CHECK(out.notify_level == 2u);
    CHECK(out.notify_channels ==
          (WD_ESC_CHANNEL_APP | WD_ESC_CHANNEL_SMS | WD_ESC_CHANNEL_CALL));

    /* 链：TEL(1) ALARM(2) NOTIFY(3)；notify_seq = 将住入的链 seq */
    CHECK(ss_replay(&s, &log) == WD_OK);
    CHECK(log.ok == 1);
    CHECK(log.n == 3u);
    CHECK(log.rec[2].type == WD_REC_TYPE_NOTIFY);
    CHECK((log.rec[2].flags & WD_NOTIFY_FLAG_ACK) == 0u);
    {
        const uint8_t *nb;
        size_t nl;
        rec_esc_load(&log, 2u, &nb, &nl);
        CHECK(wd_esc_notify_parse(nb, nl, &n) == WD_OK);
    }
    CHECK(n.notify_seq == 3u);            /* = 该帧链 seq */
    CHECK(n.level == 2u);
    CHECK(n.channel_mask == out.notify_channels);
    CHECK(n.sent_ts == 1755000200u);
    ss_role_hash("emergency", h);
    CHECK(memcmp(n.target_hash, h, WD_HASH_LEN) == 0);

    /* G3b 应答配对：+30s 内应答（L2 超时 60s，未超时也允许应答） */
    CHECK(wd_session_ack(&s, 1755000230u, (uint8_t)WD_CLOCK_SYNCED, h,
                         WD_ESC_ACK_METHOD_APP, &f) == WD_OK);
    CHECK(ss_replay(&s, &log) == WD_OK);
    CHECK(log.n == 4u);
    CHECK(log.rec[3].type == WD_REC_TYPE_NOTIFY);
    CHECK((log.rec[3].flags & WD_NOTIFY_FLAG_ACK) != 0u);
    {
        wd_esc_ack_t a;
        const uint8_t *ab;
        size_t al;
        rec_esc_load(&log, 3u, &ab, &al);
        CHECK(wd_esc_ack_parse(ab, al, &a) == WD_OK);
        CHECK(a.notify_seq == 3u);        /* 配对键回指 L2 通知 */
        CHECK(a.acked_ts == 1755000230u);
        CHECK(a.method == WD_ESC_ACK_METHOD_APP);
        CHECK(memcmp(a.ack_by_hash, h, WD_HASH_LEN) == 0);
    }

    /* 已应答的同级条件持续 → 不重发（重复通知是骚扰） */
    ss_fill_in(&in, 1755000260u, &f, &pt, 165, 0u);
    CHECK(wd_session_update(&s, &in, &out) == WD_OK);
    CHECK(out.notify_level == 0u);
    CHECK(ss_replay(&s, &log) == WD_OK);
    CHECK(log.n == 5u);                   /* 只多一条 TELEMETRY */
    CHECK(log.rec[4].type == WD_REC_TYPE_TELEMETRY);
}

/* G3c 超时升级：L1 已发未应答；恶化到 L2 判据但未超 L1 超时（120s）
 * → 不抢跑；超过 120s → 升级 L2（超时是计时门，不是触发器） */
static void test_esc_timeout_escalate(void)
{
    static ss_env_t e;
    wd_session_t s;
    wd_physic_field_t f;
    wd_traj_point_t pt;
    wd_session_in_t in;
    wd_session_out_t out;
    rec_log_t log;
    const uint32_t t0 = 1755000300u;

    ss_env_init(&e);
    CHECK(ss_boot(&e, &s) == WD_OK);
    ss_set_targets(&s);

    /* u1：L1 判据（alarm=1, 持续 25）→ 通知 L1（seq 3） */
    ss_make_field(&f, 1u, 25u, 130);
    ss_fill_in(&in, t0, &f, &pt, 130, 0u);
    CHECK(wd_session_update(&s, &in, &out) == WD_OK);
    CHECK(out.notify_level == 1u);
    CHECK(out.notify_channels ==
          (WD_ESC_CHANNEL_APP | WD_ESC_CHANNEL_SMS));

    /* u2：+61s，仍 L1 判据 → 无升级（同级无pending动作） */
    ss_fill_in(&in, t0 + 61u, &f, &pt, 130, 0u);
    CHECK(wd_session_update(&s, &in, &out) == WD_OK);
    CHECK(out.notify_level == 0u);

    /* u3：+61s，恶化到 L2 判据但未超 L1 的 120s → 不抢跑 */
    ss_make_field(&f, 2u, 30u, 165);
    ss_fill_in(&in, t0 + 61u, &f, &pt, 165, 0u);
    CHECK(wd_session_update(&s, &in, &out) == WD_OK);
    CHECK(out.notify_level == 0u);

    /* u4：+121s（> 120s 超时）→ 升级 L2（seq 7） */
    ss_fill_in(&in, t0 + 121u, &f, &pt, 165, 0u);
    CHECK(wd_session_update(&s, &in, &out) == WD_OK);
    CHECK(out.notify_level == 2u);
    CHECK(out.notify_channels ==
          (WD_ESC_CHANNEL_APP | WD_ESC_CHANNEL_SMS | WD_ESC_CHANNEL_CALL));

    /* 应答配对到 L2（notify_seq = 7） */
    {
        uint8_t h[WD_HASH_LEN];
        ss_role_hash("emergency", h);
        CHECK(wd_session_ack(&s, t0 + 150u, (uint8_t)WD_CLOCK_SYNCED, h,
                             WD_ESC_ACK_METHOD_SMS, &f) == WD_OK);
    }

    /* 全链核对：TEL ALARM NOTIFY(3,L1) TEL(4) TEL(5)
     * ALARM(6,1→2 沿迹) TEL(7) NOTIFY(8,L2) NOTIFY+ACK(9→8) */
    CHECK(ss_replay(&s, &log) == WD_OK);
    CHECK(log.ok == 1);
    CHECK(log.n == 9u);
    CHECK(log.rec[0].type == WD_REC_TYPE_TELEMETRY);
    CHECK(log.rec[1].type == WD_REC_TYPE_ALARM);
    CHECK(log.rec[2].type == WD_REC_TYPE_NOTIFY);
    {
        wd_esc_notify_t n;
        const uint8_t *nb;
        size_t nl;
        rec_esc_load(&log, 2u, &nb, &nl);
        CHECK(wd_esc_notify_parse(nb, nl, &n) == WD_OK);
        CHECK(n.notify_seq == 3u && n.level == 1u && n.sent_ts == t0);
    }
    /* 恶化样本（u3，级 1→2）先留一条沿迹 ALARM，升级通知在超时后（u4） */
    CHECK(log.rec[5].type == WD_REC_TYPE_ALARM);
    CHECK(log.rec[5].alarm_level == 2u);
    CHECK(log.rec[7].type == WD_REC_TYPE_NOTIFY);
    {
        wd_esc_notify_t n;
        const uint8_t *nb;
        size_t nl;
        rec_esc_load(&log, 7u, &nb, &nl);
        CHECK(wd_esc_notify_parse(nb, nl, &n) == WD_OK);
        CHECK(n.notify_seq == 8u && n.level == 2u && n.sent_ts == t0 + 121u);
    }
    CHECK(log.rec[8].type == WD_REC_TYPE_NOTIFY);
    CHECK((log.rec[8].flags & WD_NOTIFY_FLAG_ACK) != 0u);
    {
        wd_esc_ack_t a;
        const uint8_t *ab;
        size_t al;
        rec_esc_load(&log, 8u, &ab, &al);
        CHECK(wd_esc_ack_parse(ab, al, &a) == WD_OK);
        CHECK(a.notify_seq == 8u && a.acked_ts == t0 + 150u);
    }
}

/* G3d 时钟回退保守：now < sent 时保守判未超时，不制造误升级 */
static void test_esc_clock_rollback(void)
{
    static ss_env_t e;
    wd_session_t s;
    wd_physic_field_t f;
    wd_traj_point_t pt;
    wd_session_in_t in;
    wd_session_out_t out;
    rec_log_t log;

    ss_env_init(&e);
    CHECK(ss_boot(&e, &s) == WD_OK);
    ss_set_targets(&s);

    ss_make_field(&f, 1u, 25u, 130);
    ss_fill_in(&in, 1000000u, &f, &pt, 130, 0u);
    CHECK(wd_session_update(&s, &in, &out) == WD_OK);
    CHECK(out.notify_level == 1u);

    /* 时钟回退到通知之前：即使判据已恶化到 L2，也不升级 */
    ss_make_field(&f, 2u, 30u, 165);
    ss_fill_in(&in, 999990u, &f, &pt, 165, 0u);
    CHECK(wd_session_update(&s, &in, &out) == WD_OK);
    CHECK(out.notify_level == 0u);

    /* 时钟恢复正常且超时 → 恢复升级能力（保守只拖延，不锁死） */
    ss_fill_in(&in, 1000121u, &f, &pt, 165, 0u);
    CHECK(wd_session_update(&s, &in, &out) == WD_OK);
    CHECK(out.notify_level == 2u);

    CHECK(ss_replay(&s, &log) == WD_OK);
    /* TEL ALARM NOTIFY(3,L1) TEL(4) ALARM(5,1→2 沿迹) TEL(6) NOTIFY(7,L2) */
    CHECK(log.n == 7u);
    {
        wd_esc_notify_t n;
        const uint8_t *nb;
        size_t nl;
        rec_esc_load(&log, 6u, &nb, &nl);
        CHECK(wd_esc_notify_parse(nb, nl, &n) == WD_OK);
        CHECK(n.notify_seq == 7u && n.level == 2u);
    }
}

/* G3e 解除后重发作 + 迟到应答拒载（已知边界） */
static void test_esc_episode_restart(void)
{
    static ss_env_t e;
    wd_session_t s;
    wd_physic_field_t f;
    wd_traj_point_t pt;
    wd_session_in_t in;
    wd_session_out_t out;
    rec_log_t log;
    uint8_t h[WD_HASH_LEN];

    ss_env_init(&e);
    CHECK(ss_boot(&e, &s) == WD_OK);
    ss_set_targets(&s);
    ss_role_hash("family", h);

    /* 发作 1：L1 通知 + 应答 */
    ss_make_field(&f, 1u, 25u, 130);
    ss_fill_in(&in, 2000000u, &f, &pt, 130, 0u);
    CHECK(wd_session_update(&s, &in, &out) == WD_OK);
    CHECK(out.notify_level == 1u);
    CHECK(wd_session_ack(&s, 2000030u, (uint8_t)WD_CLOCK_SYNCED, h,
                         WD_ESC_ACK_METHOD_APP, &f) == WD_OK);

    /* 解除：evaluate 归零 → 升级态清空（沿迹解除由 ALARM 记录表达） */
    ss_make_field(&f, 0u, 0u, 75);
    ss_fill_in(&in, 2000060u, &f, &pt, 75, 0u);
    CHECK(wd_session_update(&s, &in, &out) == WD_OK);
    CHECK(out.notify_level == 0u);

    /* 解除后迟到的应答：无待应答可配对 → 拒载（已知边界记账） */
    CHECK(wd_session_ack(&s, 2000070u, (uint8_t)WD_CLOCK_SYNCED, h,
                         WD_ESC_ACK_METHOD_APP, &f) == WD_ERR_INVALID_ARG);

    /* 发作 2：同级判据再次满足 → 重新通知（新序号，全局单调） */
    ss_make_field(&f, 1u, 25u, 130);
    ss_fill_in(&in, 2000100u, &f, &pt, 130, 0u);
    CHECK(wd_session_update(&s, &in, &out) == WD_OK);
    CHECK(out.notify_level == 1u);

    CHECK(ss_replay(&s, &log) == WD_OK);
    CHECK(log.n == 9u);
    /* 两次通知的 notify_seq：3 → 9（链路增长，序号不回退） */
    {
        wd_esc_notify_t n1, n2;
        const uint8_t *b1, *b2;
        size_t l1, l2;
        rec_esc_load(&log, 2u, &b1, &l1);
        rec_esc_load(&log, 8u, &b2, &l2);
        CHECK(wd_esc_notify_parse(b1, l1, &n1) == WD_OK);
        CHECK(wd_esc_notify_parse(b2, l2, &n2) == WD_OK);
        CHECK(n1.notify_seq == 3u);
        CHECK(n2.notify_seq == 9u);
        CHECK(n2.notify_seq > n1.notify_seq);
    }
    /* 迟到应答被拒后链上无多余记录（9 条不变，上面已核） */
}

/* G3f 未设目标的级触发通知 → 拒载；目标补齐后恢复 */
static void test_esc_target_required(void)
{
    static ss_env_t e;
    wd_session_t s;
    wd_physic_field_t f;
    wd_traj_point_t pt;
    wd_session_in_t in;
    wd_session_out_t out;
    rec_log_t log;
    uint8_t h[WD_HASH_LEN];

    ss_env_init(&e);
    CHECK(ss_boot(&e, &s) == WD_OK);
    /* 不设任何目标 */

    /* 「通知了谁」必须可回答——没设目标的级不许触发通知 */
    ss_make_field(&f, 1u, 25u, 130);
    ss_fill_in(&in, 1755000400u, &f, &pt, 130, 0u);
    CHECK(wd_session_update(&s, &in, &out) == WD_ERR_INVALID_ARG);
    /* 样本与沿迹已住链（错误前的成功步骤不收回），通知未发 */
    CHECK(out.telemetry_sealed == 1);
    CHECK(out.alarm_sealed == 1);
    CHECK(out.notify_level == 0u);
    CHECK(ss_replay(&s, &log) == WD_OK);
    CHECK(log.n == 2u); /* TEL + ALARM 基线，无 NOTIFY */

    /* 补齐 L1 目标 → 同一判据立即发出通知（等级未跃迁，无新 ALARM） */
    ss_role_hash("family", h);
    CHECK(wd_session_set_target(&s, 1u, h) == WD_OK);
    ss_fill_in(&in, 1755000401u, &f, &pt, 130, 0u);
    CHECK(wd_session_update(&s, &in, &out) == WD_OK);
    CHECK(out.notify_level == 1u);
    CHECK(ss_replay(&s, &log) == WD_OK);
    CHECK(log.n == 4u); /* TEL ALARM(基线) TEL NOTIFY */
    CHECK(log.rec[3].type == WD_REC_TYPE_NOTIFY);
    {
        wd_esc_notify_t n;
        const uint8_t *nb;
        size_t nl;
        rec_esc_load(&log, 3u, &nb, &nl);
        CHECK(wd_esc_notify_parse(nb, nl, &n) == WD_OK);
        CHECK(n.notify_seq == 4u && n.level == 1u);
    }
}

/* =========================================================================
 * G4 应答守卫
 * ====================================================================== */
static void test_ack_guards(void)
{
    static ss_env_t e;
    wd_session_t s;
    wd_physic_field_t f;
    wd_traj_point_t pt;
    wd_session_in_t in;
    wd_session_out_t out;
    rec_log_t log;
    uint8_t h[WD_HASH_LEN];

    ss_env_init(&e);
    CHECK(ss_boot(&e, &s) == WD_OK);
    ss_set_targets(&s);
    ss_role_hash("family", h);

    /* 无待应答时应答 → 拒载（应答必须挂在一封已发通知上） */
    CHECK(wd_session_ack(&s, 1755000500u, (uint8_t)WD_CLOCK_SYNCED, h,
                         WD_ESC_ACK_METHOD_APP, NULL) == WD_ERR_INVALID_ARG);

    /* 发一条 L1 通知 */
    ss_make_field(&f, 1u, 25u, 130);
    ss_fill_in(&in, 1755000500u, &f, &pt, 130, 0u);
    CHECK(wd_session_update(&s, &in, &out) == WD_OK);
    CHECK(out.notify_level == 1u);

    /* 双应答：第二次拒载 */
    CHECK(wd_session_ack(&s, 1755000510u, (uint8_t)WD_CLOCK_SYNCED, h,
                         WD_ESC_ACK_METHOD_APP, &f) == WD_OK);
    CHECK(wd_session_ack(&s, 1755000511u, (uint8_t)WD_CLOCK_SYNCED, h,
                         WD_ESC_ACK_METHOD_APP, &f) == WD_ERR_INVALID_ARG);

    /* 再发一条（恶化到 L2），逐项试守卫 */
    ss_make_field(&f, 2u, 30u, 165);
    ss_fill_in(&in, 1755000520u, &f, &pt, 165, 0u);
    CHECK(wd_session_update(&s, &in, &out) == WD_OK);
    CHECK(out.notify_level == 2u);

    /* method 含未知位（0x08 不在 APP/SMS/CALL 内）→ build 拒载 */
    CHECK(wd_session_ack(&s, 1755000530u, (uint8_t)WD_CLOCK_SYNCED, h,
                         (uint16_t)0x0008u, &f) == WD_ERR_INVALID_ARG);
    /* 空哈希 / 信任值域越界 / 空会话 → 拒载 */
    CHECK(wd_session_ack(&s, 1755000531u, (uint8_t)WD_CLOCK_SYNCED, NULL,
                         WD_ESC_ACK_METHOD_APP, &f) == WD_ERR_INVALID_ARG);
    CHECK(wd_session_ack(&s, 1755000532u, 3u, h, WD_ESC_ACK_METHOD_APP,
                         &f) == WD_ERR_INVALID_ARG);
    CHECK(wd_session_ack(NULL, 1755000533u, (uint8_t)WD_CLOCK_SYNCED, h,
                         WD_ESC_ACK_METHOD_APP, &f) == WD_ERR_INVALID_ARG);

    /* 失败不得留痕：链上仍只有 7 条（TEL ALARM NOTIFY(3,L1) ACK(4→3)
     * TEL(5) ALARM(6,1→2 沿迹) NOTIFY(7,L2)——上面的失败应答一条都
     * 没进链） */
    CHECK(ss_replay(&s, &log) == WD_OK);
    CHECK(log.n == 7u);

    /* 守卫全部拒载后，合法应答仍可配对 L2（notify_seq = 7） */
    CHECK(wd_session_ack(&s, 1755000540u, (uint8_t)WD_CLOCK_SYNCED, h,
                         WD_ESC_ACK_METHOD_CALL, &f) == WD_OK);
    CHECK(ss_replay(&s, &log) == WD_OK);
    CHECK(log.n == 8u);
    {
        wd_esc_ack_t a;
        const uint8_t *ab;
        size_t al;
        rec_esc_load(&log, 7u, &ab, &al);
        CHECK(wd_esc_ack_parse(ab, al, &a) == WD_OK);
        CHECK(a.notify_seq == 7u);
        CHECK(a.method == WD_ESC_ACK_METHOD_CALL);
    }
}

/* =========================================================================
 * G5 降级只读与 reclaim 自愈
 * ====================================================================== */
static void test_degraded_reclaim(void)
{
    static ss_env_t e;
    wd_session_t s;
    wd_physic_field_t f;
    wd_traj_point_t pt;
    wd_session_in_t in;
    wd_session_out_t out;
    rec_log_t log;
    wd_session_info_t info;
    size_t i;

    ss_env_init(&e);
    CHECK(ss_boot(&e, &s) == WD_OK);
    ss_set_targets(&s);

    /* 写 3 个样本（3 TELEMETRY + 1 ALARM 基线 = 4 条） */
    for (i = 0; i < 3u; i++) {
        ss_make_field(&f, 0u, 0u, (int)(72 + i));
        ss_fill_in(&in, 1755000600u + (uint32_t)i, &f, &pt,
                   (int16_t)(72 + i), 0u);
        CHECK(wd_session_update(&s, &in, &out) == WD_OK);
    }
    CHECK(ss_replay(&s, &log) == WD_OK);
    CHECK(log.n == 4u);

    /* 掉电 + 锚点双槽被擦坏（memset 0 = 双槽 CRC 皆坏） */
    memset(e.fram_mem, 0x00, sizeof(e.fram_mem));
    CHECK(ss_boot(&e, &s) == WD_OK);  /* 扫描降级：不报错，但禁写 */
    wd_session_get_info(&s, &info);
    CHECK(info.read_only == 1);
    CHECK(info.head_seq == 4u);       /* 扫描恢复出土 4 条 */

    /* 降级态写入被拒（DEGRADED），且不得留痕 */
    ss_make_field(&f, 0u, 0u, 80);
    ss_fill_in(&in, 1755000700u, &f, &pt, 80, 0u);
    CHECK(wd_session_update(&s, &in, &out) == WD_ERR_DEGRADED);
    CHECK(out.telemetry_sealed == 0);
    CHECK(ss_replay(&s, &log) == WD_OK);
    CHECK(log.n == 4u);

    /* reclaim（运维自愈出口）：整区擦除 + 重锚空链，序号不回退 */
    CHECK(wd_session_reclaim(&s, 4u) == WD_OK);
    wd_session_get_info(&s, &info);
    CHECK(info.read_only == 0);
    CHECK(info.head_seq == 4u);       /* 封印序号维持 */

    /* 自愈后可写；新帧 seq = 5（全局单调）。新会话首条样本再发一次
     * 基线 ALARM（沿迹基线是会话级的，与重启同理——链上沿迹连续） */
    ss_make_field(&f, 0u, 0u, 80);
    ss_fill_in(&in, 1755000700u, &f, &pt, 80, 0u);
    CHECK(wd_session_update(&s, &in, &out) == WD_OK);
    CHECK(out.telemetry_sealed == 1);
    CHECK(ss_replay(&s, &log) == WD_OK);
    CHECK(log.n == 2u); /* TEL(5) + ALARM(6, 新基线) */
    CHECK(log.seq[0] == 5u);
    CHECK(log.rec[1].type == WD_REC_TYPE_ALARM);
    CHECK(log.seq[1] == 6u);

    /* 再 reboot：锚点已重写，正常路径恢复 */
    CHECK(ss_boot(&e, &s) == WD_OK);
    wd_session_get_info(&s, &info);
    CHECK(info.read_only == 0);
    CHECK(info.head_seq == 6u);
    CHECK(ss_replay(&s, &log) == WD_OK);
    CHECK(log.ok == 1);
    CHECK(log.n == 2u);
}

/* =========================================================================
 * G6 参数守卫 + 自定义判据表
 * ====================================================================== */
static void test_guards_and_custom_table(void)
{
    static ss_env_t e;
    wd_session_t s;
    wd_physic_field_t f;
    wd_traj_point_t pt;
    wd_session_in_t in;
    wd_session_out_t out;
    rec_log_t log;
    wd_session_info_t info;
    uint8_t h[WD_HASH_LEN];
    /* 自定义表：混入 0 级条目（evaluate 跳过）+ 业务级 3（不等应答） */
    static const wd_esc_step_t custom[] = {
        { 0u, 1u, 5u, WD_ESC_CHANNEL_APP, 0u },
        { 3u, 1u, 5u, WD_ESC_CHANNEL_APP | WD_ESC_CHANNEL_SMS, 0u },
    };

    ss_env_init(&e);
    CHECK(ss_boot(&e, &s) == WD_OK);

    /* ---- update 入参守卫 ---- */
    CHECK(wd_session_update(NULL, &in, &out) == WD_ERR_INVALID_ARG);
    CHECK(wd_session_update(&s, NULL, &out) == WD_ERR_INVALID_ARG);
    memset(&in, 0, sizeof(in));
    CHECK(wd_session_update(&s, &in, &out) == WD_ERR_INVALID_ARG); /* field 空 */
    ss_make_field(&f, 0u, 0u, 72);
    ss_fill_in(&in, 1755000800u, &f, &pt, 72, 0u);
    in.clock_trust = 3u;
    CHECK(wd_session_update(&s, &in, &out) == WD_ERR_INVALID_ARG);
    in.clock_trust = (uint8_t)WD_CLOCK_SYNCED;
    in.traj = NULL;
    in.traj_n = 1u; /* 说有点数又不给数组 */
    CHECK(wd_session_update(&s, &in, &out) == WD_ERR_INVALID_ARG);
    in.traj_n = WD_TRAJ_MAX_POINTS + 1u;
    CHECK(wd_session_update(&s, &in, &out) == WD_ERR_INVALID_ARG);
    in.traj_n = 1u;
    in.traj = &pt;

    /* ---- set_target 守卫 ---- */
    CHECK(wd_session_set_target(NULL, 1u, h) == WD_ERR_INVALID_ARG);
    CHECK(wd_session_set_target(&s, 0u, h) == WD_ERR_INVALID_ARG);
    CHECK(wd_session_set_target(&s, WD_SESSION_MAX_LEVEL + 1u, h) ==
          WD_ERR_INVALID_ARG);
    CHECK(wd_session_set_target(&s, 1u, NULL) == WD_ERR_INVALID_ARG);
    CHECK(wd_session_set_target(&s, WD_SESSION_MAX_LEVEL, h) == WD_OK);

    /* ---- set_esc_table 守卫：空表不是配置 ---- */
    CHECK(wd_session_set_esc_table(NULL, custom, 2u) == WD_ERR_INVALID_ARG);
    CHECK(wd_session_set_esc_table(&s, NULL, 1u) == WD_ERR_INVALID_ARG);
    CHECK(wd_session_set_esc_table(&s, custom, 0u) == WD_ERR_INVALID_ARG);

    /* ---- get_info 守卫（不得崩） ---- */
    wd_session_get_info(NULL, &info);
    wd_session_get_info(&s, NULL);

    /* ---- 自定义表生效 ---- */
    CHECK(wd_session_set_esc_table(&s, custom, 2u) == WD_OK);
    ss_role_hash("oncall", h);
    CHECK(wd_session_set_target(&s, 3u, h) == WD_OK);

    /* 门限差一帧（below=4 < 5）→ 不升级 */
    ss_make_field(&f, 1u, 4u, 130);
    ss_fill_in(&in, 1755000801u, &f, &pt, 130, 0u);
    CHECK(wd_session_update(&s, &in, &out) == WD_OK);
    CHECK(out.notify_level == 0u);

    /* 恰好满足（alarm=1, below=5）→ 业务级 3 触发（0 级条目被跳过） */
    ss_make_field(&f, 1u, 5u, 130);
    ss_fill_in(&in, 1755000802u, &f, &pt, 130, 0u);
    CHECK(wd_session_update(&s, &in, &out) == WD_OK);
    CHECK(out.notify_level == 3u);
    CHECK(out.notify_channels ==
          (WD_ESC_CHANNEL_APP | WD_ESC_CHANNEL_SMS));

    /* 本级 ack_timeout=0（不等应答）：持续满足也不升级、不重发 */
    ss_fill_in(&in, 1755000803u, &f, &pt, 130, 0u);
    CHECK(wd_session_update(&s, &in, &out) == WD_OK);
    CHECK(out.notify_level == 0u);

    /* 归一（level 0 → step 0 清空升级态）。「不降级已发出的通知」的
     * 保守面：L3 通知挂 pendng 期间，L1 判据满足也不会降级通知——
     * 要重新出发必须先归一（解除事实由沿迹 ALARM 记录表达）。 */
    ss_make_field(&f, 0u, 0u, 72);
    ss_fill_in(&in, 1755000804u, &f, &pt, 72, 0u);
    CHECK(wd_session_update(&s, &in, &out) == WD_OK);
    CHECK(out.notify_level == 0u);

    /* 恢复默认表：归一后 L1 判据满足 → 级 1（而非 3） */
    CHECK(wd_session_set_esc_table(&s, NULL, 0u) == WD_OK);
    ss_role_hash("family", h);
    CHECK(wd_session_set_target(&s, 1u, h) == WD_OK);
    ss_make_field(&f, 1u, 25u, 130);
    ss_fill_in(&in, 1755000805u, &f, &pt, 130, 0u);
    CHECK(wd_session_update(&s, &in, &out) == WD_OK);
    CHECK(out.notify_level == 1u);

    CHECK(ss_replay(&s, &log) == WD_OK);
    CHECK(log.ok == 1);
    {
        wd_esc_notify_t n;
        const uint8_t *nb;
        size_t nl;
        /* 最后一条 NOTIFY = 默认表 L1（seq 随链增长，配对键一致） */
        rec_esc_load(&log, log.n - 1u, &nb, &nl);
        CHECK(wd_esc_notify_parse(nb, nl, &n) == WD_OK);
        CHECK(n.level == 1u);
        CHECK(n.notify_seq == log.seq[log.n - 1u]);
    }
}

/* =========================================================================
 * G7 掉电重启集成
 * ====================================================================== */
static void test_reboot_integration(void)
{
    static ss_env_t e;
    wd_session_t s, s2;
    wd_physic_field_t f;
    wd_traj_point_t pt;
    wd_session_in_t in;
    wd_session_out_t out;
    rec_log_t log;
    wd_session_info_t info;
    size_t i;
    uint8_t h[WD_HASH_LEN];

    ss_env_init(&e);
    CHECK(ss_boot(&e, &s) == WD_OK);
    ss_set_targets(&s);
    ss_role_hash("family", h);

    /* 第一段：5 个阈下样本（基线 0） */
    for (i = 0; i < 5u; i++) {
        ss_make_field(&f, 0u, 0u, (int)(72 + i));
        ss_fill_in(&in, 1755000900u + (uint32_t)i, &f, &pt,
                   (int16_t)(72 + i), 0u);
        CHECK(wd_session_update(&s, &in, &out) == WD_OK);
    }
    /* 第二段：升级发作（0→1 跃迁 + L1 通知 + 应答） */
    for (i = 0; i < 3u; i++) {
        ss_make_field(&f, 1u, 25u, 130);
        ss_fill_in(&in, 1755000910u + (uint32_t)i, &f, &pt, 130, 0u);
        CHECK(wd_session_update(&s, &in, &out) == WD_OK);
        if (i == 0u) {
            CHECK(out.alarm_sealed == 1);
            CHECK(out.notify_level == 1u);
        } else {
            CHECK(out.notify_level == 0u);
        }
    }
    CHECK(wd_session_ack(&s, 1755000920u, (uint8_t)WD_CLOCK_SYNCED, h,
                         WD_ESC_ACK_METHOD_APP, &f) == WD_OK);

    /* 期望：5×TEL + ALARM(基线) + 3×TEL + ALARM(0→1) + NOTIFY + ACK = 12 */
    CHECK(ss_replay(&s, &log) == WD_OK);
    CHECK(log.n == 12u);

    /* ---- 掉电重上电 ---- */
    CHECK(ss_boot(&e, &s2) == WD_OK);
    /* 通知对象是【启动期配置】不跨重启（链上只存哈希，配置在 .ino
     * setup() 每次开机重设——与 esc_table 同理） */
    ss_set_targets(&s2);
    wd_session_get_info(&s2, &info);
    CHECK(info.head_seq == 12u);
    /* 运行态统计是【会话级】的：重启归零（链上总量由重放得出） */
    CHECK(info.sealed_total == 0u);
    CHECK(info.n_telemetry == 0u);
    CHECK(info.n_notify == 0u);
    /* 升级运行态不跨重启（保守边界：重启即异常事件） */
    CHECK(info.esc_level == 0u);
    CHECK(info.pending_notify_seq == 0u);
    CHECK(info.read_only == 0);

    /* 全量重放：断电前写的 N 条，重启后链式哈希校验通过（S1 验收） */
    CHECK(ss_replay(&s2, &log) == WD_OK);
    CHECK(log.ok == 1);
    CHECK(log.n == 12u);

    /* 重启后条件仍满足 → 重新通知（新发作；notify_seq 取新链 seq，
     * 与重启前的 9 不撞号——全局单调） */
    ss_make_field(&f, 1u, 25u, 130);
    ss_fill_in(&in, 1755000930u, &f, &pt, 130, 0u);
    CHECK(wd_session_update(&s2, &in, &out) == WD_OK);
    CHECK(out.alarm_sealed == 1);   /* 新会话首条 = 基线（等级 1） */
    CHECK(out.notify_level == 1u);
    CHECK(ss_replay(&s2, &log) == WD_OK);
    CHECK(log.n == 15u);            /* +TEL +ALARM +NOTIFY */
    {
        wd_esc_notify_t n_old, n_new;
        const uint8_t *bo, *bn;
        size_t lo, ln;
        rec_esc_load(&log, 8u, &bo, &lo);
        rec_esc_load(&log, 14u, &bn, &ln);
        CHECK(wd_esc_notify_parse(bo, lo, &n_old) == WD_OK);
        CHECK(wd_esc_notify_parse(bn, ln, &n_new) == WD_OK);
        CHECK(n_old.notify_seq == 9u);   /* 重启前 */
        CHECK(n_new.notify_seq == 15u);  /* 重启后：新链 seq，不撞号 */
        CHECK(n_new.notify_seq > n_old.notify_seq);
    }
}

/* G3e 默认判据表可达性（回归：默认表曾经一帧都发不出去）
 *
 * 背景（2026-12-15 发现并修）：默认表原写 L1=20 帧 / L2=8 帧，但判决核
 * below_frames 一到 release_frames(10) 就清零并强归 0 级，且低于阈值期间
 * 积分每帧 ×0.9（L2 还要求 integral>25 才够 alarm=2）——两条门限与观测
 * 区间互斥，结果是「ALARM 会跃迁，但永远发不出 NOTIFY」。
 * 本用例不用手工造场，走真实判决核动力学，验证两级都真的能触发。 */
static void test_default_table_reachable(void)
{
    static ss_env_t e;
    wd_session_t s;
    wd_physic_params_t params;
    wd_physic_field_t field;
    wd_session_in_t in;
    wd_session_out_t out;
    wd_traj_point_t pt;
    uint32_t ts = 1755001000u;
    size_t i;
    int got_l2 = 0;
    int got_l1 = 0;

    /* ---- ① L2：冲高到高危 → 回落到阈值下 3 帧内必须出 L2 通知 ---- */
    ss_env_init(&e);
    CHECK(ss_boot(&e, &s) == WD_OK);
    ss_set_targets(&s);
    wd_physic_params_default(&params);
    wd_physic_init(&field, 100.0f);

    /* 冲高：HR 160 连续 6 帧 → 积分饱和到上限 50、等级 2（阈值仍在上爬） */
    for (i = 0; i < 6u; i++) {
        CHECK(wd_physic_update(&field, 160, &params) == WD_OK);
        CHECK(wd_physic_judge(&field, &params) == WD_OK);
        ss_fill_in(&in, ts + (uint32_t)i, &field, &pt, 160, 0u);
        CHECK(wd_session_update(&s, &in, &out) == WD_OK);
    }
    CHECK(field.alarm_level == WD_PHYSIC_LEVEL_DANGER);
    CHECK(field.below_frames == 0u);   /* 阈值上爬期算不上「低于阈值」 */

    /* 回落：HR 80 → below_frames 递增、积分按 0.9 衰减；第 3 帧到 L2 门限 */
    for (i = 0; i < 8u && got_l2 == 0; i++) {
        ts += 1u;
        CHECK(wd_physic_update(&field, 80, &params) == WD_OK);
        CHECK(wd_physic_judge(&field, &params) == WD_OK);
        ss_fill_in(&in, ts, &field, &pt, 80, 0u);
        CHECK(wd_session_update(&s, &in, &out) == WD_OK);
        if (out.notify_level == 2u) {
            got_l2 = 1;
            CHECK(field.alarm_level == WD_PHYSIC_LEVEL_DANGER);
            CHECK(field.below_frames == 3u);   /* = 默认表 L2 门限 */
            CHECK(out.notify_channels ==
                  (WD_ESC_CHANNEL_APP | WD_ESC_CHANNEL_SMS |
                   WD_ESC_CHANNEL_CALL));
        }
    }
    CHECK(got_l2 == 1);

    /* ---- ② L1：慢速偏离把积分稳在 (warn_thr, danger_thr] → 阈值下 6 帧出 L1 ---- */
    ss_env_init(&e);
    CHECK(ss_boot(&e, &s) == WD_OK);
    ss_set_targets(&s);
    wd_physic_init(&field, 100.0f);

    /* 20 帧 HR=102：误差被 0.05 学习率吃掉，积分 asymptote 32、实际 ~20，
     * 等级停在 1（>10 且 <25），且 φ>=θ 故 below_frames 恒 0 */
    for (i = 0; i < 20u; i++) {
        CHECK(wd_physic_update(&field, 102, &params) == WD_OK);
        CHECK(wd_physic_judge(&field, &params) == WD_OK);
        ss_fill_in(&in, ts + (uint32_t)i, &field, &pt, 102, 0u);
        CHECK(wd_session_update(&s, &in, &out) == WD_OK);
    }
    CHECK(field.alarm_level == WD_PHYSIC_LEVEL_WARN);
    CHECK(field.below_frames == 0u);

    /* 回落：HR 97 → 6 帧后积分仍 >10（warn 门限）→ L1 通知只走 APP|SMS */
    for (i = 0; i < 10u && got_l1 == 0; i++) {
        ts += 1u;
        CHECK(wd_physic_update(&field, 97, &params) == WD_OK);
        CHECK(wd_physic_judge(&field, &params) == WD_OK);
        ss_fill_in(&in, ts, &field, &pt, 97, 0u);
        CHECK(wd_session_update(&s, &in, &out) == WD_OK);
        if (out.notify_level != 0u) {
            got_l1 = 1;
            CHECK(out.notify_level == 1u);   /* 不该越级到 L2 */
            CHECK(field.below_frames == 6u); /* = 默认表 L1 门限 */
            CHECK(out.notify_channels ==
                  (WD_ESC_CHANNEL_APP | WD_ESC_CHANNEL_SMS));
        }
    }
    CHECK(got_l1 == 1);
}

int main(void)
{
    printf("=== S1 集成层测试：见证会话（wd_session）===\n");
    test_clock_trust();
    test_sample_loop();
    test_alarm_edge();
    test_esc_direct_l2();
    test_default_table_reachable();
    test_esc_timeout_escalate();
    test_esc_clock_rollback();
    test_esc_episode_restart();
    test_esc_target_required();
    test_ack_guards();
    test_degraded_reclaim();
    test_guards_and_custom_table();
    test_reboot_integration();
    printf("=== 结果: %d checks, %d failures ===\n", g_checks, g_failures);
    return (g_failures == 0) ? 0 : 1;
}
