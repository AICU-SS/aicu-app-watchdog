/*
 * wd_handover.h - 移交数据包（N2）
 *
 * 职责：把见证链上一段连续帧打成【可独立验真的移交数据包】，供团体
 *       标准要求的 15 秒四方推送（家属/急救/执行器/云）。
 *
 * 上游：doc/🟠-decision/01-开发计划.md N2 原文：
 *   「移交数据包格式（handover package）：心率轨迹 + RR + 判决核内部
 *     状态 + 激活时间线 + 通知日志 + 哈希」
 *   理由：团体标准 15 秒四方推送（D4）；EDR 数据项深度决定辩护能力（C6）。
 *
 * 六项数据项的承载方式（本模块只定「包」，不重复造内容格式）：
 *   心率轨迹 + RR      → 轨迹段（wd_traj_*，TELEMETRY 记录负载）；
 *   判决核内部状态     → ALARM 记录的定长字段（wd_record，N3）；
 *   通知日志           → NOTIFY 记录（wd_escalate 负载，N1）；
 *   激活时间线         → 无新格式：ALARM/NOTIFY/TELEMETRY 记录按 ts
 *                         排序即时间线——包原样携带，不发明第二种
 *                         表示（两种表示必然漂移）；
 *   哈希               → 包封印：first_prev_hash + last_hash（下）。
 *
 * 可独立验真（本模块的核心价值）：
 *   包 = 96B 定长头 + 帧区（整帧原样字节，从链上 read_raw_from 导出）。
 *   封印双锚：first_prev_hash = 帧区首帧的 prev_hash（证明这段链从
 *   链上一个真实位置截起，非凭空拼接）；last_hash = 重放帧区得出的
 *   末帧 self_hash（证明到此为止完整无缺）。verify 重放全帧区：
 *   逐帧 prev_hash 链接 + self_hash 重算比对 + 帧尾 CRC——抽条、
 *   换帧、改字节、截尾全部现形。**「包里看到的 = 链上写的」逐字节
 *   一致**（帧区不重新序列化），所以封印才对得准链上原位。
 *
 * 不做的事（边界）：
 *   - 不签名/不加密：真实性归哈希封印，机密性归传输层（TLS），
 *     授权结构（N6，谁能读）属 S3 wd_svcport，本层不碰；
 *   - 不做续传/分片：单包完整语义，丢包重推整包（15 秒窗口内
 *     帧量 < 包上限，分片是传输层的事）；
 *   - 不碰介质：帧区由调用方从 wd_dwregion 导出后喂入。
 *
 * 阶段：S1-N2（依赖 wd_types.h 帧线格式 + wd_crc32 + aicu_seal_chain_hash）
 */

#ifndef WD_HANDOVER_H
#define WD_HANDOVER_H

#include <stddef.h>
#include <stdint.h>

#include "wd_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* =========================================================================
 * 一、轨迹段（TELEMETRY 记录负载：心率 + RR）
 * ====================================================================== */
/* 轨迹点 8B：ts(4) + hr(2) + rr_ms(2)，全小端。
 *   hr    心率（次/分，int16 容负值给传感器异常码，同 wd_record）；
 *   rr_ms RR 间期（毫秒，uint16：0~65535 覆盖 0~65s，正常 600~1200；
 *         **0 = 本点无 RR**（丢峰/信号质量不足），与「RR=0ms」这种
 *         不存在的生理值区分不开也无所谓——接收方按缺失处理）。 */
#define WD_TRAJ_POINT_SIZE 8u

/* 段头 4B（点计数）+ 点序列；15s@1Hz = 15 点，100 点留足高频采样
 * （25Hz 短窗）与补传窗口余量。 */
#define WD_TRAJ_HEAD_SIZE 4u
#define WD_TRAJ_MAX_POINTS 100u

typedef struct {
    uint32_t ts;     /* 采样时间（秒）                    */
    int16_t  hr;     /* 心率（次/分）                     */
    uint16_t rr_ms;  /* RR 间期（毫秒；0 = 本点无 RR）    */
} wd_traj_point_t;

