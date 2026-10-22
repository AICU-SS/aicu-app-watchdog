/*
 * test_s1.c - S1-1 链式哈希测试套件（x86）
 *
 * 覆盖：
 *   1) SHA-256 KAT v1 全向量对拍（解析 x86-emu/kat/sha256-v1.txt 运行时比对，
 *      非抄录）——含 55/56/63/64/65/119/120 分块边界 + 1000B 多块压力。
 *      纪律来源：TASKS §4 第 8 条（初始常量不得凭记忆书写）。
 *   2) 链式语义：genesis 全零、append 推进、verify 自洽、翻字节必失配。
 *   3) 介质重放（wd_chain_replay）：干净链通过 / 中段篡改定位 seq /
 *      坏 magic 视为写前沿（污染交锚点层）/ 半帧不停摆。
 *
 * 构建与运行（见 firmware/README.md）：
 *   gcc -std=c11 -Wall -Wextra -Wpedantic -I../firmware/inc \
 *       test_s1.c ../firmware/src/wd_sha256.c ../firmware/src/wd_chain.c \
 *       -o test_s1 && ./test_s1
 *
 * 退出码：0 = 全部通过；1 = 有失败。
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "wd_chain.h"
#include "wd_sha256.h"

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

/* -------------------------------------------------------------------------
 * KAT 文件解析（name | len | input | expected）
 * input 规则（KAT 文件头）：可打印原样（带引号字面量）；不可打印/重复用
 * "A" x 55 这类表达式，本测试只支持文件实际出现的两类："" 与 "A" x N。
 * 只解析 [vectors] 段的向量行——[format] 等说明段也含管道符，须段门挡住。
 * ---------------------------------------------------------------------- */

#define KAT_PATH "kat/sha256-v1.txt"

