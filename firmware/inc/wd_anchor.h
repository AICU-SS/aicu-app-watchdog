/*
 * wd_anchor.h - 锚点（几 KB，存于 FRAM / MRAM）
 *
 * 职责：只保存【写指针 + 链式哈希最新值】（§19.3 关键补丁）
 *
 * 为什么需要（§19.3）：
 *   TF 卡内部有控制器 + FTL，是黑盒 —— GC 时机不可控、写入原子性无保证、
 *   消费级卡无掉电保护电容。掉电写坏【最后一条】会导致链式哈希断裂、证据链断。
 *   锚点让损坏可被立刻检出，并能回溯到上一个有效状态（判为污染，非篡改）。
 *
 * 为什么只存几 KB：
 *   MRAM 商用上限 1-2Gb、FRAM 上限约 4Mb，做不了大容量主存储；
 *   但做"锚点"只需几十字节到几 KB —— 成本几分钱，容量纠结消失（§18.4/§19.3）。
 *
 * 硬性要求：锚点写入必须【原子】。若锚点本身写坏，整个证据链失去基准。
 *
 * 实现策略（S1-3 定）：双槽 ping-pong + CRC 提交点
 *   - 两个槽轮流坐庄；store 只写【非当前】槽（旧槽失效或 seq 更低者），
 *     故任何时刻至少有一个完整旧锚点可读；
 *   - 槽内先写数据区（magic/version/write_ptr/seq/head_hash），
 *     CRC32 最后写——掉电撕写时 CRC 区还是旧值，撕开的槽必然失配；
 *   - load 在兩個有效槽中取 seq 更高者（单调推进，防回退）；
 *   - 残留风险：撕写恰好拼出合法 CRC 的概率 ~2^-32，且真机 FRAM 写为
 *     字级原子——原型口径接受，记入技术债（见 TASKS §5）。
 *
 * 阶段：S1-3
 * 上游：aicu-ss/doc/...收敛版 §18.4、§19.3
 */
#ifndef WD_ANCHOR_H
#define WD_ANCHOR_H

#include "wd_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 介质抽象：小容量、可按字节原子写（FRAM / MRAM / EEPROM 均可）
 * 与 wd_media_t 区别在于：要求【字节级写入 + 无需擦除】 */
typedef struct {
    wd_status_t (*read)(void *ctx, uint32_t offset, void *buf, size_t len);
    wd_status_t (*write)(void *ctx, uint32_t offset, const void *buf, size_t len);
    void *ctx;
    uint32_t capacity;
} wd_small_media_t;

/* 锚点线格式版本（变更布局必须递增，旧版本拒绝载入） */
#define WD_ANCHOR_VERSION 1u

/* 单槽线格式字节数（显式序列化，不依赖结构体填充/ABI）：
 *   [0,4) magic  [4,8) version  [8,12) write_ptr  [12,16) seq
 *   [16,48) head_hash  [48,52) crc32(覆盖 [0,48)) */
#define WD_ANCHOR_SLOT_SIZE 52u

/* 载入锚点；校验 CRC 失败则返回 WD_ERR_ANCHOR_MISMATCH */
wd_status_t wd_anchor_load(const wd_small_media_t *m, wd_anchor_t *out);

/* 原子写入锚点
 * 实现要点：双份冗余（ping-pong）或"写后校验 + 回滚"，
 *           保证任何时刻掉电都能读到一个完整的旧锚点或完整的新锚点 */
wd_status_t wd_anchor_store(const wd_small_media_t *m, const wd_anchor_t *in);

/* 更新写指针与链头（合并读-改-写，减少窗口） */
wd_status_t wd_anchor_update(const wd_small_media_t *m,
                             uint32_t write_ptr,
                             uint32_t seq,
                             const uint8_t head_hash[WD_HASH_LEN]);

#ifdef __cplusplus
}
#endif

#endif /* WD_ANCHOR_H */
