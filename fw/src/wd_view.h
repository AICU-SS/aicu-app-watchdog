/*
 * wd_view.h - 偏移 / 原始双视图（Dual View）
 *
 * 职责：同一份物理数据，两个观察者看到不同表示（收敛版 §16）
 *   - OS / PC 侧：只读【偏移视图】（offset）
 *   - 取证方 / 年检机构：【原始视图】（raw）
 *
 * 为什么这样设计（§16.2）：
 *   SGX/TEE 是"藏起来"—— 加密，但密文与密钥仍在可被观测路径（同 CPU、
 *   共享 cache / 内存总线），被 Foreshadow / Plundervolt / SGAxe /
 *   WireTap 反复击穿。
 *   双视图是"根本不存在"—— 原始值从未进入 OS 可达地址空间，
 *   OS 侧的偏移值就是它的全部真相 → 无攻击目标。
 *   （加密留住攻击面；视图变换 + 物理隔离消除攻击面）
 *
 * ⚠️ 两个硬前提（违反即失效，§16.3）：
 *   A) OS 必须【不需要理解】数据 —— 只搬运/归档/展示。
 *      若 OS 要用真实值做计算（如无人机按真实坐标规划路径），机制失效。
 *      → 判决必须下沉：OS 只拿"是否触发"的结果，不拿原始值。
 *   B) 变换基准 base（或密钥）必须【OS 不可达】。
 *      若 base 在 OS 可达内存中，则 offset + base = raw，机制完全失效。
 *
 * 阶段：S2-2
 * 上游：aicu-ss/doc/...收敛版 §16
 */
#ifndef WD_VIEW_H
#define WD_VIEW_H

#include "wd_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 视图权限：决定返回偏移视图还是原始视图 */
typedef enum {
    WD_VIEW_OS      = 0,   /* OS / PC —— 仅偏移视图，且只读           */
    WD_VIEW_FORENSIC= 1,   /* 取证方 —— 原始视图，只读（只读令牌）     */
    WD_VIEW_INSPECT = 2    /* 年检机构 —— 原始视图，可 append（年检令牌）*/
} wd_view_role_t;

/* 变换基准句柄
 * ⚠️ base 必须存放于 SS 侧 / 独立安全元件 / Egress Node 内，
 *    绝不可放在 OS 可达内存。具体存放位置由移植层决定。 */
typedef struct wd_view_base_s wd_view_base_t;

/* 创建/载入基准句柄（移植层保证 base 的物理隔离） */
wd_status_t wd_view_open(wd_view_base_t **out);

/* 按角色读取一条记录
 * WD_VIEW_OS      → buf 中填入【偏移视图】
 * 其余角色        → buf 中填入【原始视图】
 * 权限不足返回 WD_ERR_PERMISSION */
wd_status_t wd_view_read(wd_view_base_t *b,
                         wd_view_role_t role,
                         uint32_t seq,
                         void *buf, size_t *len);

/* 偏移变换：offset = raw - base（示意，实际变换由移植层定义）
 * 反向不可用：不提供 raw = offset + base 的接口给 OS 角色 */
wd_status_t wd_view_transform(wd_view_base_t *b,
                              const void *raw, size_t len,
                              void *offset_out);

/* 销毁句柄（清零 base，不留残留） */
void wd_view_close(wd_view_base_t *b);

#ifdef __cplusplus
}
#endif

#endif /* WD_VIEW_H */
