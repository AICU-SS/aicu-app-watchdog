/*
 * wd_session.h - 见证会话（S1 集成层）
 *
 * 职责：设备运行期的【唯一住链路径】。把「样本快照 + 时钟可信度 +
 *       升级阶梯」组装成记录，经虚拟总线封印——.ino 只喂输入，不碰链。
 *
 * 为什么有这一层（N1 分层设计的调用方落地）：
 *   wd_escalate 头注释写明「住链由调用方经 wd_record + wd_dwregion
 *   完成」——调用方就是本模块。没有它，链上记录的组装政策（哪些
 *   样本成为记录、沿迹怎么去重、升级阶梯怎么推进、应答怎么配对）
 *   只能住在 .ino 里：不可测、不可回归、与设备 API 纠缠。本层把
 *   政策收进 firmware/（x86 可测），.ino 退化为介质适配 + 喂数据
 *   的薄胶水层。
 *
 * 记录发射政策（本模块定义的语义，测试锁定）：
 *   - 每个进入判决核的新样本 → 一条 TELEMETRY 记录（判决核全字段
 *     快照 + 轨迹点负载）；
 *   - 判决等级跃迁（含首条基线）→ 一条 ALARM 记录——重复等级不
 *     重复发射（沿迹去重：链上沿迹 = 跃迁序列，不是采样序列；
 *     逐样本状态在 TELEMETRY 记录里）；
 *   - 升级阶梯 evaluate 出更高级别 → 一条 NOTIFY 记录（N1 负载）；
 *     应答 → 一条 NOTIFY+ACK 记录（append-only 新记录，配对键
 *     notify_seq）；
 *   - 每条记录 seal 后【立即 sync】（锚点提交 = 记录持久化）——
 *     1Hz 节律下每次提交成本可接受；「先封印后落盘」不拆成两步
 *     暴露给调用方，杜绝忘记 sync 的整段假持久。
 *
 * notify_seq 编号政策：取「本条 NOTIFY 记录将要住入的链 seq」。
 *   链 seq 全局单调、掉电恢复自锚点、天然抗重启——通知序号因此
 *   不可能在重启后与历史通知撞号（配对键歧义 = 责任划分事故）；
 *   附带好处：应答记录的 notify_seq 可直接定位链上帧位。格式层
 *   仍与链解耦（wd_escalate 只序列化一个数字，不关心它来自哪里）。
 *
 * 升级阶梯运行态（esc_level / pending）【不跨重启】：
 *   重启后从零开始。有意的保守边界：重启本身是异常事件，「是否
 *   在等应答」从链尾恢复需要全链扫描 + 与真实应答通道对账，属
 *   S3 范围；原型口径 = 重启后条件仍满足则重新通知（漏通知致命
 *   > 重复通知可容忍）。历史通知/应答全部在链上可查。
 *
 * 时钟可信度：由调用方经 wd_session_clock_trust() 从 wd_time 推导。
 *   样本时刻的时间戳都是外推值——诚实标 EXTRAPOLATED；SYNCED
 *   保留给「直接取自同步瞬间」的记录（如同步事件本身住链）。
 *   时间不可信时调用方传 ts=0（无时间戳；链上 seq 仍是顺序真相源，
 *   clock_trust=UNTRUSTED 明说「此时间不可信」）。
 *
 * 归因字段分工：attrib_result（结果）由会话按判决等级填写（与
 *   alarm_level 同域）；attrib_basis/time_ms/tokens 由调用方经
 *   wd_session_in_t 提供（TELEMETRY/ALARM/NOTIFY 记录携带；ACK
 *   记录不携带——应答不是一次计算）。
 *
 * 线程安全：否。所有调用只在设备主循环任务发起（BLE 通知回调
 *   不碰会话——它只解析置标志）。
 *
 * 阶段：S1 集成（依赖 wd_vbus / wd_record / wd_escalate / wd_handover
 *       轨迹段 / wd_physic 判决场 / wd_time 可信度映射）
 * 上游：docs/开发计划-AI具身见证链.md S1 验收——「连续写入 N 条后
 *       断电，重启后链式哈希校验通过」正是本模块铺的集成路径
 */
#ifndef WD_SESSION_H
#define WD_SESSION_H

