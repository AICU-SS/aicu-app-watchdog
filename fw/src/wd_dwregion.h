/*
 * wd_dwregion.h - 直写持久化区（Direct-Write Persistent Region）
 *
 * 职责：在 NAND/TF 卡上以【日志结构 + 原子写指针】实现"直写"（§19.2）
 *
 * ⚠️ 术语纪律（§19.1）：本模块叫"直写持久化区 / B 区"，
 *    不是"模拟内存"。NAND 模拟内存 = Optane memory mode 死因，禁止走那条路。
 *
 * 关键性质（勿违反）：
 *   1) 只追加，永不覆写既有记录（append-only，§14.4）
 *   2) 写指针更新必须原子 —— 否则"写一半断电"会导致指针指向半条记录
 *      （原子性由锚点承担：帧落盘 → 锚点提交，锚点即提交点）
 *   3) NAND 不能覆写这一物理限制，恰与 append-only 同向（§19.2）
 *
 * 掉电恢复语义（S1-2 定）：
 *   - 锚点有效：write_ptr / chain.head / seq 以锚点为准；锚点之后的介质
 *     内容一律视为未提交污染（append 后未 sync 即掉电的帧），直接覆写；
 *   - 锚点失效（双槽 CRC 皆坏）：降级为介质扫描——从区头按 magic 扫到
 *     写前沿为止（坏 magic/半帧 = 前沿），重放验链恢复 head；
 *   - 锚点有效但与介质矛盾（锚点 write_ptr 之前验链失败，或锚点指向的
 *     前沿之外还有更多完整帧）：返回 WD_ERR_ANCHOR_MISMATCH /
 *     WD_ERR_CHAIN_BROKEN，由调用方（vbus）决定降级只读——不静默继续。
 *
 * 阶段：S1-2
 * 上游：aicu-ss/doc/...收敛版 §14.4、§19.1、§19.2
 */
#ifndef WD_DWREGION_H
#define WD_DWREGION_H

#include "wd_types.h"
#include "wd_chain.h"
#include "wd_anchor.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 单条 payload 上限（帧必须整体可寻址；read_from 栈缓冲同此尺寸） */
#define WD_DWREGION_MAX_PAYLOAD 1024u

/* 帧线格式偏移/尺寸的权威定义在 wd_types.h（WD_FRAME_HEAD_SIZE 等）——
 * 本模块的读写一律经显式序列化，移交包（N2）验帧同此偏移。 */

typedef struct {
    const wd_media_t *media;   /* 底层介质（TF 卡 / MMC） */
    uint32_t base;             /* 本区起始偏移            */
    uint32_t limit;            /* 本区长度                */
    uint32_t write_ptr;        /* 下一个写入位置（内存镜像，落盘由锚点保证） */
    wd_chain_t chain;          /* 链式哈希状态            */
    const wd_small_media_t *anchor_media; /* 锚点介质；NULL = 无锚点（扫描降级）*/
    int anchor_ok;             /* 1 = 锚点载入且与介质一致；0 = 扫描降级恢复 */
} wd_dwregion_t;

/* 打开/初始化持久化区
 * 开机流程：读锚点 → 恢复 write_ptr 与 chain.head → 校验最后一条
 *          若最后一条损坏，回溯到上一个有效状态（判为污染，非篡改）。
 * anchor_media 为 NULL 时退化为纯介质扫描恢复（reg->anchor_ok = 0）。
 * 返回 WD_ERR_ANCHOR_MISMATCH / WD_ERR_CHAIN_BROKEN 时 reg 状态不可用。 */
wd_status_t wd_dwregion_open(wd_dwregion_t *reg,
                             const wd_media_t *media,
                             uint32_t base, uint32_t limit,
                             const wd_small_media_t *anchor_media);

/* 追加一条记录：写帧头 + payload + CRC，并更新链式哈希
 * ts：调用方提供的时间戳（秒；wd_time 判定可信后传入，本模块不猜时间）
 * 返回后必须调用 wd_dwregion_sync() 才会持久（锚点提交） */
wd_status_t wd_dwregion_append(wd_dwregion_t *reg, uint32_t ts,
                               const void *payload, size_t len);

/* 同步：确保介质落盘 + 原子更新锚点（写指针 + head_hash）
 * ⚠️ 原子性由锚点模块保证，本函数不得在锚点更新前返回成功
 * 顺序固定：先 media->sync（帧持久），后锚点提交——掉电落在中间则
 * 锚点滞后，恢复时锚点之后的帧按未提交污染丢弃。 */
wd_status_t wd_dwregion_sync(wd_dwregion_t *reg);

/* 顺序读取：从 from_seq 起逐条回调（供取证/年检使用）
 * 扫描区间 = [base, write_ptr)（只含已写入帧）；
 * 全程重放验链，任一失配返回 WD_ERR_CHAIN_BROKEN（不吐出可疑数据）。 */
typedef void (*wd_record_cb)(uint32_t seq, uint32_t ts,
                             const void *payload, size_t len,
                             const uint8_t hash[WD_HASH_LEN],
                             void *user);

wd_status_t wd_dwregion_read_from(wd_dwregion_t *reg,
                                  uint32_t from_seq,
                                  wd_record_cb cb, void *user);

/* 顺序导出整帧（帧头 + payload + CRC 原样字节，非重新序列化——
 * 包里看到的与链上写的逐字节一致）。供 N2 移交数据包打包消费：
 * 打包只搬运不重写，封印哈希才能对准链上原位。
 * 与 read_from 同纪律：先全量验链 + 连续性强校验，可疑一概不吐；
 * frame 指向调用栈缓冲，回调返回即失效，调用方须在回调内拷贝。 */
typedef void (*wd_frame_raw_cb)(uint32_t seq, uint32_t ts,
                                const uint8_t *frame, size_t frame_len,
                                void *user);

wd_status_t wd_dwregion_read_raw_from(wd_dwregion_t *reg, uint32_t from_seq,
                                      wd_frame_raw_cb cb, void *user);

/* 回收：确认已归档/已上云后整块擦除（NAND 必须按块对齐）
 * 原型口径：仅支持整区回收（upto_seq >= 已写最大 seq），擦后链头归零
 * （genesis）且锚点同步重写为「空链」权威值；封印序号维持不回退——
 * 序号是全局单调量，reclaim 不重排历史序号（否则旧锚点会在 load 的
 * 单调规则下胜出，重启即锁死，见 C9 实测）。
 * 部分回收会破坏 genesis 使验链失去基准，一律 WD_ERR_INVALID_ARG。 */
wd_status_t wd_dwregion_reclaim(wd_dwregion_t *reg, uint32_t upto_seq);

#ifdef __cplusplus
}
#endif

#endif /* WD_DWREGION_H */