/* 序列化/解析轨迹段（定长线格式，无自带 CRC——住在记录里，完整性
 * 由记录 CRC + 帧 CRC 双层保护，同 wd_escalate 负载纪律）。
 * build 拒 count=0（空段入链浪费链位，写侧严）；parse 容忍 count=0
 * （读到即既有事实，读侧宽——不猜链上内容该死）。 */
wd_status_t wd_traj_build(const wd_traj_point_t *pts, size_t count,
                          uint8_t *out, size_t out_size, size_t *out_len);

/* count 为 in/out：入参 = pts 数组容量（点数），出参 = 实际解析点数。
 * 容量不足 → NO_SPACE；count 超 WD_TRAJ_MAX_POINTS → INVALID_ARG
 * （防恶意大计数越界读）；buf_len != 4 + count*8 → INVALID_ARG。 */
wd_status_t wd_traj_parse(const uint8_t *buf, size_t buf_len,
                          wd_traj_point_t *pts, size_t *count);

/* =========================================================================
 * 二、移交包（96B 定长头 + 帧区）
 * ====================================================================== */
#define WD_HANDOVER_MAGIC   0x57444800u /* 'W','D','H',0x00 */
#define WD_HANDOVER_VERSION 1u

/* 定长头 96B：
 *   [0,4)    magic          [4,8)    version
 *   [8,12)   seq_from       [12,16)  seq_to
 *   [16,20)  frame_count    [20,24)  created_ts（打包时间，秒）
 *   [24,28)  frames_len（帧区字节数）
 *   [28,60)  first_prev_hash（帧区首帧 prev_hash，截取点证明）
 *   [60,92)  last_hash（重放末帧 self_hash，完整性封印）
 *   [92,96)  crc32（覆盖 [0,92)）
 * 偏移由 build/verify 内 OFF_* 宏写死，_Static_assert 锁定总数。 */
#define WD_HANDOVER_HEAD_SIZE 96u

/* 包总字节上限（头 + 帧区）。15 秒 @1Hz 判决记录约 15-30 帧
 * （每帧 ≤ 184B 记录帧）≈ 5.5KB；16KB 上限覆盖高频采样窗口 +
 * 通知/应答帧，仍在窄带上行的秒级预算内。 */
#define WD_HANDOVER_MAX_PACKET 16384u

/* 验包通过后的包信息（出参，可空） */
typedef struct {
    uint32_t seq_from;
    uint32_t seq_to;
    uint32_t frame_count;
    uint32_t created_ts;
    uint8_t  first_prev_hash[WD_HASH_LEN];
    uint8_t  last_hash[WD_HASH_LEN];
} wd_handover_info_t;

/* 打包：frames 必须是从 wd_dwregion_read_raw_from 收集的连续整帧
 * 原样字节（seq_from 起、seq_to 止）。build 内部：
 *   - 逐帧解析校验（帧 magic / seq 连续 / len 合法 / 帧尾 CRC）；
 *   - 全帧区重放验链（prev_hash 链接 + self_hash 重算）；
 *   - 头写封印（first_prev_hash / last_hash 从帧区推导，不信任调用方）。
 * 返回后 out[0, out_len) 即成品包。 */
wd_status_t wd_handover_build(uint32_t seq_from, uint32_t seq_to,
                              uint32_t created_ts,
                              const uint8_t *frames, size_t frames_len,
                              uint8_t *out, size_t out_size, size_t *out_len);

/* 验包：magic/版本/头 CRC → 帧区长度一致性 → 与 build 相同的逐帧
 * 重放 → 封印双锚比对（包头声明值 vs 帧区推导值）。
 * 通过后 info/frames/frames_len 出参（均可空）回指包内视图像限。
 * 拒载口径：magic 错 → INVALID_ARG；版本不符 → VERSION_MISMATCH；
 * 头 CRC 失配/帧区被改/哈希链断/封印不符 → CHAIN_BROKEN。 */
wd_status_t wd_handover_verify(const uint8_t *pkg, size_t pkg_len,
                               wd_handover_info_t *info,
                               const uint8_t **frames, size_t *frames_len);

#ifdef __cplusplus
}
#endif

#endif /* WD_HANDOVER_H */
