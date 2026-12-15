/*
 * wd_escalate.h - 升级阶梯（N1）
 *
 * 职责：判决核输出异常时的分级处置——「通知 / 呼叫执行器」两级动作 +
 *       逐级收紧的判据表 + 通知日志格式（通知了谁 / 何时 / 是否应答）。
 *
 * 上游：doc/🟠-decision/01-开发计划.md N1 原文：
 *   「升级阶梯：通知 / 呼叫执行器 + 逐级收紧的判据表 + 通知日志格式
 *     （通知了谁 / 何时 / 是否应答）」
 *   现实先例：扬州蓝→黄→橙→红分级调度。纪律：每级动作必须入链。
 *
 * 分层（为什么本模块不住链）：
 *   wd_escalate 是纯逻辑 + 纯线格式模块——判据表、求值、通知/应答
 *   负载的序列化。它不知道见证链的存在（不依赖 wd_dwregion），
 *   「入链」由调用方完成：本模块产出的负载经 wd_record 包装为
 *   NOTIFY 记录，再由调用方 append/sync 住进直写区。分层的理由：
 *   判据表会随临床调参演进，链格式不能跟着动；负载格式定了就冻结
 *   （向后兼容靠版本），两者生命周期不同，硬耦合会让调参碰链。
 *
 * 逐级收紧语义（默认表，L2 相对 L1）：
 *   - min_alarm 更高（2 > 1）：只有更严重的判决才够格进高级；
 *   - below_frames 门限更低（8 < 20）：同样严重时，高级等更少持续
 *     帧就触发——「越严重，越不需要等」；
 *   - ack_timeout_s 更短（60 < 120）：越严重，等应答的耐心越少，
 *     更快沿超时路径继续升级；
 *   - channel_mask 更多（+CALL）：越严重，动用越重的通道。
 *
 * 通知日志三问（线格式回答）：
 *   通知了谁 → target_hash（对象哈希；明文身份不入链，隐私纪律：
 *     链上只有可关联不可反推的标识，家属/运维实名留在链外系统）；
 *   何时     → sent_ts；
 *   是否应答 → 应答是【新记录】（append-only 友好），不是改旧记录：
 *     记录 flags 置 WD_NOTIFY_FLAG_ACK 区分，配对键 = notify_seq。
 *
 * 阶段：S1-N1（依赖 wd_types.h；线格式纪律同 wd_record：偏移写死、
 *       不出现 float、不依赖结构体填充/ABI）
 */

#ifndef WD_ESCALATE_H
#define WD_ESCALATE_H

#include <stddef.h>
#include <stdint.h>

#include "wd_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---- 通知通道位（channel_mask / ack method 同域） ---- */
#define WD_ESC_CHANNEL_APP  0x01u /* App 推送（最轻，默认首选）         */
#define WD_ESC_CHANNEL_SMS  0x02u /* 短信（App 不在线时兜底）           */
#define WD_ESC_CHANNEL_CALL 0x04u /* 电话呼叫执行器（最重，仅高级）     */

/* ---- 应答方式（与通道位同域复用：经哪个通道应答的） ---- */
#define WD_ESC_ACK_METHOD_APP  ((uint16_t)WD_ESC_CHANNEL_APP)
#define WD_ESC_ACK_METHOD_SMS  ((uint16_t)WD_ESC_CHANNEL_SMS)
#define WD_ESC_ACK_METHOD_CALL ((uint16_t)WD_ESC_CHANNEL_CALL)

/* 记录 flags 位（归属 wd_record_t.flags）：本条 NOTIFY 记录的负载是
 * 应答而非通知。应答不修改原通知记录——append-only 纪律：历史写了
 * 就是写了，事后状态用新记录表达，配对键 notify_seq 关联。 */
#define WD_NOTIFY_FLAG_ACK 0x01u

/* 判据表一级（阶梯的一档）。level 0 保留为「不升级」终结态，业务级
 * 从 1 起递增。 */
typedef struct {
    uint8_t  level;        /* 级号（1..N；0 = 不升级，不出现在表中）  */
    uint8_t  min_alarm;    /* 触发所需 alarm_level 下限（0/1/2）      */
    uint16_t below_frames; /* 触发所需 below_frames 门限（持续帧数） */
    uint8_t  channel_mask; /* 本级动用的通道：WD_ESC_CHANNEL_* 位或   */
    uint32_t ack_timeout_s;/* 应答超时（秒）；0 = 本级不等应答        */
} wd_esc_step_t;

