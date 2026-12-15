// aicu_port.h — 传输端口形状 + 通用内存桩（零帧知识），纯 C99。
//
// 位置：主仓 impl/transport/ 是**母版**。
//
// 【只上升形状，不上升帧解析】
//   specs/ 不定义任何线路编码，所以"泵"无法公共化：cane 的 cv_dock_pump_t 里绑着
//   cv_dock_parser_t（'C''V' 帧 + seq/len + HMAC-SHA256 + CRC32 + 重同步），那是
//   载具链路的安全边界，永久留在 aicu-app-cane/fw/src/dock_port.*。
//   能公共化的只有最外层那个与协议无关的形状：一串字节进、一串字节出。
//
//   本文件给：
//     1) aicu_port_t         —— {ctx, send, recv} 三件套（与 cane cv_dock_port_t 同构）
//     2) aicu_port_write_all —— 写满循环（部分写是真实 USB/BLE 常态）
//     3) aicu_port_mem_t     —— 双向内存管道桩，给仿真器 / 单测用
//
// 【为什么 cane 暂不切过来】
//   cane 的 sim/port_mem.c 缓冲大小绑 CV_DOCK_MAX_FRAME（帧长决定），属 cane 域常量；
//   且目前只有 cane 一个消费方（tomato 走 HTTP，没有字节流层）。按 impl/ 上升门槛
//   （两个以上 app 真实消费）它还不该被替换。等第二个字节流消费方出现再切。
#ifndef AICU_PORT_H
#define AICU_PORT_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 传输端口：USB-C CDC-ACM / BLE GATT / socket 各自实现一次。
 *   send：写入 len 字节，返回实际写入数；<0 = 链路错误。
 *   recv：最多读 cap 字节，返回读取数；0 = 暂无数据；<0 = 链路断开。
 * 两个函数都不得阻塞。 */
typedef struct {
    void *ctx;
    int (*send)(void *ctx, const uint8_t *buf, size_t len);
    int (*recv)(void *ctx, uint8_t *buf, size_t cap);
} aicu_port_t;

/* 写满：循环 send 直到 len 字节写完。返回写入字节数；遇到 <0 返回 -1。
 * 若 send 返回 0（无法推进）也按 -1 处理，避免死循环。 */
int aicu_port_write_all(aicu_port_t *port, const uint8_t *buf, size_t len);

/* ===== 内存管道桩（仿真 / 单测）=====
 * 两个方向：to_peer（send 入、对端 read 出）、to_self（对端 feed 入、recv 出）。
 * 纯内存，无系统调用，可确定性复现分片与断链。 */
#define AICU_PORT_MEM_CAP 512u

typedef struct {
    uint8_t to_peer[AICU_PORT_MEM_CAP];
    size_t  to_peer_len;
    uint8_t to_self[AICU_PORT_MEM_CAP];
    size_t  to_self_len;
    size_t  chunk;      /* 0 = 不限；>0 = 每次 recv 最多吐出 chunk 字节（模拟分片到达） */
    uint8_t closed;     /* 1 = 链路已断：recv/send 直接返回 -1 */
    uint8_t send_fail;  /* 1 = 模拟发送失败 */
} aicu_port_mem_t;

void aicu_port_mem_init(aicu_port_mem_t *m);
void aicu_port_mem_set_chunk(aicu_port_mem_t *m, size_t chunk);
void aicu_port_mem_close(aicu_port_mem_t *m);

/* 对端塞入数据（对端 → 本端方向），容量不足返回 -1 */
int aicu_port_mem_feed(aicu_port_mem_t *m, const uint8_t *buf, size_t n);

/* 直接读走"对端 → 本端"方向的字节（绕开 port.recv，给测试用），返回读取数 */
int aicu_port_mem_read(aicu_port_mem_t *m, uint8_t *buf, size_t cap);

/* 取出"本端"端口三件套：send 写入 to_peer，recv 从 to_self 读 */
aicu_port_t aicu_port_mem_get(aicu_port_mem_t *m);

#ifdef __cplusplus
}
#endif

#endif /* AICU_PORT_H */
