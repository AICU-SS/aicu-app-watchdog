/*
 * wd_record.h - 见证记录格式（N3：算力归因字段入记录）
 *
 * 职责：定义「一条见证记录」的线格式——它是帧 payload 的应用层结构
 *       （帧管链与介质，记录管语义），也是 N2 移交数据包的组成单元。
 *
 * 记录内容（N1-N3 需求的并集，本模块只定格式不含业务）：
 *   1) 记录头：type（记录类型）+ clock_trust（时钟可信度三态，TD-3
 *      落地）+ ts；
 *   2) 判决核内部状态快照（N2 移交数据包必需，取证/年检要看判决
 *      当时的状态而不只是结论）；
 *   3) 算力归因四字段（N3 原文）：时间 / 决策依据 / 词元量 / 结果
 *      ——词元=结算单位（H1），信通院运营管理规范含合规审计（H3）；
 *   4) 变长负载：N1 通知日志（通知对象+应答）、N2 轨迹段等，len 前缀。
 *
 * 线格式纪律（同 wd_anchor）：显式序列化、偏移写死，不依赖结构体
 * 填充/ABI；换编译器/字长介质上字节布局不动。浮点一律定点化
 * （×100 整数）——线格式里不出现 float，杜绝 float ABI 与精度漂移。
 *
 * 阶段：S1-N3（依赖 wd_crc32；记录 CRC 保护记录自身完整性，使其被
 *       搬进移交数据包（N2）后仍可独立验真）
 * 上游：doc/🟠-decision/01-开发计划.md N1/N2/N3
 */

#ifndef WD_RECORD_H
#define WD_RECORD_H

#include <stddef.h>
#include <stdint.h>

#include "wd_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 记录魔数：'W','D','R',0x00（与帧/锚点同族，记录独立可识别） */
#define WD_RECORD_MAGIC 0x57445200u

/* 记录线格式版本（变更布局必须递增，旧版本拒绝解析） */
#define WD_RECORD_VERSION 1u

/* 定长部分字节数（不含变长负载）：
 *   [0,4)   magic        [4,8)   version
 *   [8,12)  payload_len  [12,16) type/clock_trust/flags/reserved 各 1B
 *   [16,20) ts           [20,22) hr            [22,24) dot1(x100)
 *   [24,26) dot2(x100)   [26,28) threshold(x100)
 *   [28,32) integral(x100)                   [32,34) below_frames
 *   [34,36) alarm_level/reserved 各 1B
 *   [36,40) attrib_time_ms  [40,44) attrib_basis
 *   [44,48) attrib_tokens   [48,52) attrib_result
 *   [52,56) crc32（覆盖 [0,52)）
 * 偏移由 build/parse 内的 OFF_* 宏写死，_Static_assert 锁定总数。 */
#define WD_RECORD_HEAD_SIZE 56u

/* ---- 记录类型（N1/N2/N3 各占其一；新类型只追加不改旧值） ---- */
#define WD_REC_TYPE_ALARM    1u  /* 判决核报警/状态快照记录           */
#define WD_REC_TYPE_NOTIFY   2u  /* 通知日志（N1：负载=通知对象+应答）*/
#define WD_REC_TYPE_TELEMETRY 3u /* 轨迹点（N2 移交包负载）           */

/* ---- 时钟可信度三态（TD-3 落地：证据链不得把不可信时间戳当可信）---- */
typedef enum {
    WD_CLOCK_UNTRUSTED   = 0, /* 未同步/外推超期：ts 仅供参考，不可信 */
    WD_CLOCK_EXTRAPOLATED = 1, /* 同步后外推：误差随距上次同步增长    */
    WD_CLOCK_SYNCED      = 2  /* NTP 同步窗口内                      */
} wd_clock_trust_t;

/* ---- 算力归因：决策依据位标志（哪些输入参与了本次判决） ---- */
#define WD_ATTRIB_BASIS_PPG   0x01u /* PPG 心率输入                     */
#define WD_ATTRIB_BASIS_TEMP  0x02u /* 温度模态输入（N4 预留）          */
#define WD_ATTRIB_BASIS_TIME  0x04u /* 可信时间输入                     */
#define WD_ATTRIB_BASIS_NIGHT 0x08u /* 夜间窗口输入                     */

