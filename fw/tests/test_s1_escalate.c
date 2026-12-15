/*
 * tests/test_s1_escalate.c - N1 升级阶梯测试套件（x86）
 *
 * 覆盖：
 *   E1 默认判据表逐级收紧（L2 相对 L1：帧门限更低/超时更短/通道更重/
 *     报警等级要求更高——「越严重越不等」）
 *   E2 evaluate 矩阵（边界恰好/差一帧/超域/乱序表/空表/NULL 守卫）
 *   E3 ack_overdue 边界（恰好超时/差一秒/本级不等/时钟回退保守）
 *   E4 通知/应答负载 round-trip（44B 定长全字段）
 *   E5 拒载（seq=0/level=0/channel=0/method 未知位/定长必须精确）
 *   E6 端到端：evaluate → 通知住链 → 应答住链 → reboot → 读回配对
 *      ——「每级动作必须入链」+ 应答是 append-only 新记录
 *   E7 升级路径闭环：L1 通知 → 等应答（未超时）→ 超时 → 判决恶化 →
 *      L2 呼叫记录入链（时间维度升级，不重发、不改旧记录）
 *
 * 构建与运行：
 *   cd fw && make test_s1_escalate   （或 make testrun 跑全套）
 *
 * 退出码：0 = 全部通过；1 = 有失败。
 */

#include <stdio.h>
#include <string.h>

#include "wd_anchor.h"
#include "wd_crc32.h"
#include "wd_dwregion.h"
#include "wd_escalate.h"
#include "wd_record.h"

#include "fake_media.h"

static int g_checks   = 0;
static int g_failures = 0;

/* 线格式偏移（须与 wd_escalate.c 的 OFF_NOTIFY_LEVEL / OFF_NOTIFY_CHAN /
 * OFF_ACK_METHOD 一致）。测试是黑箱：不能 include .c 的私有宏，只能
 * 写死——若线格式演进而此处未同改，下面的篡改用例会先红，漂移不会
 * 静默通过（这正是写死偏移当哨兵的价值）。 */
#define OFF_TEST_LEVEL   4u  /* wd_escalate.c: OFF_NOTIFY_LEVEL */
#define OFF_TEST_CHAN    5u  /* wd_escalate.c: OFF_NOTIFY_CHAN  */
#define OFF_TEST_METHOD  40u /* wd_escalate.c: OFF_ACK_METHOD   */

#define CHECK(cond)                                                     \
    do {                                                                \
        g_checks++;                                                     \
        if (!(cond)) {                                                  \
            g_failures++;                                               \
            printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);    \
        }                                                              \
    } while (0)

/* =========================================================================
 * E1 默认表逐级收紧
 * ====================================================================== */
static void test_default_table(void)
{
    const wd_esc_step_t *t = NULL;
    size_t n = wd_esc_default_table(&t);

    CHECK(n == 2u);
    CHECK(t != NULL);
    if (t == NULL || n != 2u) {
        return;
    }
    /* L1 通知 */
    CHECK(t[0].level == 1u);
    CHECK(t[0].min_alarm == 1u);
    CHECK(t[0].below_frames == 6u);
    CHECK(t[0].channel_mask ==
          (WD_ESC_CHANNEL_APP | WD_ESC_CHANNEL_SMS));
    CHECK(t[0].ack_timeout_s == 120u);
    /* L2 呼叫 */
    CHECK(t[1].level == 2u);
    CHECK(t[1].min_alarm == 2u);
    CHECK(t[1].below_frames == 3u);
    CHECK(t[1].channel_mask ==
          (WD_ESC_CHANNEL_APP | WD_ESC_CHANNEL_SMS | WD_ESC_CHANNEL_CALL));
    CHECK(t[1].ack_timeout_s == 60u);
    /* 逐级收紧的四条量化断言（缺一不可，语义在头注释） */
    CHECK(t[1].min_alarm > t[0].min_alarm);       /* 等级要求更高   */
    CHECK(t[1].below_frames < t[0].below_frames); /* 触发更快       */
    CHECK(t[1].ack_timeout_s < t[0].ack_timeout_s);/* 升级更急      */
    CHECK(t[1].channel_mask & WD_ESC_CHANNEL_CALL);/* 通道更重      */
    CHECK((t[0].channel_mask & WD_ESC_CHANNEL_CALL) == 0u); /* L1 不呼叫 */
    /* 可达性硬上界（2026-12-15 重定）：判决核 below_frames 只能观测到
     * 0..release_frames-1（默认 9），>=10 的门限永不可达——原默认表
     * L1=20 就踩了这个坑；L2 还要同时满足 integral>danger_thr(25)，
     * 而低于阈值期间积分每帧 ×0.9，从上限 50 起算只在 n<=6 时成立。
     * 端到端证明见 test_s1_session.c G3e。 */
    CHECK(t[0].below_frames < 10u);
    CHECK(t[1].below_frames < 10u);
    CHECK(t[1].below_frames <= 6u);
}

