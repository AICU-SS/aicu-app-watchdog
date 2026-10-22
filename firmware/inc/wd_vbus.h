/*
 * wd_vbus.h - 虚拟总线（Virtual Bus）
 *
 * 职责：把"固定指针直写"抽象成一条总线语义（§19）
 *
 * 分层推进（§19.4）：
 *   语义层（直写/封印/链式哈希/双视图）  ← 本模块服务这一层
 *        ↓
 *   虚拟 bus（固定指针 + 日志结构）      ← 本模块（跑在普通硬件上）
 *        ↓
 *   物理 bus（Egress Node 固件锁死 / CXL）← 后置，本模块接口保持不变
 *
 * 关键：本模块是【抽象层】。物理下沉时，上层代码不应改动。
 *
 * ⚠️ 原型阶段说明（§19.4）：
 *   当前 ESP32 跑 FreeRTOS/ESP-IDF，有 OS、可更新，
 *   并不满足 Egress Node 的"不可更改·无策略"（§14.1）。
 *   本阶段只验证语义，物理隔离后置。
 *
 * 降级只读纪律（S1-4 定）：
 *   锚点缺失/损坏 → 扫描恢复虽能重放出土链，但"洞 vs 尾"不可分辨
 *   （无锚点即无提交点，攻击者擦锚点 + 坏中段 magic 可静默截链）。
 *   故 anchor_ok=0 或 init 失败时总线进入降级只读：seal/sync 返回
 *   WD_ERR_DEGRADED，read/verify 仍可用（只读不放大风险）；
 *   显式 reclaim（整区擦除 + 重锚）是唯一的自愈出口。
 *
 * 阶段：S1-4
 * 上游：aicu-ss/doc/...收敛版 §14.1、§18.6、§19.4
 */
#ifndef WD_VBUS_H
#define WD_VBUS_H

#include "wd_types.h"
#include "wd_dwregion.h"
#include "wd_anchor.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    wd_dwregion_t  reg;     /* 记录主体（TF 卡 / NAND）   */
    const wd_small_media_t *anchor_media; /* 锚点（FRAM/MRAM） */
    wd_anchor_t    anchor;  /* 锚点内存镜像              */
    int            read_only;      /* 1 = 降级只读（禁写）      */
    wd_status_t    init_error;     /* init 失败时的原因（0=OK） */
} wd_vbus_t;

/* 初始化：打开持久化区 + 载入锚点 + 一致性校验
 * 若锚点与介质不一致（WD_ERR_ANCHOR_MISMATCH），应进入"降级只读"而非静默继续 */
wd_status_t wd_vbus_init(wd_vbus_t *bus,
                         const wd_media_t *bulk,
                         uint32_t base, uint32_t limit,
                         const wd_small_media_t *anchor_media);

/* 上游（传感器/SS 侧）调用：封印一条观测
 * 语义：这是唯一的"写入"入口，且只能追加
 * ts：调用方提供的时间戳（秒），本模块不猜时间 */
wd_status_t wd_vbus_seal(wd_vbus_t *bus, uint32_t ts,
                         const void *payload, size_t len);

/* 同步到持久状态（含锚点原子更新） */
wd_status_t wd_vbus_sync(wd_vbus_t *bus);

/* 下游（PC / 取证 / 年检）调用：顺序读取
 * 注意：下游【不参与】总线写入 —— OS 不是总线参与者（收敛版 §15.4） */
wd_status_t wd_vbus_read(wd_vbus_t *bus, uint32_t from_seq,
                         wd_record_cb cb, void *user);

/* 自检：全量重放 + 连续性强校验，返回链是否完整
 * broken_seq：第一处哈希失配的帧序号（洞型损坏无法定位序号，置 0） */
wd_status_t wd_vbus_verify(wd_vbus_t *bus, uint32_t *broken_seq);

/* 回收（归档后）：整区擦除 + 重锚 genesis；降级总线由此自愈退出 */
wd_status_t wd_vbus_reclaim(wd_vbus_t *bus, uint32_t upto_seq);

#ifdef __cplusplus
}
#endif

#endif /* WD_VBUS_H */
