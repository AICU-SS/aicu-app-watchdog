/*
 * wd_session.c - 见证会话（S1 集成层）
 *
 * 状态: 已实现（x86 测试见 html/x86-emu/test_s1_session.c）
 * 计划: doc/🟠-decision/01-开发计划.md S1 验收（集成路径）
 *
 * 组合而非继承：vbus（写总线）+ escalate（判据表与负载）+ record
 * （线格式）+ traj（轨迹段）。本模块只定义「什么时刻发什么记录」
 * 的政策，不重复造任何格式。
 *
 * 关键口径（测试锁定）：
 *   - 沿迹去重：ALARM 记录只在等级跃迁时发射（含首条基线）——
 *     链上沿迹是跃迁序列，逐样本状态在 TELEMETRY 记录里；
 *   - 升级计时门：超时不是升级的触发器，是计时门——升级仍以判据
 *     表满足为前提（pending 中 evaluate 出更高级 + 已超时才升级）；
 *     未超时不抢跑，不降级已发出的通知（等它的应答）；
 *   - 状态跟随成功：seal/sync 失败的记录，其运行态（沿迹/升级/
 *     待应答）不推进——没住链等于没发生；
 *   - notify_seq = 将住入的链 seq：全局单调、抗重启、配对键可直
 *     接定位帧位（见头注释编号政策）。
 */

#include "wd_session.h"

#include <string.h>

#include "wd_record.h"   /* wd_record_build/线格式（记录组装的唯一下游） */

/* -------------------------------------------------------------------------
 * 内部 helpers
 * ---------------------------------------------------------------------- */

/* hr 不用 ×100（原值次/分），自备饱和——float 直转 int16 越界是 UB，
 * 必须先钳后转。截断取整口径同 wd_record_fixed16（测试锁定）。 */
static int16_t clamp_i16(float v)
{
    if (v >= 32767.0f) {
        return (int16_t)32767;
    }
    if (v <= -32768.0f) {
        return (int16_t)(-32768);
    }
    return (int16_t)v;
}

/* 填记录定长（magic/version/crc 由 wd_record_build 重算，不填）。
 * field 可空 = 零快照（ACK 记录可选不带；TELEMETRY/ALARM/NOTIFY
 * 由 update 保证非空）。attrib_result 由会话按判决等级填（与
 * alarm_level 同域）；basis/time/tokens 由调用方事后补（ACK 不补）。 */
static wd_status_t snapshot_fill(wd_record_t *rec, uint32_t type, uint8_t flags,
                                 uint32_t ts, uint8_t clock_trust,
                                 const wd_physic_field_t *field)
{
    if (clock_trust > (uint8_t)WD_CLOCK_SYNCED) {
        return WD_ERR_INVALID_ARG; /* 三态之外不猜（build 也会拒，早拒早报） */
    }
    memset(rec, 0, sizeof(*rec));
    rec->type   = type;
    rec->flags  = flags;
    rec->ts     = ts;
    rec->clock_trust = clock_trust;
    if (field != NULL) {
        rec->hr             = clamp_i16(field->phi);
        rec->dot1_x100      = wd_record_fixed16(field->dot1);
        rec->dot2_x100      = wd_record_fixed16(field->dot2);
        rec->threshold_x100 = wd_record_fixed16(field->threshold);
        rec->integral_x100  = wd_record_fixed32(field->integral);
        rec->below_frames   = field->below_frames;
        rec->alarm_level    = field->alarm_level;
        rec->attrib_result  = field->alarm_level; /* 结果与判决等级同域 */
    }
    return WD_OK;
}

/* 封印一条记录：build → seal → sync（三步一体，调用方无从忘记 sync）。
 * 栈缓冲按记录上限定（56+900=956B；ESP32 loop 任务栈 8KB 量级可容）。
 * 只有 seal+sync 都成功才计入 sealed_total——未提交 = 未发生。 */
static wd_status_t seal_record(wd_session_t *s, uint32_t ts,
                               const wd_record_t *rec, const void *payload,
                               size_t payload_len)
{
    uint8_t buf[WD_RECORD_HEAD_SIZE + WD_RECORD_MAX_PAYLOAD];
    size_t olen = 0;
    wd_status_t st;

    if (s->vbus.init_error != WD_OK) {
        return s->vbus.init_error; /* 锁死态：所有写入原样返错 */
    }
    st = wd_record_build(rec, payload, payload_len, buf, sizeof(buf), &olen);
    if (st != WD_OK) {
        return st;
    }
    st = wd_vbus_seal(&s->vbus, ts, buf, olen);
    if (st != WD_OK) {
        return st; /* DEGRADED / IO / NO_SPACE：帧可能没落，状态不推进 */
    }
    st = wd_vbus_sync(&s->vbus); /* 锚点提交 = 记录持久化 */
    if (st != WD_OK) {
        return st; /* 帧落了盘但未提交：重启后按污染丢弃，调用方见错 */
    }
    s->sealed_total++;
    return WD_OK;
}