/* =========================================================================
 * E2 evaluate 矩阵
 * ====================================================================== */
static void eval_one(const wd_esc_step_t *t, size_t n, uint8_t alarm,
                     uint16_t below, uint8_t want_level)
{
    wd_esc_step_t got;
    wd_status_t st = wd_esc_evaluate(t, n, alarm, below, &got);

    CHECK(st == WD_OK);
    CHECK(got.level == want_level);
    if (want_level == 0u) {
        /* 0 级出参必须整级清零（含门限字段），不能留上一级残留 */
        CHECK(got.min_alarm == 0u);
        CHECK(got.below_frames == 0u);
        CHECK(got.channel_mask == 0u);
        CHECK(got.ack_timeout_s == 0u);
    }
}

static void test_evaluate(void)
{
    const wd_esc_step_t *t = NULL;
    size_t n = wd_esc_default_table(&t);

    if (t == NULL || n == 0u) {
        CHECK(0); /* 默认表缺失是环境故障，直接红 */
        return;
    }
    /* 正常判决不升级 */
    eval_one(t, n, 0u, 100u, 0u);
    /* L1 边界：恰好 6 帧触发，差 1 帧不触发 */
    eval_one(t, n, 1u, 6u, 1u);
    eval_one(t, n, 1u, 5u, 0u);
    /* L1 内无论持续多久都只到 L1（L2 要求 alarm>=2） */
    eval_one(t, n, 1u, 200u, 1u);
    /* L2 边界：恰好 3 帧；差 1 帧时 L1 也不满足（2<6）→ 0 级 */
    eval_one(t, n, 2u, 3u, 2u);
    eval_one(t, n, 2u, 2u, 0u);
    eval_one(t, n, 2u, 25u, 2u);
    /* 收紧语义的招牌案例：高危 + 持续 5 帧 —— L1 还嫌不够久（<6），
     * L2 却已够（>=3）：越严重越不需要等，直接呼叫 */
    eval_one(t, n, 2u, 5u, 2u);
    /* alarm 超域（防御）：仍取最高业务级，不越界到不存在的 3 级 */
    eval_one(t, n, 3u, 200u, 2u);

    /* 乱序表：取匹配集中最高 level，与数组顺序解耦 */
    {
        static const wd_esc_step_t shuffled[] = {
            { 2u, 2u, 8u, WD_ESC_CHANNEL_CALL, 60u },
            { 1u, 1u, 20u, WD_ESC_CHANNEL_APP, 120u },
        };
        eval_one(shuffled, 2u, 2u, 25u, 2u);
        eval_one(shuffled, 2u, 1u, 25u, 1u);
        eval_one(shuffled, 2u, 1u, 5u, 0u);
    }
    /* 含 0 级条目的表：0 级不是业务级，跳过不参选 */
    {
        static const wd_esc_step_t with_zero[] = {
            { 0u, 0u, 0u, 0u, 0u },
            { 1u, 1u, 20u, WD_ESC_CHANNEL_APP, 120u },
        };
        eval_one(with_zero, 2u, 1u, 20u, 1u);
    }
    /* 空表（合法）：什么都不匹配 → 0 级 */
    eval_one(t, 0u, 2u, 200u, 0u);
    /* NULL 表 + 正长度 → INVALID_ARG */
    CHECK(wd_esc_evaluate(NULL, 1u, 2u, 20u, NULL) == WD_ERR_INVALID_ARG);
    /* NULL 表 + 零长度（等价空表）→ OK */
    {
        wd_esc_step_t got;
        memset(&got, 0xAB, sizeof(got));
        CHECK(wd_esc_evaluate(NULL, 0u, 2u, 20u, &got) == WD_OK);
        CHECK(got.level == 0u);
    }
    /* out_step 可空（只要不关心结果） */
    CHECK(wd_esc_evaluate(t, n, 2u, 20u, NULL) == WD_OK);
}