/* 默认判据表（逐级收紧；临床调参可整体替换，格式不变）。
 * 返回级数（表内条目数），表内容经 table 出参返回（静态常量）。
 * 索引约定：table[0] 为最低业务级。
 * ⚠️ 自定义表的 below_frames 有物理上界：判决核到 release_frames(默认 10)
 *    就解除清零，故 >9 永不可达；高级别还受积分衰减约束（见 wd_escalate.c
 *    头注释 ①②）。默认表取 L1=6 帧 / L2=3 帧。 */
size_t wd_esc_default_table(const wd_esc_step_t **table);

/* 求值：在判据表中取满足
 *     alarm_level >= step.min_alarm && below_frames >= step.below_frames
 * 的最高 level 级；无匹配 → 0 级（不升级，out_step 清零后返回 OK）。
 * 表乱序不影响结果（取匹配集中 level 最大者，语义与数组顺序解耦）。
 * table 为 NULL 且 table_len > 0 → INVALID_ARG；out_step 可空。 */
wd_status_t wd_esc_evaluate(const wd_esc_step_t *table, size_t table_len,
                            uint8_t alarm_level, uint16_t below_frames,
                            wd_esc_step_t *out_step);

/* 时间维度升级：通知发出后等待应答，超过本级 ack_timeout_s 视为失联，
 * 应沿升级路径继续（更重的级/通道）。返回 1 = 已超时应升级。
 * 语义细节：
 *   - ack_timeout_s == 0：本级不等应答，永不超时（返回 0）；
 *   - now_ts < sent_ts（时钟回退/未同步）：保守判未超时（0），不拿
 *     倒退的时钟制造误升级——宁可慢一级，不可错一级；
 *   - uint32 秒差在「真回绕」与「时钟回退」两种情形下同表现为
 *     now < sent，不可区分，统一按保守口径处理（136 年量级回绕在
 *     本产品寿命内不出现，回退才是现实风险）。 */
int wd_esc_ack_overdue(uint32_t sent_ts, uint32_t ack_timeout_s,
                       uint32_t now_ts);

/* ---- 通知日志负载（作为 NOTIFY 记录的 payload 住链） ---- */
/* 定长 44B：
 *   [0,4)   notify_seq   通知序号（全局单调，独立于链 seq；配对键）
 *   [4,5)   level        触发级（判据表 level，1..N）
 *   [5,6)   channel_mask 实际发出的通道位
 *   [6,8)   reserved     0
 *   [8,40)  target_hash  通知对象哈希（WD_HASH_LEN 全宽，与链哈希同族）
 *   [40,44) sent_ts      发出时间（秒；clock_trust 由记录头表达）
 * 偏移由 build/parse 内 OFF_* 宏写死，_Static_assert 锁定总数。 */
#define WD_ESC_NOTIFY_SIZE 44u

typedef struct {
    uint32_t notify_seq;
    uint8_t  level;
    uint8_t  channel_mask;
    uint8_t  target_hash[WD_HASH_LEN];
    uint32_t sent_ts;
} wd_esc_notify_t;

/* ---- 应答负载（作为 NOTIFY + WD_NOTIFY_FLAG_ACK 记录的 payload） ---- */
/* 定长 44B：
 *   [0,4)   notify_seq  被应答的通知序号（配对键，回指通知记录）
 *   [4,8)   acked_ts    应答时间（秒）
 *   [8,40)  ack_by_hash 应答人哈希（WD_HASH_LEN 全宽）
 *   [40,42) method      应答方式：WD_ESC_ACK_METHOD_*
 *   [42,44) reserved    0
 */
#define WD_ESC_ACK_SIZE 44u

typedef struct {
    uint32_t notify_seq;
    uint32_t acked_ts;
    uint8_t  ack_by_hash[WD_HASH_LEN];
    uint16_t method;
} wd_esc_ack_t;

/* 负载序列化/解析（定长线格式，无自带 CRC——负载住在记录里，完整性
 * 由记录 CRC + 帧 CRC 双层保护， escalate 不重复造第三层）。
 * build 出参 out_len 可空；parse 的 buf_len 必须精确等于定长尺寸
 * （多退少补皆拒载：定长格式没有「截断的负载」这种合法状态）。 */
wd_status_t wd_esc_notify_build(const wd_esc_notify_t *n, uint8_t *out,
                                size_t out_size, size_t *out_len);
wd_status_t wd_esc_notify_parse(const uint8_t *buf, size_t buf_len,
                                wd_esc_notify_t *n);
wd_status_t wd_esc_ack_build(const wd_esc_ack_t *a, uint8_t *out,
                             size_t out_size, size_t *out_len);
wd_status_t wd_esc_ack_parse(const uint8_t *buf, size_t buf_len,
                             wd_esc_ack_t *a);

#ifdef __cplusplus
}
#endif

#endif /* WD_ESCALATE_H */