static int hash_is_zero(const uint8_t h[WD_HASH_LEN])
{
    size_t i;

    for (i = 0; i < WD_HASH_LEN; i++) {
        if (h[i] != 0u) {
            return 0;
        }
    }
    return 1;
}

/* 发一条通知（NOTIFY 记录）并推进升级运行态。
 * 顺序固定：先 build+seal，成功后才动 pending/esc_level——通知没
 * 住链等于没发，不能制造「链上无据可查的已发通知」。 */
static wd_status_t emit_notify(wd_session_t *s, const wd_session_in_t *in,
                               const wd_esc_step_t *step)
{
    const uint8_t *target;
    wd_esc_notify_t n;
    wd_record_t rec;
    uint8_t pl[WD_ESC_NOTIFY_SIZE];
    size_t plen = 0;
    wd_status_t st;

    if (step->level == 0u || step->level > WD_SESSION_MAX_LEVEL) {
        return WD_ERR_INVALID_ARG;
    }
    target = s->target_hash[step->level - 1u];
    if (hash_is_zero(target)) {
        /* 「通知了谁」必须可回答——没设目标的级不许触发通知 */
        return WD_ERR_INVALID_ARG;
    }

    memset(&n, 0, sizeof(n));
    n.notify_seq   = s->vbus.reg.chain.seq + 1u; /* 将住入的链 seq */
    n.level        = step->level;
    n.channel_mask = step->channel_mask;
    memcpy(n.target_hash, target, WD_HASH_LEN);
    n.sent_ts      = in->ts;

    st = wd_esc_notify_build(&n, pl, sizeof(pl), &plen);
    if (st != WD_OK) {
        return st;
    }
    st = snapshot_fill(&rec, WD_REC_TYPE_NOTIFY, 0u, in->ts, in->clock_trust,
                       in->field);
    if (st != WD_OK) {
        return st;
    }
    rec.attrib_basis    = in->attrib_basis;
    rec.attrib_time_ms  = in->attrib_time_ms;
    rec.attrib_tokens   = in->attrib_tokens;

    st = seal_record(s, in->ts, &rec, pl, plen);
    if (st != WD_OK) {
        return st;
    }
    s->esc_level        = step->level;
    s->pending_seq      = n.notify_seq;
    s->pending_sent_ts  = in->ts;
    s->pending_timeout_s = step->ack_timeout_s;
    s->n_notify++;
    return WD_OK;
}

/* ALARM 沿迹：等级跃迁（含首条基线）才发射；重复等级直接返回。 */
static wd_status_t emit_alarm_edge(wd_session_t *s, const wd_session_in_t *in)
{
    wd_record_t rec;
    wd_status_t st;

    if (s->has_alarm_baseline &&
        in->field->alarm_level == s->last_alarm_level) {
        return WD_OK; /* 沿迹去重：链上沿迹 = 跃迁序列 */
    }
    st = snapshot_fill(&rec, WD_REC_TYPE_ALARM, 0u, in->ts, in->clock_trust,
                       in->field);
    if (st != WD_OK) {
        return st;
    }
    rec.attrib_basis   = in->attrib_basis;
    rec.attrib_time_ms = in->attrib_time_ms;
    rec.attrib_tokens  = in->attrib_tokens;

    st = seal_record(s, in->ts, &rec, NULL, 0);
    if (st != WD_OK) {
        return st;
    }
    s->last_alarm_level  = in->field->alarm_level;
    s->has_alarm_baseline = 1;
    s->n_alarm++;
    return WD_OK;
}

/* -------------------------------------------------------------------------
 * 接口实现
 * ---------------------------------------------------------------------- */

