/*
 * wd_anchor_backend.h - FRAM 双槽锚点 → 主仓 aicu_seal_backend_t 适配层
 *
 * 职责：把 watchdog 的**掉电保护锚点**（wd_anchor：双槽 ping-pong + CRC 提交点 +
 *       单调推进防回退）包装成主仓封印内核要求的后端契约
 *       （aicu_seal_backend_t 的 load/save/close 函数指针表）。
 *
 * 为什么需要这一层（而不是直接换成主仓 aicu_seal_file）
 *   主仓 impl/seal/storage_file.c 是**单槽 48B FILE* 裸落盘**，主仓刻意不做掉电保护
 *   （那是各域的介质责任）。watchdog 的双槽 + CRC 提交点是本仓 303 断言掉电矩阵
 *   锁定的取证资产：锚点写坏 = 整条证据链失去基准。换成单槽 = 保障降级，不可接受。
 *   所以走适配：**语义完全不动**，只是多提供一个主仓能认的入口。
 *
 * 字段映射（wd_anchor_t ↔ aicu_seal_anchor_t）
 *   seq     (uint32) ↔ chain_tail_seq  (uint32)  1:1，同为「已封印最大序号」
 *   head_hash[32]    ↔ chain_tail_hash[32]       1:1，链尾哈希
 *   write_ptr (uint32) ↔ write_pointer (uint64)  ⚠️ 见下「语义警告」
 *
 * ⚠️ 语义警告（务必读，否则会写坏链）
 *   watchdog 的 write_ptr 是**帧区字节偏移**（下一个写入位置），
 *   而主仓 aicu_seal_anchor_t.write_pointer 的口径是**已推进条数**。
 *   本适配层按「原值透传」映射（load 零扩展、save 判界后截回 32 位），
 *   目的是让「读锚点 → 改 → 写回」不产生任何漂移（逐字节等价由测试钉住）。
 *   但**不要用 aicu_seal_advance() 驱动本后端**——它按条数 +1，会把字节偏移
 *   当条数加，帧区立刻错位。要按条数推进链，请走 wd_vbus_seal / wd_session。
 *   本适配层的正确用途：① 让主仓封印代码（校验/诊断工具）能读 watchdog 锚点；
 *   ② 为将来把「双槽 DO 保护」上升进主仓 impl/seal 预留接口位。
 *
 * 创世约定
 *   aicu_seal_backend_t 的 load 契约要求创世时成功返回全零锚点；
 *   而 watchdog 的 wd_anchor_load 对「双槽皆无效」返回 WD_ERR_ANCHOR_MISMATCH
 *   （这是**故意的**：锚点坏 ≠ 全新设备，不许静默当 genesis —— 否则攻击者
 *   擦掉锚点即可重置链）。两者冲突的处理：
 *     - load 遇 ANCHOR_MISMATCH → 返回非 0（后端失败），主仓 aicu_seal_advance
 *       会转成 AICU_SEAL_E_BACKEND，上层据此进入降级只读 / 走 reclaim；
 *     - 全新介质要先调用 wd_anchor_backend_format() 显式落一个全零 genesis 锚点，
 *       把「这是新设备」变成一次**有意的、留痕的**操作。
 *
 * 阶段：治理轮（2026-12-15）新增；S1-3 语义不变
 * 上游：app-governance-plan.md Part VI 2.8；aicu-ss/impl/seal/aicu_seal.h
 */
#ifndef WD_ANCHOR_BACKEND_H
#define WD_ANCHOR_BACKEND_H

#include "aicu_seal.h"   /* aicu_seal_backend_t / aicu_seal_anchor_t */
#include "wd_anchor.h"   /* wd_small_media_t / wd_anchor_* */
#include "wd_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 打开适配后端：ctx 直接指向小介质（不得为空，调用方保证生命周期长于后端）
 * 返回的函数指针表可交给主仓封印内核使用；close 为 NULL（介质由调用方持有）。 */
aicu_seal_backend_t wd_anchor_backend_open(const wd_small_media_t *media);

/* 创世：在全新介质上落一个全零锚点（write_ptr=0 / seq=0 / head 全 0）
 * 只应在「确认是全新设备」时调用一次；已有有效锚点的介质上调用会被
 * wd_anchor_store 的双槽推进逻辑覆盖成 genesis —— 等于清空历史，慎用。 */
wd_status_t wd_anchor_backend_format(const wd_small_media_t *media);

#ifdef __cplusplus
}
#endif

#endif /* WD_ANCHOR_BACKEND_H */
