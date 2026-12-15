/*
 * wd_types.h - Watchdog4heart 见证链公共类型
 *
 * 职责：定义跨模块公共状态码与基础类型
 * 阶段：S1（依赖：无，本文件是所有 wd_* 模块的基础）
 * 上游：aicu-ss/doc/AICU-SS-AI具身设计路线-收敛版-2026-10-18.md §14、§19
 * 计划：doc/🟠-decision/01-开发计划.md
 *
 * 注意：本文件只放类型与常量，不放实现。
 */
#ifndef WD_TYPES_H
#define WD_TYPES_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* -------------------------------------------------------------------------
 * 状态码
 * ---------------------------------------------------------------------- */
typedef enum {
    WD_OK                   = 0,   /* 成功                                 */
    WD_ERR_NOT_IMPLEMENTED  = 1,   /* 占位未实现（S1-S3 存根一律返回此项） */
    WD_ERR_INVALID_ARG      = 2,   /* 参数非法                             */
    WD_ERR_NO_SPACE         = 3,   /* 持久化区空间不足                     */
    WD_ERR_IO               = 4,   /* 底层介质读写失败                     */
    WD_ERR_CHAIN_BROKEN     = 5,   /* 链式哈希校验失败（检测到篡改/损坏）  */
    WD_ERR_ANCHOR_MISMATCH  = 6,   /* 锚点与介质内容不一致                 */
    WD_ERR_PERMISSION       = 7,   /* 令牌权限不足（服务口分权）           */
    WD_ERR_APPEND_ONLY      = 8,   /* 试图修改既有记录（违反 append-only） */
    WD_ERR_DEGRADED         = 9,   /* 锚点缺失/损坏，总线降级只读（禁写）  */
    WD_ERR_VERSION_MISMATCH = 10   /* 线格式版本不符，拒载（不猜旧布局）   */
} wd_status_t;

/* 链式哈希长度：SHA-256 截断为 32 字节 */
#define WD_HASH_LEN     32u

/* 记录头中的魔数，用于日志结构扫描时判定有效帧 */
#define WD_FRAME_MAGIC  0x57443100u   /* 'W','D','1',0x00 */

/* -------------------------------------------------------------------------
 * 记录头（日志结构中的一帧，位于 TF 卡）
 * ----------------------------------------------------------------------
 * 布局： [ wd_frame_hdr_t ][ payload ... ][ CRC32 ]
 * 约束：一帧一旦写入永不覆写（§19.2 日志结构 + append-only）
 */
typedef struct {
    uint32_t magic;        /* WD_FRAME_MAGIC                          */
    uint32_t seq;          /* 单调递增序号（由写指针派生）            */
    uint32_t len;          /* payload 字节数                          */
    uint32_t ts;           /* 时间戳（秒，UTC 或单调时钟，待定）      */
    uint8_t  prev_hash[WD_HASH_LEN]; /* 上一帧的链式哈希               */
    uint8_t  self_hash[WD_HASH_LEN]; /* 本帧链式哈希（含 payload）     */
    uint32_t crc32;        /* payload 的 CRC32                        */
} wd_frame_hdr_t;

/* -------------------------------------------------------------------------
 * 锚点镜像（存于 FRAM/MRAM，容量仅几 KB）
 * ----------------------------------------------------------------------
 * §19.3：TF 卡内 FTL 是黑盒，掉电可能写坏最后一条。
 * 锚点保存"写指针 + 链式哈希最新值"，写入必须原子；
 * 使最后一条损坏可被立刻检出，坏记录判为污染而非篡改。
 */
typedef struct {
    uint32_t magic;        /* WD_ANCHOR_MAGIC                         */
    uint32_t version;      /* 锚点结构版本                            */
    uint32_t write_ptr;    /* 下一个写入位置（字节偏移）              */
    uint32_t seq;          /* 已封印的最大序号                        */
    uint8_t  head_hash[WD_HASH_LEN]; /* 链式哈希最新值                 */
    uint32_t crc32;        /* 上述字段的 CRC32（保证自身完整性）      */
} wd_anchor_t;

#define WD_ANCHOR_MAGIC 0x57444100u   /* 'W','D','A',0x00 */

/* -------------------------------------------------------------------------
 * 帧线格式（与上面的 wd_frame_hdr_t 对应）
 * ----------------------------------------------------------------------
 * ⚠️ 序列化/解析只认此处偏移，不认结构体内存映像：写帧与读帧一律经
 * 显式 put/get 转换。理由：N2 移交数据包要能脱离设备验帧，链格式
 * 不能挂在编译器 ABI/结构体填充上（换编译器/字长字节布局不动）。
 * 布局（84B 定长，全小端）：
 *   [0,4)   magic      [4,8)   seq        [8,12)  len（payload 字节数）
 *   [12,16) ts         [16,48) prev_hash  [48,80) self_hash
 *   [80,84) crc32（覆盖 payload）
 * 改布局 = 链格式断裂：必须整体拒载旧区，无灰色地带。
 */
#define WD_FRAME_HEAD_SIZE 84u
#define WD_FRAME_OFF_MAGIC 0u
#define WD_FRAME_OFF_SEQ   4u
#define WD_FRAME_OFF_LEN   8u
#define WD_FRAME_OFF_TS    12u
#define WD_FRAME_OFF_PREV  16u
#define WD_FRAME_OFF_SELF  48u
#define WD_FRAME_OFF_CRC   80u
#define WD_FRAME_CRC_SIZE  4u

/* -------------------------------------------------------------------------
 * 底层介质抽象（由移植层实现，wd_dwregion 调用）
 * ---------------------------------------------------------------------- */
typedef struct wd_media_s wd_media_t;

struct wd_media_s {
    /* 读：返回 WD_OK 或 WD_ERR_IO */
    wd_status_t (*read)(void *ctx, uint32_t offset, void *buf, size_t len);
    /* 写：返回 WD_OK 或 WD_ERR_IO */
    wd_status_t (*write)(void *ctx, uint32_t offset, const void *buf, size_t len);
    /* 擦除（NAND 必需，按块对齐） */
    wd_status_t (*erase)(void *ctx, uint32_t offset, size_t len);
    /* 同步/刷写 */
    wd_status_t (*sync)(void *ctx);
    void *ctx;             /* 移植层私有上下文（如 SD 卡句柄） */
    uint32_t capacity;     /* 可用字节数 */
    uint32_t erase_block;  /* 擦除块大小（字节） */
    uint32_t write_unit;   /* 最小写入单位（字节） */
};

#ifdef __cplusplus
}
#endif

#endif /* WD_TYPES_H */
