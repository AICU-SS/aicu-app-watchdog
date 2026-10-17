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
 *   3) NAND 不能覆写这一物理限制，恰与 append-only 同向（§19.2）
 *
 * 阶段：S1-2
 * 上游：aicu-ss/doc/...收敛版 §14.4、§19.1、§19.2
 */
#ifndef WD_DWREGION_H
#define WD_DWREGION_H

#include "wd_types.h"
#include "wd_chain.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const wd_media_t *media;   /* 底层介质（TF 卡 / MMC） */
    uint32_t base;             /* 本区起始偏移            */
    uint32_t limit;            /* 本区长度                */
    uint32_t write_ptr;        /* 下一个写入位置（内存镜像，落盘由锚点保证） */
    wd_chain_t chain;          /* 链式哈希状态            */
} wd_dwregion_t;

/* 打开/初始化持久化区
 * 开机流程：读锚点 → 恢复 write_ptr 与 chain.head → 校验最后一条
 *          若最后一条损坏，回溯到上一个有效状态（判为污染，非篡改） */
wd_status_t wd_dwregion_open(wd_dwregion_t *reg,
                             const wd_media_t *media,
                             uint32_t base, uint32_t limit);

/* 追加一条记录：写帧头 + payload + CRC，并更新链式哈希
 * 返回后必须调用 wd_dwregion_sync() 才会持久 */
wd_status_t wd_dwregion_append(wd_dwregion_t *reg,
                               const void *payload, size_t len);

/* 同步：确保介质落盘 + 原子更新锚点（写指针 + head_hash）
 * ⚠️ 原子性由锚点模块保证，本函数不得在锚点更新前返回成功 */
wd_status_t wd_dwregion_sync(wd_dwregion_t *reg);

/* 顺序读取：从 from_seq 起逐条回调（供取证/年检使用） */
typedef void (*wd_record_cb)(uint32_t seq, uint32_t ts,
                             const void *payload, size_t len,
                             const uint8_t hash[WD_HASH_LEN],
                             void *user);

wd_status_t wd_dwregion_read_from(wd_dwregion_t *reg,
                                  uint32_t from_seq,
                                  wd_record_cb cb, void *user);

/* 回收：确认已归档/已上云后整块擦除（NAND 必须按块对齐） */
wd_status_t wd_dwregion_reclaim(wd_dwregion_t *reg, uint32_t upto_seq);

#ifdef __cplusplus
}
#endif

#endif /* WD_DWREGION_H */
