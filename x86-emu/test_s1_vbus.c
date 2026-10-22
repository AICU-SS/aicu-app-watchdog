/*
 * test_s1_vbus.c - S1-4 虚拟总线测试套件（x86）
 *
 * 覆盖（降级只读纪律是主战场）：
 *   D1 快乐路径：seal/sync/read 深验 + verify + reboot 连续性
 *   D2 锚点被擦 + 有帧 → 降级只读（seal/sync 返 DEGRADED、read 可用）
 *      → reclaim 自愈后可写，reboot 后锚点路径正常
 *   D3 提交区篡改 → init 锁死：seal/read/verify/reclaim 全返 CHAIN_BROKEN
 *      （断链是取证对象不是垃圾——reclaim 也拒绝擦证据）
 *   D4 活总线下制造中段洞 → verify 必须 CHAIN_BROKEN + broken_seq=0
 *      （replay 的「坏 magic=写前沿」语义放过的洞，由连续性强校验现形——
 *       这是「擦中段 magic 静默截链」攻击的关门测试）
 *   D5 活总线哈希篡改 → verify CHAIN_BROKEN + broken_seq 精确定位
 *   D6 正常态 reclaim：部分拒绝 / 整区后可继续写
 *
 * 构建与运行：
 *   gcc -std=c11 -Wall -Wextra -Wpedantic -I../firmware/inc \
 *       test_s1_vbus.c ../firmware/src/wd_crc32.c ../firmware/src/wd_anchor.c \
 *       ../firmware/src/wd_dwregion.c ../firmware/src/wd_chain.c \
 *       ../firmware/src/wd_sha256.c ../firmware/src/wd_vbus.c \
 *       -o test_s1_vbus && ./test_s1_vbus
 *
 * 退出码：0 = 全部通过；1 = 有失败。
 */

#include <stdio.h>
#include <string.h>

#include "wd_anchor.h"
#include "wd_crc32.h"
#include "wd_vbus.h"

#include "fake_media.h"

static int g_checks   = 0;
static int g_failures = 0;

#define CHECK(cond)                                                     \
    do {                                                                \
        g_checks++;                                                     \
        if (!(cond)) {                                                  \
            g_failures++;                                               \
            printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);    \
        }                                                              \
    } while (0)

#define HDR_SIZE  ((uint32_t)sizeof(wd_frame_hdr_t))
#define PAYLOAD   16u
#define FRAME     (HDR_SIZE + PAYLOAD) /* 100 */

typedef struct {
    fake_bulk_t bulk;
    fake_small_t fram;
    uint8_t bulk_mem[4096];
    uint8_t fram_mem[2u * WD_ANCHOR_SLOT_SIZE];
    wd_vbus_t bus;
} venv_t;

static void venv_init(venv_t *v)
{
    memset(v->bulk_mem, 0xFF, sizeof(v->bulk_mem));
    memset(v->fram_mem, 0xFF, sizeof(v->fram_mem));
    fm_bulk_attach(&v->bulk, v->bulk_mem, (uint32_t)sizeof(v->bulk_mem),
                   512u, 1u);
    fm_small_attach(&v->fram, v->fram_mem, (uint32_t)sizeof(v->fram_mem));
}

static wd_status_t venv_boot(venv_t *v)
{
    return wd_vbus_init(&v->bus, &v->bulk.media, 0u, 4096u, &v->fram.media);
}

static void make_payload(uint8_t *p, uint32_t seq)
{
    memset(p, 0, PAYLOAD);
    p[0] = 'r';
    p[1] = 'e';
    p[2] = 'c';
    p[3] = (uint8_t)(seq & 0xFFu);
    p[4] = (uint8_t)((seq >> 8) & 0xFFu);
    p[5] = (uint8_t)((seq >> 16) & 0xFFu);
    p[6] = (uint8_t)((seq >> 24) & 0xFFu);
}

static wd_status_t seal_one(venv_t *v)
{
    uint8_t p[PAYLOAD];
    uint32_t frame_seq = v->bus.reg.chain.seq + 1u;

    make_payload(p, frame_seq);
    return wd_vbus_seal(&v->bus, 1000u + v->bus.reg.chain.seq, p, PAYLOAD);
}

static void payload_check_cb(uint32_t seq, uint32_t ts, const void *payload,
                             size_t len, const uint8_t hash[WD_HASH_LEN],
                             void *user)
{
    int *ok = (int *)user;
    uint8_t want[PAYLOAD];

    (void)ts;
    (void)hash;
    if (len != PAYLOAD) {
        *ok = 0;
        return;
    }
    make_payload(want, seq);
    if (memcmp(want, payload, PAYLOAD) != 0) {
        *ok = 0;
    }
}

/* read + 深验（链/连续/内容）+ 计数 */
static void read_verify(venv_t *v, uint32_t *count_out)
{
    fm_collect_t c;
    int content_ok = 1;

    fm_collect_reset(&c, 0u, 1000u, 0);
    CHECK(wd_vbus_read(&v->bus, 0u, fm_collect_cb, &c) == WD_OK);
    CHECK(c.ok == 1);
    CHECK(wd_vbus_read(&v->bus, 0u, payload_check_cb, &content_ok) == WD_OK);
    CHECK(content_ok == 1);
    if (count_out != NULL) {
        *count_out = c.count;
    }
}