/* =========================================================================
 * E3 ack_overdue 边界
 * ====================================================================== */
static void test_ack_overdue(void)
{
    /* 恰好等于超时值 → 已超时（>= 语义：等满 120s 没应答就该升级） */
    CHECK(wd_esc_ack_overdue(1000u, 120u, 1120u) == 1);
    /* 差一秒：还没超时 */
    CHECK(wd_esc_ack_overdue(1000u, 120u, 1119u) == 0);
    /* 超出一段 */
    CHECK(wd_esc_ack_overdue(1000u, 120u, 1121u) == 1);
    CHECK(wd_esc_ack_overdue(1000u, 120u, 5000u) == 1);
    /* 本级不等应答（timeout=0）：永不超时，静止等待 */
    CHECK(wd_esc_ack_overdue(1000u, 0u, 999999u) == 0);
    /* 时钟回退（未同步/NTP 回跳）：保守判未超时——宁可慢一级 */
    CHECK(wd_esc_ack_overdue(1000u, 120u, 999u) == 0);
    CHECK(wd_esc_ack_overdue(1000u, 120u, 0u) == 0);
    /* 同一时刻不算超时 */
    CHECK(wd_esc_ack_overdue(1000u, 120u, 1000u) == 0);
}

/* =========================================================================
 * E4 round-trip
 * ====================================================================== */
static void fill_notify(wd_esc_notify_t *n)
{
    memset(n, 0, sizeof(*n));
    n->notify_seq = 42u;
    n->level = 2u;
    n->channel_mask = WD_ESC_CHANNEL_APP | WD_ESC_CHANNEL_SMS |
                      WD_ESC_CHANNEL_CALL;
    memset(n->target_hash, 0xA5, WD_HASH_LEN);
    n->target_hash[0] = 0x11; /* 防全同图案掩盖字段错位 */
    n->target_hash[WD_HASH_LEN - 1u] = 0x99;
    n->sent_ts = 1755000100u;
}

static void fill_ack(wd_esc_ack_t *a)
{
    memset(a, 0, sizeof(*a));
    a->notify_seq = 42u; /* 配对键回指上面的通知 */
    a->acked_ts = 1755000160u;
    memset(a->ack_by_hash, 0x5A, WD_HASH_LEN);
    a->ack_by_hash[3] = 0x7E;
    a->method = WD_ESC_ACK_METHOD_SMS;
}