/* ---- 算力归因：结果（与 alarm_level 同域：0 正常/1 预警/2 高危） ---- */
#define WD_ATTRIB_RESULT_NORMAL 0u
#define WD_ATTRIB_RESULT_WARN   1u
#define WD_ATTRIB_RESULT_DANGER 2u

/* 内存态记录（调用方持有；线格式经 build/parse 转换） */
typedef struct {
    uint32_t magic;        /* WD_RECORD_MAGIC（build 时填，parse 时校验）*/
    uint32_t version;      /* WD_RECORD_VERSION                          */
    uint32_t type;         /* WD_REC_TYPE_*                              */
    uint8_t  clock_trust;  /* wd_clock_trust_t                          */
    uint8_t  flags;        /* 保留（0）                                  */
    uint32_t ts;           /* 记录时间（秒；clock_trust 决定可信度）     */

    /* 判决核内部状态快照（定点化：dot1/dot2/threshold ×100 为 int16，
     * integral ×100 为 int32；范围与精度见 wd_record.c 头注释） */
    int16_t  hr;             /* 心率（次/分）                            */
    int16_t  dot1_x100;      /* 一阶速度 ×100（次/帧）                   */
    int16_t  dot2_x100;      /* 二阶加速度 ×100                          */
    int16_t  threshold_x100; /* 判决阈值 ×100                            */
    int32_t  integral_x100;  /* 积分项 ×100                              */
    uint16_t below_frames;   /* 低于阈值帧计数                           */
    uint8_t  alarm_level;    /* 判决等级 0/1/2                           */

    /* 算力归因四字段（N3） */
    uint32_t attrib_time_ms; /* 时间：本次记录产生的计算耗时（毫秒）     */
    uint32_t attrib_basis;   /* 决策依据：WD_ATTRIB_BASIS_* 位或          */
    uint32_t attrib_tokens;  /* 词元量（结算单位，H1）                   */
    uint32_t attrib_result;  /* 结果：WD_ATTRIB_RESULT_*                 */

    uint32_t crc32;          /* 线格式 [0,52) 的 CRC32（parse 校验）     */
} wd_record_t;

/* 负载上限（帧 payload 上限 1024B 内必须放得下整条记录：
 * 定长 56 + 负载 ≤ WD_DWREGION_MAX_PAYLOAD；本上限留余量给帧头语义） */
#define WD_RECORD_MAX_PAYLOAD 900u

/* 定点转换（×100，饱和；供调用方在 float 字段与记录间转换）。
 * 定点化是格式纪律：线格式不出现 float，杜绝 ABI/精度漂移。 */
int16_t  wd_record_fixed16(float v);
int32_t  wd_record_fixed32(float v);
float    wd_record_fixed16_to_float(int16_t v);
float    wd_record_fixed32_to_float(int32_t v);

/* 序列化：rec + payload → 线格式写入 out。
 * rec 内 magic/version/crc32 由本函数填写/重算（不信任调用方）；
 * payload 可为 NULL（len=0）。out_size 不足返回 WD_ERR_NO_SPACE。 */
wd_status_t wd_record_build(const wd_record_t *rec, const void *payload,
                            size_t payload_len, uint8_t *out,
                            size_t out_size, size_t *out_len);

/* 解析：线格式 → rec + payload 指针（指向 buf 内部，不拷贝）。
 * 校验：magic/版本/CRC/负载长度一致性。
 *   buf 太短/负载越界/magic 不符 → WD_ERR_INVALID_ARG；
 *   版本不符 → WD_ERR_VERSION_MISMATCH（不猜旧布局，与锚点同纪律）；
 *   CRC 失配 → WD_ERR_CHAIN_BROKEN（定长头被改/搬坏）。 */
wd_status_t wd_record_parse(const uint8_t *buf, size_t buf_len,
                            wd_record_t *rec, const uint8_t **payload,
                            size_t *payload_len);

#ifdef __cplusplus
}
#endif

#endif /* WD_RECORD_H */