/* =========================================================================
 * D1 快乐路径
 * ====================================================================== */
static void test_happy_path(void)
{
    venv_t v;
    uint32_t count = 0;
    uint32_t broken = 0xFFFFFFFFu;

    venv_init(&v);
    CHECK(venv_boot(&v) == WD_OK);
    CHECK(v.bus.read_only == 0);

    CHECK(seal_one(&v) == WD_OK);
    CHECK(wd_vbus_sync(&v.bus) == WD_OK);
    CHECK(seal_one(&v) == WD_OK);
    CHECK(wd_vbus_sync(&v.bus) == WD_OK);
    CHECK(seal_one(&v) == WD_OK);
    CHECK(wd_vbus_sync(&v.bus) == WD_OK);
    read_verify(&v, &count);
    CHECK(count == 3u);

    CHECK(wd_vbus_verify(&v.bus, &broken) == WD_OK);
    CHECK(broken == 0u);

    /* reboot 后续写，seq 连续 */
    CHECK(venv_boot(&v) == WD_OK);
    CHECK(v.bus.read_only == 0);
    CHECK(v.bus.reg.chain.seq == 3u);
    CHECK(wd_vbus_verify(&v.bus, &broken) == WD_OK);
    CHECK(seal_one(&v) == WD_OK);
    CHECK(wd_vbus_sync(&v.bus) == WD_OK);
    read_verify(&v, &count);
    CHECK(count == 4u);
}

/* =========================================================================
 * D2 锚点被擦 + 有帧 → 降级只读 → reclaim 自愈
 * ====================================================================== */
static void test_degraded_readonly(void)
{
    venv_t v;
    uint32_t count = 0;

    venv_init(&v);
    CHECK(venv_boot(&v) == WD_OK);
    CHECK(seal_one(&v) == WD_OK);
    CHECK(wd_vbus_sync(&v.bus) == WD_OK);
    CHECK(seal_one(&v) == WD_OK);
    CHECK(wd_vbus_sync(&v.bus) == WD_OK);

    /* 攻击/故障：锚点双槽被擦（如 FRAM 电涌）→ 无提交点 */
    memset(v.fram_mem, 0xFF, sizeof(v.fram_mem));

    /* reboot：退回扫描模式，争只读访问 */
    CHECK(venv_boot(&v) == WD_OK);
    CHECK(v.bus.read_only == 1);
    CHECK(v.bus.init_error == WD_OK);
    CHECK(v.bus.reg.anchor_ok == 0);

    /* 只读纪律：seal/sync 拒写，read 仍可用（只读不放大风险） */
    CHECK(seal_one(&v) == WD_ERR_DEGRADED);
    CHECK(wd_vbus_sync(&v.bus) == WD_ERR_DEGRADED);
    read_verify(&v, &count);
    CHECK(count == 2u);

    /* reclaim 是唯一自愈出口：整区擦除 + 重锚 → 退出降级 */
    CHECK(wd_vbus_reclaim(&v.bus, 2u) == WD_OK);
    CHECK(v.bus.read_only == 0);
    CHECK(seal_one(&v) == WD_OK);
    CHECK(wd_vbus_sync(&v.bus) == WD_OK);
    read_verify(&v, &count);
    CHECK(count == 1u); /* reclaim 后新区间第一帧（序号 3，单调不回退） */

    /* reboot 后锚点路径恢复正常（自愈是真的，不是内存态幻觉） */
    CHECK(venv_boot(&v) == WD_OK);
    CHECK(v.bus.read_only == 0);
    CHECK(v.bus.reg.anchor_ok == 1);
    read_verify(&v, &count);
    CHECK(count == 1u);
}

/* =========================================================================
 * D3 提交区篡改 → init 锁死（含 reclaim 拒绝擦证据）
 * ====================================================================== */
static void test_locked_on_tamper(void)
{
    venv_t v;
    uint32_t broken = 0xFFFFFFFFu;
    uint32_t i;

    venv_init(&v);
    CHECK(venv_boot(&v) == WD_OK);
    for (i = 0; i < 3u; i++) {
        CHECK(seal_one(&v) == WD_OK);
        CHECK(wd_vbus_sync(&v.bus) == WD_OK);
    }
    /* 篡改已提交区中段 payload（锚点路径 replay 检出） */
    v.bulk_mem[1u * FRAME + HDR_SIZE] ^= 0xFFu;

    /* reboot：不退回扫描模式静默服务前缀——整体锁死等运维 */
    CHECK(venv_boot(&v) == WD_ERR_CHAIN_BROKEN);
    CHECK(v.bus.init_error == WD_ERR_CHAIN_BROKEN);
    CHECK(v.bus.read_only == 1);

    /* 锁死态所有入口返 CHAIN_BROKEN（含 reclaim：断链是取证对象） */
    CHECK(seal_one(&v) == WD_ERR_CHAIN_BROKEN);
    CHECK(wd_vbus_sync(&v.bus) == WD_ERR_CHAIN_BROKEN);
    CHECK(wd_vbus_read(&v.bus, 0u, fm_collect_cb, NULL) ==
          WD_ERR_CHAIN_BROKEN);
    CHECK(wd_vbus_verify(&v.bus, &broken) == WD_ERR_CHAIN_BROKEN);
    CHECK(wd_vbus_reclaim(&v.bus, 3u) == WD_ERR_CHAIN_BROKEN);
}