static void test_roundtrip(void)
{
    wd_esc_notify_t n, n_out;
    wd_esc_ack_t a, a_out;
    uint8_t buf[WD_ESC_NOTIFY_SIZE];
    size_t len = 0;
    wd_status_t st;

    fill_notify(&n);
    st = wd_esc_notify_build(&n, buf, sizeof(buf), &len);
    CHECK(st == WD_OK);
    CHECK(len == WD_ESC_NOTIFY_SIZE);
    st = wd_esc_notify_parse(buf, len, &n_out);
    CHECK(st == WD_OK);
    CHECK(n_out.notify_seq == 42u);
    CHECK(n_out.level == 2u);
    CHECK(n_out.channel_mask == n.channel_mask);
    CHECK(memcmp(n_out.target_hash, n.target_hash, WD_HASH_LEN) == 0);
    CHECK(n_out.sent_ts == 1755000100u);

    fill_ack(&a);
    st = wd_esc_ack_build(&a, buf, sizeof(buf), &len);
    CHECK(st == WD_OK);
    CHECK(len == WD_ESC_ACK_SIZE);
    st = wd_esc_ack_parse(buf, len, &a_out);
    CHECK(st == WD_OK);
    CHECK(a_out.notify_seq == 42u);
    CHECK(a_out.acked_ts == 1755000160u);
    CHECK(memcmp(a_out.ack_by_hash, a.ack_by_hash, WD_HASH_LEN) == 0);
    CHECK(a_out.method == WD_ESC_ACK_METHOD_SMS);

    /* 边界值：最大序号 / 最大 ts / 单通道 / 全通道 */
    n.notify_seq = 0xFFFFFFFFu;
    n.channel_mask = WD_ESC_CHANNEL_APP;
    n.sent_ts = 0xFFFFFFFFu;
    CHECK(wd_esc_notify_build(&n, buf, sizeof(buf), &len) == WD_OK);
    CHECK(wd_esc_notify_parse(buf, len, &n_out) == WD_OK);
    CHECK(n_out.notify_seq == 0xFFFFFFFFu);
    CHECK(n_out.channel_mask == WD_ESC_CHANNEL_APP);
    CHECK(n_out.sent_ts == 0xFFFFFFFFu);

    a.notify_seq = 0xFFFFFFFFu;
    a.acked_ts = 0xFFFFFFFFu;
    a.method = WD_ESC_ACK_METHOD_CALL;
    CHECK(wd_esc_ack_build(&a, buf, sizeof(buf), &len) == WD_OK);
    CHECK(wd_esc_ack_parse(buf, len, &a_out) == WD_OK);
    CHECK(a_out.notify_seq == 0xFFFFFFFFu);
    CHECK(a_out.acked_ts == 0xFFFFFFFFu);
    CHECK(a_out.method == WD_ESC_ACK_METHOD_CALL);

    /* out_len 可空 */
    CHECK(wd_esc_notify_build(&n, buf, sizeof(buf), NULL) == WD_OK);
    CHECK(wd_esc_ack_build(&a, buf, sizeof(buf), NULL) == WD_OK);
}

/* =========================================================================
 * E5 拒载
 * ====================================================================== */