static int hexval(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* 解析 64 hex 到 32 字节；成功返回 0。
 * 注意循环界：32 字节 = 64 个 hex 字符，迭代 32 次（早年写成 64 次会读到
 * 字符串 NUL 终止符，hexval 返回 -1，全部向量误判「expected 非法」）。 */
static int parse_hex32(const char *hex, uint8_t out[WD_SHA256_LEN])
{
    int i;
    if (strlen(hex) < 2 * WD_SHA256_LEN) return -1;
    for (i = 0; i < (int)WD_SHA256_LEN; i++) {
        int hi = hexval(hex[i * 2]);
        int lo = hexval(hex[i * 2 + 1]);
        if (hi < 0 || lo < 0) return -1;
        out[i] = (uint8_t)((hi << 4) | lo);
    }
    return 0;
}

/* 去首尾空白（空格/制表符；顺带吃掉 CRLF 文件的 \r，防混进 expected） */
static char *trim(char *s)
{
    char *e;
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') s++;
    if (*s == '\0') return s;
    e = s + strlen(s) - 1;
    while (e > s && (*e == ' ' || *e == '\t' || *e == '\r' || *e == '\n')) e--;
    e[1] = '\0';
    return s;
}

/* 生成 KAT input 描述对应的字节序列；返回长度，-1 = 不支持（判失败，不跳过） */
static int build_kat_input(const char *desc, uint8_t *buf, size_t cap)
{
    /* 先判 "A" x N 重复串：它形如带引号，若先走引号分支会被当成长度 1
     * 的字面量（strrchr 找到第二个引号即止）——分支顺序是负载的。 */
    {
        const char *x = strstr(desc, "\" x ");
        if (x != NULL) {
            const char *q1 = strchr(desc, '"');
            char fill;
            long n;
            char *endp;
            size_t i;
            if (q1 == NULL || q1 > x || q1[1] == '\0') return -1;
            fill = q1[1];
            n = strtol(x + 4, &endp, 10);
            if (endp == x + 4 || n < 0 || (size_t)n > cap) return -1;
            for (i = 0; i < (size_t)n; i++) buf[i] = (uint8_t)fill;
            return (int)n;
        }
    }
    /* 形如 "..." 的引号字面量（转义仅需处理本文件用不到的 \"，故不实现） */
    if (desc[0] == '"') {
        const char *end = strrchr(desc, '"');
        size_t n;
        if (end == NULL || end == desc) return -1;
        n = (size_t)(end - desc - 1);
        if (n > cap) return -1;
        memcpy(buf, desc + 1, n);
        return (int)n;
    }
    return -1;
}

/* 逐行跑 KAT：返回通过数；任一项不符即计入失败 */
static int run_kat(void)
{
    FILE *f = fopen(KAT_PATH, "r");
    char line[512];
    int passed = 0;
    int in_vectors = 0; /* 段门：只有 [vectors] 之后的行才是向量 */

    if (f == NULL) {
        printf("  FAIL 打不开 %s（KAT 纪律：必须同仓对拍，缺失即失败）\n", KAT_PATH);
        g_failures++;
        return 0;
    }
    while (fgets(line, sizeof(line), f) != NULL) {
        char name[64], lendesc[32], input[256], expected[80];
        uint8_t in[2048];
        uint8_t want[WD_SHA256_LEN];
        uint8_t got[WD_SHA256_LEN];
        char gothex[65];
        long declared_len;
        int n, i;
        char *s, *e, *p, *x;

        if (line[0] == '[') {
            in_vectors = (strncmp(line, "[vectors]", 9) == 0);
            continue;
        }
        if (line[0] == '#' || line[0] == '\n' || !in_vectors) continue;
        /* 字段: name | len | input | expected */
        if (sscanf(line, "%63[^|]|%31[^|]|%255[^|]|%79[^\n]", name, lendesc, input, expected) != 4) {
            continue;
        }
        /* 去首尾空白 */
        s = trim(name); e = trim(lendesc); p = trim(input); x = trim(expected);
        declared_len = strtol(e, NULL, 10);
        n = build_kat_input(p, in, sizeof(in));
        if (n < 0 || declared_len != n) {
            printf("  FAIL KAT 解析/长度不符: %s（声明 %ld 实际 %d）\n", s, declared_len, n);
            g_failures++;
            continue;
        }
        if (parse_hex32(x, want) != 0) {
            printf("  FAIL KAT expected 非法: %s\n", s);
            g_failures++;
            continue;
        }
        wd_sha256(in, (size_t)n, got);
        for (i = 0; i < 32; i++) sprintf(gothex + i * 2, "%02x", got[i]);
        g_checks++;
        if (memcmp(got, want, WD_SHA256_LEN) == 0) {
            passed++;
        } else {
            g_failures++;
            printf("  FAIL KAT %s: got %s want %s\n", s, gothex, x);
        }
    }
    fclose(f);
    return passed;
}

/* -------------------------------------------------------------------------
 * 内存介质 fake（replay 用）：RAM 缓冲 + 读写擦同步
 * ---------------------------------------------------------------------- */

#define FAKE_CAP 4096u

static uint8_t g_fake_mem[FAKE_CAP];
static uint32_t g_fake_len; /* 已写字节数 = end_offset */

static wd_status_t fake_read(void *ctx, uint32_t offset, void *buf, size_t len)
{
    (void)ctx;
    if (offset + (uint32_t)len > FAKE_CAP) return WD_ERR_IO;
    memcpy(buf, g_fake_mem + offset, len);
    return WD_OK;
}

static wd_status_t fake_write(void *ctx, uint32_t offset, const void *buf, size_t len)
{
    (void)ctx;
    if (offset + (uint32_t)len > FAKE_CAP) return WD_ERR_IO;
    memcpy(g_fake_mem + offset, buf, len);
    if (offset + (uint32_t)len > g_fake_len) g_fake_len = offset + (uint32_t)len;
    return WD_OK;
}

static wd_status_t fake_erase(void *ctx, uint32_t offset, size_t len)
{
    (void)ctx;
    if (offset + (uint32_t)len > FAKE_CAP) return WD_ERR_IO;
    memset(g_fake_mem + offset, 0xFF, len);
    return WD_OK;
}

static wd_status_t fake_sync(void *ctx) { (void)ctx; return WD_OK; }

static wd_media_t fake_media(void)
{
    wd_media_t m;
    m.read = fake_read; m.write = fake_write; m.erase = fake_erase;
    m.sync = fake_sync; m.ctx = NULL; m.capacity = FAKE_CAP;
    m.erase_block = 512u; m.write_unit = 1u;
    return m;
}

/* 帧布局辅助（S1-2 dwregion 落地前，测试自行按 wd_types.h 布局写帧） */
static uint32_t crc32_calc(const void *data, size_t len)
{
    /* 简单位级 CRC-32（IEEE），仅测试用；生产帧写路径属 S1-2 */
    static uint32_t table[256];
    static int inited = 0;
    const uint8_t *p = (const uint8_t *)data;
    uint32_t crc = 0xFFFFFFFFu;
    size_t i;
    int j;
    if (!inited) {
        for (i = 0; i < 256; i++) {
            uint32_t c = (uint32_t)i;
            for (j = 0; j < 8; j++) c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            table[i] = c;
        }
        inited = 1;
    }
    for (i = 0; i < len; i++) crc = table[(crc ^ p[i]) & 0xFFu] ^ (crc >> 8);
    return crc ^ 0xFFFFFFFFu;
}

/* 向介质追加一帧（返回新写指针；调用方维护链上一步的哈希） */
static uint32_t frame_append(const wd_media_t *m, uint32_t off, uint32_t seq,
                              const uint8_t prev[WD_HASH_LEN],
                              const void *payload, uint32_t len)
{
    wd_frame_hdr_t hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.magic = WD_FRAME_MAGIC;
    hdr.seq = seq;
    hdr.len = len;
    hdr.ts = 1700000000u + seq;
    memcpy(hdr.prev_hash, prev, WD_HASH_LEN);
    /* self_hash = H(prev || payload)，与 wd_chain_append 同构造 */
    {
        uint8_t head[WD_HASH_LEN];
        memcpy(head, prev, WD_HASH_LEN);
        {
            wd_sha256_ctx ctx;
            wd_sha256_init(&ctx);
            wd_sha256_update(&ctx, head, WD_HASH_LEN);
            wd_sha256_update(&ctx, payload, len);
            wd_sha256_final(&ctx, hdr.self_hash);
        }
    }
    hdr.crc32 = crc32_calc(payload, len);
    m->write(m->ctx, off, &hdr, sizeof(hdr));
    m->write(m->ctx, off + (uint32_t)sizeof(hdr), payload, len);
    return off + (uint32_t)sizeof(hdr) + len;
}

/* =========================================================================
 * 1) SHA-256 KAT v1
 * ======================================================================= */

static void test_sha256_kat(void)
{
    int n = run_kat();
    printf("[wd_sha256] KAT v1 对拍: %d 项通过\n", n);
    CHECK(n >= 12); /* 文件现有 12 条向量，缺一即失败（run_kat 会计失败） */
}

/* =========================================================================
 * 2) 链式内存态语义
 * ======================================================================= */

static void test_chain_memory(void)
{
    wd_chain_t ch;
    uint8_t zero[WD_HASH_LEN];
    uint8_t p1[] = "heart=72bpm,rr=833ms";
    uint8_t p2[] = "heart=141bpm,rr=425ms";
    uint8_t h1[WD_HASH_LEN], h2[WD_HASH_LEN];
    wd_status_t st;

    printf("[wd_chain] 内存态语义\n");

    memset(zero, 0, sizeof(zero));
    st = wd_chain_init(&ch);
    CHECK(st == WD_OK);
    CHECK(memcmp(ch.head, zero, WD_HASH_LEN) == 0); /* genesis 全零 */
    CHECK(ch.seq == 0);

    st = wd_chain_append(&ch, p1, sizeof(p1));
    CHECK(st == WD_OK);
    CHECK(ch.seq == 1);
    memcpy(h1, ch.head, WD_HASH_LEN);
    CHECK(memcmp(h1, zero, WD_HASH_LEN) != 0); /* 非零 = 真的算了 */

    st = wd_chain_append(&ch, p2, sizeof(p2));
    CHECK(st == WD_OK);
    CHECK(ch.seq == 2);
    memcpy(h2, ch.head, WD_HASH_LEN);
    CHECK(memcmp(h2, h1, WD_HASH_LEN) != 0); /* 链在推进 */

    /* verify 自洽：h1 接 p2 应得 h2 */
    st = wd_chain_verify(h1, p2, sizeof(p2), h2);
    CHECK(st == WD_OK);

    /* 篡改：payload 翻一字节 → 必失配 */
    p2[6] = (uint8_t)(p2[6] == 'z' ? 'y' : 'z');
    st = wd_chain_verify(h1, p2, sizeof(p2), h2);
    CHECK(st == WD_ERR_CHAIN_BROKEN);
    p2[6] = (uint8_t)(p2[6] == 'z' ? 'y' : 'z'); /* 还原 */

    /* 错 prev：用 h2 当 p1 的 prev → 失配 */
    st = wd_chain_verify(h2, p1, sizeof(p1), h1);
    CHECK(st == WD_ERR_CHAIN_BROKEN);

    /* 空 payload 合法（len=0）：链仍推进 */
    st = wd_chain_append(&ch, NULL, 0);
    CHECK(st == WD_OK);
    CHECK(ch.seq == 3);

    /* 参数守卫 */
    CHECK(wd_chain_init(NULL) == WD_ERR_INVALID_ARG);
    CHECK(wd_chain_append(NULL, p1, 1) == WD_ERR_INVALID_ARG);
    CHECK(wd_chain_append(&ch, NULL, 5) == WD_ERR_INVALID_ARG);
    CHECK(wd_chain_verify(NULL, p1, 1, h1) == WD_ERR_INVALID_ARG);
    CHECK(wd_chain_verify(h1, p1, 1, NULL) == WD_ERR_INVALID_ARG);

    /* 确定性与初始化幂等：同序列两次 → 同链 */
    {
        wd_chain_t a, b;
        wd_chain_init(&a); wd_chain_init(&b);
        wd_chain_append(&a, p1, sizeof(p1));
        wd_chain_append(&b, p1, sizeof(p1));
        CHECK(memcmp(a.head, b.head, WD_HASH_LEN) == 0);
    }
}

/* =========================================================================
 * 3) 介质重放
 * ======================================================================= */

static void test_chain_replay(void)
{
    wd_media_t m = fake_media();
    uint8_t prev[WD_HASH_LEN];
    uint32_t off;
    uint32_t broken = 0xFFFFFFFFu;
    wd_status_t st;
    int i;

    printf("[wd_chain] 介质重放\n");

    /* 干净链：5 帧 */
    memset(g_fake_mem, 0xFF, sizeof(g_fake_mem));
    g_fake_len = 0;
    memset(prev, 0, WD_HASH_LEN);
    off = 0;
    for (i = 0; i < 5; i++) {
        uint8_t pl[16];
        memset(pl, 'a' + i, sizeof(pl));
        off = frame_append(&m, off, (uint32_t)(i + 1), prev, pl, (uint32_t)sizeof(pl));
        {
            /* 推进 prev：与帧内 self_hash 一致（等价 chain_step） */
            wd_sha256_ctx ctx;
            wd_sha256_init(&ctx);
            wd_sha256_update(&ctx, prev, WD_HASH_LEN);
            wd_sha256_update(&ctx, pl, sizeof(pl));
            wd_sha256_final(&ctx, prev);
        }
    }
    st = wd_chain_replay(&m, 0, g_fake_len, &broken);
    CHECK(st == WD_OK);

    /* 中段篡改：翻第 3 帧 payload 首字节 → 定位 seq=3 */
    {
        uint32_t f3 = (uint32_t)(sizeof(wd_frame_hdr_t) + 16u) * 2u; /* 第 3 帧起点 */
        g_fake_mem[f3 + sizeof(wd_frame_hdr_t)] ^= 0x01u;
        broken = 0xFFFFFFFFu;
        st = wd_chain_replay(&m, 0, g_fake_len, &broken);
        CHECK(st == WD_ERR_CHAIN_BROKEN);
        CHECK(broken == 3u); /* 第 3 帧最先失配 */
        g_fake_mem[f3 + sizeof(wd_frame_hdr_t)] ^= 0x01u; /* 还原 */
    }

    /* 篡改 self_hash（伪造封印）→ 同帧检出。
     * 帧布局（wd_types.h，x86 无填充，sizeof=84）：
     *   magic/seq/len/ts 共 16B | prev_hash [16,48) | self_hash [48,80) | crc32 [80,84) */
    {
        uint32_t f2 = (uint32_t)(sizeof(wd_frame_hdr_t) + 16u) * 1u;
        g_fake_mem[f2 + 48u] ^= 0x80u; /* self_hash 首字节 */
        broken = 0xFFFFFFFFu;
        st = wd_chain_replay(&m, 0, g_fake_len, &broken);
        CHECK(st == WD_ERR_CHAIN_BROKEN);
        CHECK(broken == 2u);
        g_fake_mem[f2 + 48u] ^= 0x80u; /* 还原 */
    }

    /* 篡改 prev_hash（断链字段）→ 同帧检出。
     * 只验 self_hash 自洽抓不到这类篡改：改 prev_hash 不影响重算结果，
     * 但帧内记录与上一帧已断链——wd_chain_replay 校验一专门盯它。 */
    {
        uint32_t f2 = (uint32_t)(sizeof(wd_frame_hdr_t) + 16u) * 1u;
        g_fake_mem[f2 + 16u] ^= 0x01u; /* prev_hash 首字节 */
        broken = 0xFFFFFFFFu;
        st = wd_chain_replay(&m, 0, g_fake_len, &broken);
        CHECK(st == WD_ERR_CHAIN_BROKEN);
        CHECK(broken == 2u);
        g_fake_mem[f2 + 16u] ^= 0x01u; /* 还原 */
    }

    /* 坏 magic（写前沿/擦除区）→ 停止并判 OK（污染交锚点层） */
    {
        uint32_t f4 = (uint32_t)(sizeof(wd_frame_hdr_t) + 16u) * 3u;
        g_fake_mem[f4] ^= 0xFFu; /* 破坏 magic 首字节 */
        broken = 0xFFFFFFFFu;
        st = wd_chain_replay(&m, 0, g_fake_len, &broken);
        CHECK(st == WD_OK);
        g_fake_mem[f4] ^= 0xFFu; /* 还原 */
    }

    /* 半帧（end_offset 截到第 4 帧中部）→ 不判破，返回 OK */
    {
        uint32_t f4 = (uint32_t)(sizeof(wd_frame_hdr_t) + 16u) * 3u;
        broken = 0xFFFFFFFFu;
        st = wd_chain_replay(&m, 0, f4 + 8u, &broken);
        CHECK(st == WD_OK);
    }

    /* 参数守卫 */
    CHECK(wd_chain_replay(NULL, 0, 100, &broken) == WD_ERR_INVALID_ARG);
    CHECK(wd_chain_replay(&m, 100, 10, &broken) == WD_ERR_INVALID_ARG);
}

int main(void)
{
    printf("=== S1-1 测试：SHA-256 KAT + 链式哈希 ===\n");
    test_sha256_kat();
    test_chain_memory();
    test_chain_replay();
    printf("=== 结果: %d checks, %d failures ===\n", g_checks, g_failures);
    return (g_failures == 0) ? 0 : 1;
}