wd_status_t wd_session_init(wd_session_t *s, const wd_media_t *bulk,
                            uint32_t base, uint32_t limit,
                            const wd_small_media_t *anchor_media)
{
    const wd_esc_step_t *tbl = NULL;
    wd_status_t st;

    if (s == NULL) {
        return WD_ERR_INVALID_ARG;
    }
    memset(s, 0, sizeof(*s));
    /* 缺省判据表（静态常量，随取随用） */
    s->esc_table_len = wd_esc_default_table(&tbl);
    s->esc_table = tbl;

    st = wd_vbus_init(&s->vbus, bulk, base, limit, anchor_media);
    /* 错误码透出：CHAIN_BROKEN = 提交区证损，锁死（之后所有写入原样
     * 返错，reclaim 也拒——断链是取证对象）；扫描降级返 OK 但
     * read_only=1（get_info 可观察，写入返 DEGRADED，reclaim 自愈）。 */
    return st;
}

wd_status_t wd_session_set_esc_table(wd_session_t *s,
                                     const wd_esc_step_t *table, size_t len)
{
    const wd_esc_step_t *tbl = NULL;

    if (s == NULL) {
        return WD_ERR_INVALID_ARG;
    }
    if (table == NULL) {
        if (len != 0u) {
            return WD_ERR_INVALID_ARG; /* 空表不是配置，是漏传 */
        }
        s->esc_table_len = wd_esc_default_table(&tbl);
        s->esc_table = tbl;
        return WD_OK;
    }
    if (len == 0u) {
        return WD_ERR_INVALID_ARG;
    }
    s->esc_table = table;
    s->esc_table_len = len;
    return WD_OK;
}

wd_status_t wd_session_set_target(wd_session_t *s, uint8_t level,
                                  const uint8_t hash[WD_HASH_LEN])
{
    if (s == NULL || hash == NULL) {
        return WD_ERR_INVALID_ARG;
    }
    if (level == 0u || level > WD_SESSION_MAX_LEVEL) {
        return WD_ERR_INVALID_ARG;
    }
    memcpy(s->target_hash[level - 1u], hash, WD_HASH_LEN);
    return WD_OK;
}

wd_status_t wd_session_update(wd_session_t *s, const wd_session_in_t *in,
                              wd_session_out_t *out)
{
    wd_esc_step_t step;
    uint32_t alarm_before;
    wd_status_t st;

    if (s == NULL || in == NULL || in->field == NULL) {
        return WD_ERR_INVALID_ARG;
    }
    if (in->clock_trust > (uint8_t)WD_CLOCK_SYNCED) {
        return WD_ERR_INVALID_ARG;
    }
    if (in->traj == NULL && in->traj_n > 0u) {
        return WD_ERR_INVALID_ARG; /* 说有点数又不给数组 */
    }
    if (in->traj_n > WD_TRAJ_MAX_POINTS) {
        return WD_ERR_INVALID_ARG; /* 轨迹段上限（build 同口径，早拒） */
    }
    if (s->vbus.init_error != WD_OK) {
        return s->vbus.init_error;
    }
    if (out != NULL) {
        memset(out, 0, sizeof(*out));
    }

    /* ① TELEMETRY：判决核快照 + 轨迹点 */
    if (in->traj != NULL && in->traj_n > 0u) {
        uint8_t tbuf[WD_TRAJ_HEAD_SIZE +
                     WD_TRAJ_MAX_POINTS * WD_TRAJ_POINT_SIZE];
        size_t tlen = 0;
        wd_record_t rec;

        st = wd_traj_build(in->traj, in->traj_n, tbuf, sizeof(tbuf), &tlen);
        if (st != WD_OK) {
            return st;
        }
        st = snapshot_fill(&rec, WD_REC_TYPE_TELEMETRY, 0u, in->ts,
                           in->clock_trust, in->field);
        if (st != WD_OK) {
            return st;
        }
        rec.attrib_basis   = in->attrib_basis;
        rec.attrib_time_ms = in->attrib_time_ms;
        rec.attrib_tokens  = in->attrib_tokens;

        st = seal_record(s, in->ts, &rec, tbuf, tlen);
        if (st != WD_OK) {
            return st;
        }
        s->n_telemetry++;
        if (out != NULL) {
            out->telemetry_sealed = 1;
        }
    }

    /* ② ALARM 沿迹（去重后发射） */
    alarm_before = s->n_alarm;
    st = emit_alarm_edge(s, in);
    if (st != WD_OK) {
        return st;
    }
    if (out != NULL && s->n_alarm != alarm_before) {
        out->alarm_sealed = 1;
    }

    /* ③ 升级阶梯推进 */
    st = wd_esc_evaluate(s->esc_table, s->esc_table_len,
                         in->field->alarm_level, in->field->below_frames,
                         &step);
    if (st != WD_OK) {
        return st;
    }
    if (step.level == 0u) {
        /* 不升级 = 解除：清升级运行态（沿迹的解除已由 ALARM 记录表达，
         * 此处不发记录——同一事实不造两种表示） */
        s->esc_level = 0u;
        s->pending_seq = 0u;
        return WD_OK;
    }
    if (s->pending_seq != 0u) {
        /* 有待应答：仅在「更严重 + 本级已超时」时升级。
         * 超时是计时门不是触发器——升级仍以判据表满足为前提；
         * 未超时不抢跑；不降级已发出的通知（等它的应答）。 */
        if (step.level > s->esc_level &&
            wd_esc_ack_overdue(s->pending_sent_ts, s->pending_timeout_s,
                               in->ts) == 1) {
            st = emit_notify(s, in, &step);
            if (st != WD_OK) {
                return st;
            }
            if (out != NULL) {
                out->notify_level = step.level;
                out->notify_channels = step.channel_mask;
            }
        }
        return WD_OK;
    }
    if (step.level > s->esc_level) {
        /* 无待应答：仅当判据表给出比当前更重（或新发作）的级时通知。
         * 已应答过的同级不重发——重复通知是对家属的骚扰。 */
        st = emit_notify(s, in, &step);
        if (st != WD_OK) {
            return st;
        }
        if (out != NULL) {
            out->notify_level = step.level;
            out->notify_channels = step.channel_mask;
        }
    }
    return WD_OK;
}