static void test_rejects(void)
{
    wd_esc_notify_t n;
    wd_esc_ack_t a;
    uint8_t buf[WD_ESC_NOTIFY_SIZE];
    uint8_t small[WD_ESC_NOTIFY_SIZE - 1u];
    size_t len = 0;

    fill_notify(&n);
    fill_ack(&a);

    /* ---- build 守卫 ---- */
    n.notify_seq = 0u; /* 序号 0 = 未初始化 */
    CHECK(wd_esc_notify_build(&n, buf, sizeof(buf), &len) ==
          WD_ERR_INVALID_ARG);
    fill_notify(&n);
    n.level = 0u; /* 0 级不是通知，是不升级 */
    CHECK(wd_esc_notify_build(&n, buf, sizeof(buf), &len) ==
          WD_ERR_INVALID_ARG);
    fill_notify(&n);
    n.channel_mask = 0u; /* 没有通道的通知是空转 */
    CHECK(wd_esc_notify_build(&n, buf, sizeof(buf), &len) ==
          WD_ERR_INVALID_ARG);
    CHECK(wd_esc_notify_build(NULL, buf, sizeof(buf), &len) ==
          WD_ERR_INVALID_ARG);
    CHECK(wd_esc_notify_build(&n, NULL, sizeof(buf), &len) ==
          WD_ERR_INVALID_ARG);
    /* 容量差 1B → NO_SPACE（与「永世放不下」区分的空间类错误） */
    CHECK(wd_esc_notify_build(&n, small, sizeof(small), &len) ==
          WD_ERR_NO_SPACE);

    a.notify_seq = 0u; /* 配对键 0 = 无所指 */
    CHECK(wd_esc_ack_build(&a, buf, sizeof(buf), &len) ==
          WD_ERR_INVALID_ARG);
    fill_ack(&a);
    a.method = 0u;
    CHECK(wd_esc_ack_build(&a, buf, sizeof(buf), &len) ==
          WD_ERR_INVALID_ARG);
    fill_ack(&a);
    a.method = 0x08u; /* 已知三位之外的位：不猜 */
    CHECK(wd_esc_ack_build(&a, buf, sizeof(buf), &len) ==
          WD_ERR_INVALID_ARG);
    fill_ack(&a);
    a.method = 0x0Bu; /* 合法位 + 非法位混装也不行 */
    CHECK(wd_esc_ack_build(&a, buf, sizeof(buf), &len) ==
          WD_ERR_INVALID_ARG);
    CHECK(wd_esc_ack_build(NULL, buf, sizeof(buf), &len) ==
          WD_ERR_INVALID_ARG);
    CHECK(wd_esc_ack_build(&a, small, sizeof(small), &len) == WD_ERR_NO_SPACE);

    /* ---- parse 守卫（定长必须精确） ---- */
    CHECK(wd_esc_notify_parse(buf, WD_ESC_NOTIFY_SIZE - 1u, &n) ==
          WD_ERR_INVALID_ARG);
    CHECK(wd_esc_notify_parse(buf, WD_ESC_NOTIFY_SIZE + 1u, &n) ==
          WD_ERR_INVALID_ARG);
    CHECK(wd_esc_notify_parse(NULL, WD_ESC_NOTIFY_SIZE, &n) ==
          WD_ERR_INVALID_ARG);
    CHECK(wd_esc_notify_parse(buf, WD_ESC_NOTIFY_SIZE, NULL) ==
          WD_ERR_INVALID_ARG);
    CHECK(wd_esc_ack_parse(buf, WD_ESC_ACK_SIZE - 1u, &a) ==
          WD_ERR_INVALID_ARG);
    CHECK(wd_esc_ack_parse(buf, WD_ESC_ACK_SIZE + 1u, &a) ==
          WD_ERR_INVALID_ARG);
    CHECK(wd_esc_ack_parse(NULL, WD_ESC_ACK_SIZE, &a) == WD_ERR_INVALID_ARG);
    CHECK(wd_esc_ack_parse(buf, WD_ESC_ACK_SIZE, NULL) == WD_ERR_INVALID_ARG);

    /* ---- parse 对称语义拒载：链上被篡改的负载也要现形 ----
     * 正常 build 后改字段字节（负载无自带 CRC，但语义拒载兜底：
     * level=0 / channel=0 / method 未知位都逃不过）。
     * 注意 parse 失败路径也会清空出参，故每轮 build 前重新填充。 */
    fill_notify(&n);
    CHECK(wd_esc_notify_build(&n, buf, sizeof(buf), &len) == WD_OK);
    buf[OFF_TEST_LEVEL] = 0u; /* 与实现 OFF_NOTIFY_LEVEL 对应 */
    CHECK(wd_esc_notify_parse(buf, len, &n) == WD_ERR_INVALID_ARG);
    fill_notify(&n);
    CHECK(wd_esc_notify_build(&n, buf, sizeof(buf), &len) == WD_OK);
    buf[OFF_TEST_CHAN] = 0u;
    CHECK(wd_esc_notify_parse(buf, len, &n) == WD_ERR_INVALID_ARG);
    fill_ack(&a);
    CHECK(wd_esc_ack_build(&a, buf, sizeof(buf), &len) == WD_OK);
    buf[OFF_TEST_METHOD] = 0x08u;
    CHECK(wd_esc_ack_parse(buf, len, &a) == WD_ERR_INVALID_ARG);
}

/* =========================================================================
 * E6/E7 端到端：住链 + 读回 + 升级路径
 * ====================================================================== */
typedef struct {
    fake_bulk_t bulk;
    fake_small_t fram;
    uint8_t bulk_mem[8192];
    uint8_t fram_mem[2u * WD_ANCHOR_SLOT_SIZE];
} esc_env_t;

