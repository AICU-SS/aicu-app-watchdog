/*
 * tests/test_bus_endpoint.c - watchdog 域总线 endpoint（bridge 层）测试
 *
 * 治理轮（2026-12-15）新增。锁定 bridge 层行为（与 wd_dwregion 的真实语义对齐）：
 *   [1] 首启引导：FRAM 未编程（双槽 0xFF）+ 空区 = 清白之身 → 可写（read_only=false）
 *       —— 这是 dwregion 的既定语义，不是故障；
 *   [2] 降级如实上报：已有帧但锚点被擦（擦锚点攻击/介质异常）→ read_only=true，
 *       PING/STATUS 必须如实报，不许「看起来正常」；
 *   [3] 总线五条运营指令里 watchdog 无对应语义的（ARM/DISARM/SET_*）明确拒绝
 *       —— 静默接受会让前端以为布防了而实际没人管；
 *   [4] 未知指令 → -1；参数过多/非十进制/溢出 → -1（不猜、不截断）；
 *   [5] ACK 无待应答通知 → -2（域执行失败，错误码透出）；
 *   [6] RECLAIM 是降级只读的唯一自愈出口：回收后 read_only 转 false；
 *   [7] 分层纪律：写路径仍只有 wd_vbus（本层经 wd_session 下探，不直接碰介质）。
 *
 * 构建：make endpoint && ./endpoint
 */

#include <stdio.h>
#include <string.h>

#include "fake_media.h"
#include "wd_bus_endpoint.h"
#include "wd_session.h"
#include "wd_vbus.h"

#define BULK_CAP   (64u * 1024u)
#define SMALL_CAP  512u
#define BASE_OFF   0u
#define LIMIT_OFF  BULK_CAP

static uint8_t g_bulk[BULK_CAP];
static uint8_t g_small[SMALL_CAP];

static int g_checks = 0;
static int g_failures = 0;

#define CHECK(cond)                                                  \
    do {                                                             \
        g_checks++;                                                  \
        if (!(cond)) {                                               \
            g_failures++;                                            \
            printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);  \
        }                                                            \
    } while (0)

static char g_out[512];
static fake_bulk_t g_fb;
static fake_small_t g_fs;

static int run(wd_bus_ctx_t *ctx, const char *cmd)
{
    memset(g_out, 0, sizeof g_out);
    return wd_bus_handle_cmd(ctx, cmd, strlen(cmd), g_out, sizeof g_out);
}

static wd_status_t open_session(wd_session_t *s)
{
    return wd_session_init(s, &g_fb.media, BASE_OFF, LIMIT_OFF, &g_fs.media);
}