#include <stddef.h>
#include <stdint.h>

#include "wd_types.h"
#include "wd_record.h"   /* wd_record_t/线格式常量；WD_CLOCK_* 可信度枚举  */
#include "wd_vbus.h"      /* wd_vbus_t：写入总线（封装 dwregion+anchor） */
#include "wd_escalate.h"  /* wd_esc_step_t：判据表；通知/应答负载      */
#include "wd_handover.h"  /* wd_traj_point_t：轨迹点（TELEMETRY 负载）  */
#include "wd_physic.h"    /* wd_physic_field_t：判决核快照来源          */
#include "wd_time.h"      /* wd_session_clock_trust 内联映射            */

#ifdef __cplusplus
extern "C" {
#endif

/* 通知对象表容量：默认判据表 2 级；8 级留足临床扩充（级号 1..8） */
#define WD_SESSION_MAX_LEVEL 8u

/* -------------------------------------------------------------------------
 * 单次更新的输入（.ino 每个新鲜样本填一次；三类记录发射共用）
 * ---------------------------------------------------------------------- */
typedef struct {
    uint32_t ts;                     /* 记录时间（秒；不可信时传 0）       */
    uint8_t  clock_trust;            /* wd_clock_trust_t                   */
    uint32_t attrib_basis;           /* 决策依据：WD_ATTRIB_BASIS_* 位或   */
    uint32_t attrib_time_ms;         /* 算力归因：本次判决计算耗时（毫秒） */
    uint32_t attrib_tokens;          /* 算力归因：词元量（规则判决 = 0）   */
    const wd_physic_field_t *field;  /* 判决核快照（必填，非空）           */
    const wd_traj_point_t  *traj;    /* 本样本轨迹点（可空 = 不记轨迹）    */
    size_t   traj_n;                 /* 轨迹点数（traj_n>0 时 traj 必非空）*/
} wd_session_in_t;

/* -------------------------------------------------------------------------
 * 单次更新的输出（通知发射时驱动执行器：.ino 据此短/呼叫）
 * ---------------------------------------------------------------------- */
typedef struct {
    int     telemetry_sealed;   /* 1 = TELEMETRY 记录已住链               */
    int     alarm_sealed;       /* 1 = 等级跃迁，ALARM 记录已住链         */
    uint8_t notify_level;       /* 本次发出的通知级；0 = 未发通知         */
    uint8_t notify_channels;    /* 发出的通道位（notify_level!=0 时有效） */
} wd_session_out_t;

/* -------------------------------------------------------------------------
 * 会话状态
 * ---------------------------------------------------------------------- */
typedef struct {
    wd_vbus_t vbus;             /* 写入总线（本会话独占）                 */
    const wd_esc_step_t *esc_table;     /* 判据表（缺省内置默认表）      */
    size_t   esc_table_len;
    uint8_t  target_hash[WD_SESSION_MAX_LEVEL][WD_HASH_LEN]; /* 各级通知对象 */

    /* 升级阶梯运行态（不跨重启，见头注释边界） */
    uint8_t  esc_level;         /* 当前所处级；0 = 未升级                 */
    uint32_t pending_seq;       /* 待应答通知的 notify_seq；0 = 无        */
    uint32_t pending_sent_ts;   /* 待应答通知的发出时刻                   */
    uint32_t pending_timeout_s; /* 待应答通知的本级超时（升级计时门）     */

    /* ALARM 沿迹（去重：链上沿迹 = 跃迁序列） */
    uint8_t  last_alarm_level;
    int      has_alarm_baseline; /* 首条基线已记？                        */

    /* 统计（STATUS / 诊断） */
    uint32_t sealed_total;
    uint32_t n_telemetry;
    uint32_t n_alarm;
    uint32_t n_notify;
    uint32_t n_ack;
} wd_session_t;

typedef struct {
    uint32_t head_seq;           /* 已封印的最大 seq（下一条 = head_seq+1）*/
    int      read_only;          /* 1 = 降级只读（写入被拒）               */
    uint8_t  esc_level;          /* 当前升级级                             */
    uint32_t pending_notify_seq; /* 待应答通知 seq；0 = 无                 */
    uint32_t sealed_total;
    uint32_t n_telemetry;
    uint32_t n_alarm;
    uint32_t n_notify;
    uint32_t n_ack;
} wd_session_info_t;

/* -------------------------------------------------------------------------
 * 接口
 * ---------------------------------------------------------------------- */

/* 开机：打开总线（锚点恢复 / 扫描降级 / 提交区损坏锁死——语义同
 * wd_vbus_init，错误码原样透出：CHAIN_BROKEN = 锁死，之后所有写入
 * 返回该错误；扫描降级不报错但 read_only=1，写入返 WD_ERR_DEGRADED，
 * 经 get_info 观察或 reclaim 自愈）。 */
wd_status_t wd_session_init(wd_session_t *s, const wd_media_t *bulk,
                            uint32_t base, uint32_t limit,
                            const wd_small_media_t *anchor_media);

/* 判据表注入（须在首个 update 前）：
 *   table == NULL 且 len == 0 → 恢复内置默认表；
 *   table == NULL 且 len > 0，或 table != NULL 且 len == 0 → 拒载
 *   （要调参见传非空表；要默认见上一行——不存在「空表」这种配置）。 */
wd_status_t wd_session_set_esc_table(wd_session_t *s,
                                     const wd_esc_step_t *table, size_t len);

/* 通知对象（各级一个，哈希由调用方从角色名经 wd_sha256 生成——
 * 明文身份不入链，隐私纪律同 N1）。level 1..WD_SESSION_MAX_LEVEL。
 * 未设置目标的级触发通知时拒载：「通知了谁」必须可回答。 */
wd_status_t wd_session_set_target(wd_session_t *s, uint8_t level,
                                  const uint8_t hash[WD_HASH_LEN]);

/* 每样本调用一次（新鲜样本进入判决核并 judge 之后）：
 *   ① TELEMETRY 记录（快照 + 轨迹点负载）；
 *   ② ALARM 沿迹（等级跃迁才发，含首条基线）；
 *   ③ 升级阶梯推进（evaluate → 超时升级 → NOTIFY 发射）。
 * out 可空。任一记录 seal/sync 失败 → 对应运行态不推进、错误码返回。 */
wd_status_t wd_session_update(wd_session_t *s, const wd_session_in_t *in,
                              wd_session_out_t *out);

/* 应答：append-only 新 NOTIFY 记录（flags=WD_NOTIFY_FLAG_ACK），
 * 配对当前待应答通知（pending_seq）。无待应答 / method 含未知位 /
 * ack_by_hash 为空 → WD_ERR_INVALID_ARG。
 * field 可空（可空 = ACK 记录不带判决核快照）。 */
wd_status_t wd_session_ack(wd_session_t *s, uint32_t ts, uint8_t clock_trust,
                           const uint8_t ack_by_hash[WD_HASH_LEN],
                           uint16_t method, const wd_physic_field_t *field);

/* 回收（运维命令）：降级自愈出口；语义同 wd_vbus_reclaim
 * （upto_seq >= 已写最大 seq；整区擦除后链头归零、序号不回退）。 */
wd_status_t wd_session_reclaim(wd_session_t *s, uint32_t upto_seq);

/* 状态查询（STATUS / 诊断）；s/out 任一为空时空操作 */
void wd_session_get_info(const wd_session_t *s, wd_session_info_t *out);

/* 时钟可信度映射（wd_time 三态 → 记录三态）：
 *   未同步 / 外推超期 → WD_CLOCK_UNTRUSTED；
 *   同步有效期内      → WD_CLOCK_EXTRAPOLATED。
 * 样本时刻的时间戳均为外推值，不借 SYNCED 之名。 */
static inline uint8_t wd_session_clock_trust(const wd_time_state_t *st,
                                             const wd_time_cfg_t *cfg,
                                             uint32_t now_ms)
{
    if (st == NULL || cfg == NULL) {
        return (uint8_t)WD_CLOCK_UNTRUSTED;
    }
    return (wd_time_sec_of_day(st, cfg, now_ms) < 0)
               ? (uint8_t)WD_CLOCK_UNTRUSTED
               : (uint8_t)WD_CLOCK_EXTRAPOLATED;
}

#ifdef __cplusplus
}
#endif

#endif /* WD_SESSION_H */