static void esc_env_init(esc_env_t *e)
{
    memset(e->bulk_mem, 0xFF, sizeof(e->bulk_mem));
    memset(e->fram_mem, 0xFF, sizeof(e->fram_mem));
    fm_bulk_attach(&e->bulk, e->bulk_mem, (uint32_t)sizeof(e->bulk_mem),
                   512u, 1u);
    fm_small_attach(&e->fram, e->fram_mem, (uint32_t)sizeof(e->fram_mem));
}

static wd_status_t esc_env_open(esc_env_t *e, wd_dwregion_t *reg)
{
    return wd_dwregion_open(reg, &e->bulk.media, 0u,
                            (uint32_t)sizeof(e->bulk_mem), &e->fram.media);
}

/* 把一条 escalate 负载包装成 NOTIFY 记录住进链（flags 区分通知/应答）。
 * snap：调用方持有的判决核快照（记录头各字段从它拷，体现「动作入链
 * 时连带当时的状态」）。返回后必须已 sync（锚点提交）。 */
static wd_status_t seal_esc(wd_dwregion_t *reg, const wd_record_t *snap,
                            uint8_t flags, const void *payload, size_t plen)
{
    wd_record_t r = *snap;
    uint8_t buf[WD_RECORD_HEAD_SIZE + 64];
    size_t len = 0;
    wd_status_t st;

    r.magic = WD_RECORD_MAGIC;
    r.version = WD_RECORD_VERSION;
    r.type = WD_REC_TYPE_NOTIFY;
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

typedef struct {
    int frames;               /* 链上帧数                            */
    uint32_t seqs[8];         /* 帧 seq（验证 append-only 递增）      */
    wd_esc_notify_t notify[4];
    int notify_count;
    wd_esc_ack_t ack[4];
    int ack_count;
    int bad;                  /* 任一解析失败即置 1                   */
} chain_view_t;

static void esc_chain_cb(uint32_t seq, uint32_t ts, const void *payload,
                         size_t len, const uint8_t hash[WD_HASH_LEN],
                         void *user)
{
    wd_record_t rec;
    const uint8_t *pl = NULL;
    size_t plen = 0;
    chain_view_t *v = (chain_view_t *)user;

    (void)ts;
    (void)hash;
    if (v->frames < 8) {
        v->seqs[v->frames] = seq;
    }
    v->frames++;
    if (wd_record_parse((const uint8_t *)payload, len, &rec, &pl, &plen) !=
        WD_OK) {
        v->bad = 1;
        return;
    }
    if (rec.type != WD_REC_TYPE_NOTIFY) {
        v->bad = 1; /* 本测试链上只应住 NOTIFY 记录 */
        return;
    }
    if (rec.flags & WD_NOTIFY_FLAG_ACK) {
        if (v->ack_count < 4 &&
            wd_esc_ack_parse(pl, plen, &v->ack[v->ack_count]) == WD_OK) {
            v->ack_count++;
        } else {
            v->bad = 1;
        }
    } else {
        if (v->notify_count < 4 &&
            wd_esc_notify_parse(pl, plen, &v->notify[v->notify_count]) ==
                WD_OK) {
            v->notify_count++;
        } else {
            v->bad = 1;
        }
    }
}

static wd_status_t replay(esc_env_t *e, chain_view_t *v)
{
    wd_dwregion_t reg;
    wd_status_t st;

    memset(v, 0, sizeof(*v));
    st = esc_env_open(e, &reg); /* reboot：同 RAM 重开 */
    if (st != WD_OK) {
        return st;
    }
    return wd_dwregion_read_from(&reg, 0u, esc_chain_cb, v);
}

static void fill_snap(wd_record_t *r, uint8_t alarm, uint16_t below)
{
    memset(r, 0, sizeof(*r));
    r->clock_trust = (uint8_t)WD_CLOCK_SYNCED;
    r->ts = 1755000000u;
    r->hr = 128;
    r->dot1_x100 = 85;
    r->dot2_x100 = -20;
    r->threshold_x100 = 10000;
    r->integral_x100 = 1530;
    r->below_frames = below;
    r->alarm_level = alarm;
    r->attrib_time_ms = 37;
    r->attrib_basis = WD_ATTRIB_BASIS_PPG;
    r->attrib_tokens = 1024;
    r->attrib_result = (alarm >= 2u) ? WD_ATTRIB_RESULT_DANGER
                                     : WD_ATTRIB_RESULT_WARN;
}

static void test_end_to_end(void)
{
    esc_env_t e;
    wd_dwregion_t reg;
    wd_record_t snap;
    wd_esc_step_t step;
    wd_esc_notify_t n;
    wd_esc_ack_t a;
    chain_view_t v;
    uint8_t buf[WD_ESC_NOTIFY_SIZE];
    size_t len = 0;

    esc_env_init(&e);
    CHECK(esc_env_open(&e, &reg) == WD_OK);

    /* 判决恶化到高危持续 10 帧：L1 还嫌不够久（<20），L2 已够（>=8）
     * —— 逐级收紧的招牌路径，直接到呼叫级 */
    fill_snap(&snap, 2u, 10u);
    {
        const wd_esc_step_t *t = NULL;
        size_t tn = wd_esc_default_table(&t);
        CHECK(wd_esc_evaluate(t, tn, 2u, 10u, &step) == WD_OK);
        CHECK(step.level == 2u);
    }

    /* 动作 1：L2 呼叫通知住链（target_hash 填可识别图案） */
    memset(&n, 0, sizeof(n));
    n.notify_seq = 1u;
    n.level = step.level;
    n.channel_mask = step.channel_mask;
    memset(n.target_hash, 0xC3, WD_HASH_LEN);
    n.sent_ts = 1755000100u;
    CHECK(wd_esc_notify_build(&n, buf, sizeof(buf), &len) == WD_OK);
    CHECK(seal_esc(&reg, &snap, 0u, buf, len) == WD_OK);

    /* 动作 2：家属经 App 应答住链（append-only：新记录，不改通知） */
    memset(&a, 0, sizeof(a));
    a.notify_seq = 1u; /* 配对键回指动作 1 */
    a.acked_ts = 1755000160u;
    memset(a.ack_by_hash, 0x7E, WD_HASH_LEN);
    a.method = WD_ESC_ACK_METHOD_APP;
    CHECK(wd_esc_ack_build(&a, buf, sizeof(buf), &len) == WD_OK);
    CHECK(seal_esc(&reg, &snap, WD_NOTIFY_FLAG_ACK, buf, len) == WD_OK);

    /* reboot 后原样读回 */
    CHECK(replay(&e, &v) == WD_OK);
    CHECK(v.bad == 0);
    CHECK(v.frames == 2);            /* 两条记录，一帧一条          */
    CHECK(v.seqs[0] == 1u && v.seqs[1] == 2u); /* append-only 递增   */
    CHECK(v.notify_count == 1);
    CHECK(v.ack_count == 1);

    /* 通知三问：通知了谁（哈希）/ 何时（sent_ts）/ 是否应答（配对） */
    CHECK(v.notify[0].notify_seq == 1u);
    CHECK(v.notify[0].level == 2u);
    CHECK(v.notify[0].channel_mask ==
          (WD_ESC_CHANNEL_APP | WD_ESC_CHANNEL_SMS | WD_ESC_CHANNEL_CALL));
    CHECK(v.notify[0].sent_ts == 1755000100u);
    {
        uint8_t want[WD_HASH_LEN];
        memset(want, 0xC3, WD_HASH_LEN);
        CHECK(memcmp(v.notify[0].target_hash, want, WD_HASH_LEN) == 0);
    }
    CHECK(v.ack[0].notify_seq == v.notify[0].notify_seq); /* 配对成立 */
    CHECK(v.ack[0].acked_ts == 1755000160u);
    CHECK(v.ack[0].method == WD_ESC_ACK_METHOD_APP);

    /* append-only 铁证：应答是【新帧】不是改旧帧——若实现改成原地
     * 改通知记录，链上会只剩 1 帧且无 ACK 记录，上面两行即红。 */
}

static void test_escalation_path(void)
{
    esc_env_t e;
    wd_dwregion_t reg;
    wd_record_t snap;
    const wd_esc_step_t *t = NULL;
    size_t tn = wd_esc_default_table(&t);
    wd_esc_step_t step;
    wd_esc_notify_t n;
    chain_view_t v;
    uint8_t buf[WD_ESC_NOTIFY_SIZE];
    size_t len = 0;
    uint32_t sent_ts = 1755000100u;

    esc_env_init(&e);
    CHECK(esc_env_open(&e, &reg) == WD_OK);
    CHECK(tn == 2u);

    /* 阶段 1：预警持续 25 帧 → L1 通知（此时还不够格 L2：alarm<2） */
    fill_snap(&snap, 1u, 25u);
    CHECK(wd_esc_evaluate(t, tn, 1u, 25u, &step) == WD_OK);
    CHECK(step.level == 1u);
    memset(&n, 0, sizeof(n));
    n.notify_seq = 1u;
    n.level = step.level;
    n.channel_mask = step.channel_mask;
    memset(n.target_hash, 0x11, WD_HASH_LEN);
    n.sent_ts = sent_ts;
    CHECK(wd_esc_notify_build(&n, buf, sizeof(buf), &len) == WD_OK);
    CHECK(seal_esc(&reg, &snap, 0u, buf, len) == WD_OK);

    /* 阶段 2：等应答。60s 时未超时（L1 耐心 120s），继续等 */
    CHECK(wd_esc_ack_overdue(sent_ts, step.ack_timeout_s, sent_ts + 60u) == 0);
    /* 121s 时超时 → 沿升级路径走 */
    CHECK(wd_esc_ack_overdue(sent_ts, step.ack_timeout_s, sent_ts + 121u) == 1);

    /* 阶段 3：判决恶化（高危 + 持续 10 帧）→ L2 呼叫。
     * 升级 = 新记录入链，不是重发 L1、更不是改 L1 记录。 */
    fill_snap(&snap, 2u, 10u);
    CHECK(wd_esc_evaluate(t, tn, 2u, 10u, &step) == WD_OK);
    CHECK(step.level == 2u);
    memset(&n, 0, sizeof(n));
    n.notify_seq = 2u;
    n.level = step.level;
    n.channel_mask = step.channel_mask;
    memset(n.target_hash, 0x22, WD_HASH_LEN);
    n.sent_ts = sent_ts + 121u;
    CHECK(wd_esc_notify_build(&n, buf, sizeof(buf), &len) == WD_OK);
    CHECK(seal_esc(&reg, &snap, 0u, buf, len) == WD_OK);

    /* reboot 读回：两级通知都在链上，历史不可改 */
    CHECK(replay(&e, &v) == WD_OK);
    CHECK(v.bad == 0);
    CHECK(v.frames == 2);
    CHECK(v.notify_count == 2);
    CHECK(v.ack_count == 0);
    CHECK(v.notify[0].level == 1u);
    CHECK(v.notify[0].sent_ts == sent_ts);
    CHECK((v.notify[0].channel_mask & WD_ESC_CHANNEL_CALL) == 0u);
    CHECK(v.notify[1].level == 2u);
    CHECK(v.notify[1].sent_ts == sent_ts + 121u);
    CHECK((v.notify[1].channel_mask & WD_ESC_CHANNEL_CALL) != 0u);
    /* 收紧语义的链上铁证：L2 持续帧门限更低——同样 10 帧的严重度，
     * L1 时代不够格（需要 >=20），L2 时代已触发（>=8） */
    CHECK(v.notify[1].notify_seq == 2u);
}

int main(void)
{
    printf("=== N1 测试：升级阶梯 ===\n");
    test_default_table();
    test_evaluate();
    test_ack_overdue();
    test_roundtrip();
    test_rejects();
    test_end_to_end();
    test_escalation_path();
    printf("=== 结果: %d checks, %d failures ===\n", g_checks, g_failures);
    return (g_failures == 0) ? 0 : 1;
}