int main(void)
{
    wd_session_t sess;
    wd_bus_ctx_t ctx;
    int rc;

    printf("=== watchdog 域总线 endpoint（bridge 层）===\n");

    memset(g_bulk, 0xFF, sizeof g_bulk);   /* 全新 NAND：擦除态 */
    memset(g_small, 0xFF, sizeof g_small); /* 全新 FRAM：未编程 */
    fm_bulk_attach(&g_fb, g_bulk, BULK_CAP, 4096u, 1u);
    fm_small_attach(&g_fs, g_small, SMALL_CAP);

    /* ---------- [1] 首启引导：清白之身可写 ---------- */
    CHECK(open_session(&sess) == WD_OK);
    wd_bus_init(&ctx, &sess);
    ctx.device_ts_ms = 1700000000u;

    rc = wd_bus_ping(&ctx, g_out, sizeof g_out);
    CHECK(rc > 0);
    CHECK(strstr(g_out, "\"ok\":true") != NULL);
    CHECK(strstr(g_out, "\"read_only\":false") != NULL);
    CHECK(strstr(g_out, "\"head\":\"") != NULL);

    rc = wd_bus_status(&ctx, g_out, sizeof g_out);
    CHECK(rc > 0);
    CHECK(strstr(g_out, "\"head_seq\":0") != NULL);
    CHECK(strstr(g_out, "\"sealed\":0") != NULL);

    /* PING 走总线规范 token（精确全等） */
    rc = run(&ctx, "PING");
    CHECK(rc > 0);
    CHECK(strstr(g_out, "\"ok\":true") != NULL);

    /* ---------- 落一帧（经 wd_vbus：唯一写入口）---------- */
    CHECK(wd_vbus_seal(&sess.vbus, 1700000001u, "hb=72", 5u) == WD_OK);
    CHECK(wd_vbus_sync(&sess.vbus) == WD_OK);

    rc = run(&ctx, "PING");
    CHECK(rc > 0);
    CHECK(strstr(g_out, "\"head_seq\":1") != NULL);
    CHECK(strstr(g_out, "\"head\":\"0000000000000000") == NULL); /* 链尾非零 */

    /* 重启：锚点完好 → 仍可写，seq 从锚点恢复 */
    CHECK(open_session(&sess) == WD_OK);
    wd_bus_init(&ctx, &sess);
    ctx.device_ts_ms = 1700000002u;
    rc = run(&ctx, "STATUS");
    CHECK(rc > 0);
    CHECK(strstr(g_out, "\"head_seq\":1") != NULL);
    CHECK(strstr(g_out, "\"read_only\":false") != NULL);

    /* ---------- [2] 擦锚点：有帧无提交点 → 降级只读 ---------- */
    memset(g_small, 0xFF, sizeof g_small);
    CHECK(open_session(&sess) == WD_OK);
    wd_bus_init(&ctx, &sess);
    ctx.device_ts_ms = 1700000003u;

    rc = run(&ctx, "PING");
    CHECK(rc > 0);
    CHECK(strstr(g_out, "\"read_only\":true") != NULL);
    CHECK(strstr(g_out, "\"head_seq\":1") != NULL); /* 帧仍在，读得出 */

    rc = run(&ctx, "STATUS");
    CHECK(rc > 0);
    CHECK(strstr(g_out, "\"read_only\":true") != NULL);

    /* ---------- [3] watchdog 域无对应语义的运营指令明确拒绝 ---------- */
    rc = run(&ctx, "ARM");
    CHECK(rc == -2);
    CHECK(strstr(g_out, "unsupported_in_watchdog_domain") != NULL);

    rc = run(&ctx, "DISARM");
    CHECK(rc == -2);

    rc = run(&ctx, "SET_THRESHOLD 80");
    CHECK(rc == -2);

    /* ---------- [4] 未知/畸形指令 ---------- */
    rc = run(&ctx, "BOGUS");
    CHECK(rc == -1);
    CHECK(strstr(g_out, "unknown_cmd") != NULL);

    rc = run(&ctx, "");
    CHECK(rc == -1);

    rc = run(&ctx, "STATUS 1 2 3 4");      /* 参数过多（>4 段） */
    CHECK(rc == -1);

    rc = run(&ctx, "RECLAIM");             /* 缺参数 */
    CHECK(rc == -1);

    rc = run(&ctx, "RECLAIM 0x10");        /* 非十进制：不猜 */
    CHECK(rc == -1);

    rc = run(&ctx, "RECLAIM 99999999999"); /* 溢出：不猜 */
    CHECK(rc == -1);

    rc = run(&ctx, "ACK 00 1");            /* 哈希长度非法 */
    CHECK(rc == -1);

    /* ---------- [5] ACK 无待应答 → 域执行失败 ---------- */
    rc = run(&ctx, "ACK "
                  "00112233445566778899aabbccddeeff"
                  "00112233445566778899aabbccddeeff 1");
    CHECK(rc == -2);
    CHECK(strstr(g_out, "\"ok\":false") != NULL);

    /* ---------- [6] RECLAIM 自愈：降级只读 → 可写 ---------- */
    rc = run(&ctx, "RECLAIM 1");
    CHECK(rc > 0);
    CHECK(strstr(g_out, "\"read_only\":false") != NULL);

    rc = run(&ctx, "PING");
    CHECK(rc > 0);
    CHECK(strstr(g_out, "\"read_only\":false") != NULL);

    /* 自愈后能继续写：证明 bridge 没有破坏唯一写入口 */
    CHECK(wd_vbus_seal(&sess.vbus, 1700000004u, "hb=75", 5u) == WD_OK);
    CHECK(wd_vbus_sync(&sess.vbus) == WD_OK);

    /* ---------- [7] 空上下文防护 ---------- */
    {
        wd_bus_ctx_t none;
        wd_bus_init(&none, NULL);
        CHECK(wd_bus_ping(&none, g_out, sizeof g_out) == -1);
        CHECK(wd_bus_status(&none, g_out, sizeof g_out) == -1);
        CHECK(wd_bus_handle_cmd(NULL, "PING", 4, g_out, sizeof g_out) == -1);
        CHECK(wd_bus_handle_cmd(&ctx, NULL, 0, g_out, sizeof g_out) == -1);
        CHECK(wd_bus_handle_cmd(&ctx, "PING", 4, NULL, 16) == -1);
    }

    printf("=== 结果: %d checks, %d failures ===\n", g_checks, g_failures);
    return (g_failures == 0) ? 0 : 1;
}