wd_status_t wd_session_ack(wd_session_t *s, uint32_t ts, uint8_t clock_trust,
                           const uint8_t ack_by_hash[WD_HASH_LEN],
                           uint16_t method, const wd_physic_field_t *field)
{
    wd_esc_ack_t a;
    wd_record_t rec;
    uint8_t pl[WD_ESC_ACK_SIZE];
    size_t plen = 0;
    wd_status_t st;

    if (s == NULL || ack_by_hash == NULL) {
        return WD_ERR_INVALID_ARG;
    }
    if (clock_trust > (uint8_t)WD_CLOCK_SYNCED) {
        return WD_ERR_INVALID_ARG;
    }
    if (s->pending_seq == 0u) {
        /* 应答必须挂在一封已发出且未应答的通知上——无依无据的应答
         * 是伪造的责任事实（已知边界：条件解除后迟到的应答无法配对，
         * 真实产品由 App 端带 notify_seq 应答，见头注释/S3） */
        return WD_ERR_INVALID_ARG;
    }
    if (s->vbus.init_error != WD_OK) {
        return s->vbus.init_error;
    }

    memset(&a, 0, sizeof(a));
    a.notify_seq = s->pending_seq; /* 配对键回指待应答通知 */
    a.acked_ts   = ts;
    memcpy(a.ack_by_hash, ack_by_hash, WD_HASH_LEN);
    a.method     = method;

    st = wd_esc_ack_build(&a, pl, sizeof(pl), &plen);
    if (st != WD_OK) {
        return st; /* method 含未知位等由 build 拒载 */
    }
    st = snapshot_fill(&rec, WD_REC_TYPE_NOTIFY, WD_NOTIFY_FLAG_ACK, ts,
                       clock_trust, field);
    if (st != WD_OK) {
        return st;
    }
    /* ACK 记录不携带算力归因——应答不是一次计算（零值即诚实） */

    st = seal_record(s, ts, &rec, pl, plen);
    if (st != WD_OK) {
        return st;
    }
    s->pending_seq = 0u; /* 已应答；esc_level 保留在案（更严重才再通知） */
    s->n_ack++;
    return WD_OK;
}

wd_status_t wd_session_reclaim(wd_session_t *s, uint32_t upto_seq)
{
    if (s == NULL) {
        return WD_ERR_INVALID_ARG;
    }
    return wd_vbus_reclaim(&s->vbus, upto_seq);
}

void wd_session_get_info(const wd_session_t *s, wd_session_info_t *out)
{
    if (s == NULL || out == NULL) {
        return;
    }
    memset(out, 0, sizeof(*out));
    out->head_seq           = s->vbus.reg.chain.seq;
    out->read_only          = s->vbus.read_only;
    out->esc_level          = s->esc_level;
    out->pending_notify_seq = s->pending_seq;
    out->sealed_total       = s->sealed_total;
    out->n_telemetry        = s->n_telemetry;
    out->n_alarm            = s->n_alarm;
    out->n_notify           = s->n_notify;
    out->n_ack              = s->n_ack;
}