/* =========================================================================
 * D4 活总线下中段洞 → verify CHAIN_BROKEN + broken_seq=0
 *
 * 攻击模型：不重启，直接在活总线上抹掉中段某帧 magic。replay 语义里
 * 「坏 magic = 写前沿」会停在该帧之前并返 OK（它以为后半是未提交污染）——
 * 单靠 replay 这个洞就静默通过了；read_from 的连续性强校验（scan 到
 * write_ptr 必须全帧）在这里现形。
 * ====================================================================== */
static void test_live_bus_hole(void)
{
    venv_t v;
    uint32_t broken = 0xFFFFFFFFu;
    uint32_t count = 0;
    uint32_t i;

    venv_init(&v);
    CHECK(venv_boot(&v) == WD_OK);
    for (i = 0; i < 4u; i++) {
        CHECK(seal_one(&v) == WD_OK);
        CHECK(wd_vbus_sync(&v.bus) == WD_OK);
    }
    CHECK(wd_vbus_verify(&v.bus, &broken) == WD_OK);

    /* 抹第 3 帧（idx 2）magic：锚点/提交点未动，活总线上制造洞 */
    v.bulk_mem[2u * FRAME] ^= 0xFFu;

    /* verify 必须报洞：① replay 会漏（前沿语义）→ ② 连续性强校验抓住 */
    CHECK(wd_vbus_verify(&v.bus, &broken) == WD_ERR_CHAIN_BROKEN);
    CHECK(broken == 0u); /* 洞型损坏无法定位序号，诚实置 0 */
    /* 直接 read 同样拒绝吐出可疑数据 */
    CHECK(wd_vbus_read(&v.bus, 0u, fm_collect_cb, &count) ==
          WD_ERR_CHAIN_BROKEN);

    /* 还原后恢复（证明是洞被检出，不是状态被污染） */
    v.bulk_mem[2u * FRAME] ^= 0xFFu;
    CHECK(wd_vbus_verify(&v.bus, &broken) == WD_OK);
    read_verify(&v, &count);
    CHECK(count == 4u);
}

/* =========================================================================
 * D5 活总线哈希篡改 → verify 精确定位 broken_seq
 * ====================================================================== */
static void test_live_bus_tamper(void)
{
    venv_t v;
    uint32_t broken = 0xFFFFFFFFu;
    uint32_t i;

    venv_init(&v);
    CHECK(venv_boot(&v) == WD_OK);
    for (i = 0; i < 4u; i++) {
        CHECK(seal_one(&v) == WD_OK);
        CHECK(wd_vbus_sync(&v.bus) == WD_OK);
    }
    /* 改第 3 帧 payload → 封印失配，可定位到 seq=3 */
    v.bulk_mem[2u * FRAME + HDR_SIZE + 4u] ^= 0x01u;
    CHECK(wd_vbus_verify(&v.bus, &broken) == WD_ERR_CHAIN_BROKEN);
    CHECK(broken == 3u);
}

/* =========================================================================
 * D6 正常态 reclaim：部分拒绝 / 整区后继续写
 * ====================================================================== */
static void test_reclaim_normal(void)
{
    venv_t v;
    uint32_t count = 0;
    uint32_t i;

    venv_init(&v);
    CHECK(venv_boot(&v) == WD_OK);
    for (i = 0; i < 3u; i++) {
        CHECK(seal_one(&v) == WD_OK);
        CHECK(wd_vbus_sync(&v.bus) == WD_OK);
    }
    /* 部分回收拒绝 */
    CHECK(wd_vbus_reclaim(&v.bus, 2u) == WD_ERR_INVALID_ARG);
    /* 整区回收后总线仍正常可写 */
    CHECK(wd_vbus_reclaim(&v.bus, 3u) == WD_OK);
    CHECK(v.bus.read_only == 0);
    CHECK(seal_one(&v) == WD_OK);
    CHECK(wd_vbus_sync(&v.bus) == WD_OK);
    read_verify(&v, &count);
    CHECK(count == 1u);

    /* reboot 验证重锚真实生效 */
    CHECK(venv_boot(&v) == WD_OK);
    CHECK(v.bus.reg.anchor_ok == 1);
    read_verify(&v, &count);
    CHECK(count == 1u);
}

int main(void)
{
    printf("=== S1-4 测试：虚拟总线（降级只读纪律）===\n");
    test_happy_path();
    test_degraded_readonly();
    test_locked_on_tamper();
    test_live_bus_hole();
    test_live_bus_tamper();
    test_reclaim_normal();
    printf("=== 结果: %d checks, %d failures ===\n", g_checks, g_failures);
    return (g_failures == 0) ? 0 : 1;
}
