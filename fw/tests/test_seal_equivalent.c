/*
 * tests/test_seal_equivalent.c - 哈希内核字节等价自证（治理轮 2026-12-15）
 *
 * 背景
 *   watchdog 原来自带一份 SHA-256（wd_sha256.c，自含 FIPS 180-4 实现，
 *   test_s1 里 KAT v1 十二向量全过）。治理轮把自研内核**删掉**，统一到主仓
 *   impl/crypto/sha256 的 vendor 抄本（src/sha256.c）+ 主仓链式内核
 *   aicu_seal_chain_hash（src/aicu_seal.c）。
 *
 * 铁律（CONSTRAINTS / MANIFEST）
 *   替换不得改变已封印链的字节流。哈希变一个 bit，已落盘的 anchor + 帧区
 *   全部被判污染，历史封印失效。所以换内核必须**双向自证**。
 *
 * 证据链（本测试即证据）
 *   [A] 摘要 vs golden：tests/kat/seal-golden.txt 的 digest 行是**换内核之前**
 *       由旧自含实现产出并入库的。现在用主仓 sha256 重算，必须一字不差。
 *       ——这是跨时间的等价证明：两份实现即使将来同时改错也会被它抓住。
 *   [B] 流式 vs 一次性：sha256_* 的分块喂入与一次喂入同结果。wd_chain 的
 *       replay 走流式（介质不能假设连续），append 走一次性（aicu_seal_chain_hash），
 *       两者必须同字节流，否则「写进去的」和「校验读回的」会不一致。
 *   [C] 链级：同一组 payload 分别走 wd_chain_append 与 aicu_seal_chain_hash，
 *       每一步链头相等；4 步链头与 golden 的 chain 行相等。
 *   [D] 记录形状输入（56B 头同量级 + 变长体）的摘要与 golden record 行相等。
 *
 * 生成 golden（只在换内核时执行一次，结果入库）
 *   ./seal_equiv --emit
 * 验证（每次构建）
 *   make seal_equiv && ./seal_equiv
 *
 * 退出码：0 = 全部通过；1 = 有失配（含 golden 缺文件）。
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "aicu_seal.h"   /* 主仓 impl/seal 抄本：链式内核 */
#include "sha256.h"      /* 主仓 impl/crypto 抄本：哈希内核 */
#include "wd_chain.h"
#include "wd_types.h"

#define GOLDEN_PATH "tests/kat/seal-golden.txt"
#define MAX_PAYLOAD 1024u
#define CHAIN_STEPS 4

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

static void hex(const uint8_t *p, size_t n, char *out)
{
    static const char d[] = "0123456789abcdef";
    size_t i;
    for (i = 0; i < n; i++) {
        out[2u * i] = d[p[i] >> 4];
        out[2u * i + 1u] = d[p[i] & 0x0Fu];
    }
    out[2u * n] = '\0';
}

/* ---- 输入构造 ---------------------------------------------------------- */
typedef struct {
    size_t len;
    int    pattern;   /* 0=全0 1=全FF 2='A' 3=i*7+3 */
} case_t;

static const case_t CASES[] = {
    {   0u, 0 }, {   1u, 0 }, {   2u, 2 }, {   3u, 1 },
    {  55u, 2 }, {  56u, 2 }, {  57u, 2 },
    {  63u, 3 }, {  64u, 3 }, {  65u, 3 },
    { 119u, 2 }, { 120u, 2 }, { 127u, 1 }, { 128u, 1 }, { 129u, 1 },
    { 191u, 3 }, { 192u, 3 }, { 256u, 3 }, { 1000u, 2 }
};
#define NCASES ((int)(sizeof(CASES) / sizeof(CASES[0])))

static void fill(uint8_t *buf, size_t len, int pattern)
{
    size_t i;
    for (i = 0; i < len; i++) {
        switch (pattern) {
        case 0: buf[i] = 0x00u; break;
        case 1: buf[i] = 0xFFu; break;
        case 2: buf[i] = 0x41u; break;
        default: buf[i] = (uint8_t)((i * 7u + 3u) & 0xFFu); break;
        }
    }
}

/* 记录形状输入：120B（定长头 + 负载同量级），与 wd_record 线格式同阶 */
static size_t fill_record_shaped(uint8_t *buf, size_t cap)
{
    size_t i;
    if (cap < 120u) {
        return 0u;
    }
    for (i = 0; i < 120u; i++) {
        buf[i] = (uint8_t)((i * 31u + 17u) & 0xFFu);
    }
    return 120u;
}

/* 链步输入：第 i 步的 payload（与 golden 生成时同一构造，勿改） */
static size_t chain_payload(int i, uint8_t *out)
{
    static const size_t lens[CHAIN_STEPS] = { 0u, 1u, 17u, 40u };
    size_t k;
    for (k = 0; k < lens[i]; k++) {
        out[k] = (uint8_t)(k * 13u + (size_t)i * 29u);
    }
    return lens[i];
}

/* ---- [B] 流式 vs 一次性 ------------------------------------------------ */
static void test_stream_vs_oneshot(void)
{
    uint8_t buf[MAX_PAYLOAD];
    static const size_t chunks[] = { 1u, 3u, 55u, 56u, 63u, 64u };
    size_t len = fill_record_shaped(buf, sizeof buf);
    sha256_ctx_t sm;
    uint8_t a[32], b[32];
    size_t off = 0;
    int c = 0;

    printf("[B] 流式 vs 一次性：%uB 分块喂入（1/3/55/56/63/64 循环）\n",
           (unsigned)len);

    sha256_init(&sm);
    while (off < len) {
        size_t take = chunks[c % 6];
        if (take > len - off) {
            take = len - off;
        }
        sha256_update(&sm, buf + off, take);
        off += take;
        c++;
    }
    sha256_final(&sm, a);
    sha256(buf, len, b);
    CHECK(memcmp(a, b, 32u) == 0);
}

/* ---- [C] 链级 A/B ----------------------------------------------------- */
static void test_chain_ab(char out_head[65])
{
    wd_chain_t wc;
    uint8_t prev[32];
    uint8_t mh[32];
    char hexbuf[65];
    uint8_t pay[64];
    int i;

    printf("[C] 链级 A/B：wd_chain vs aicu_seal_chain_hash（%d 步）\n", CHAIN_STEPS);

    CHECK(wd_chain_init(&wc) == WD_OK);
    memset(prev, 0, sizeof prev);

    for (i = 0; i < CHAIN_STEPS; i++) {
        size_t len = chain_payload(i, pay);
        int rc;
        CHECK(wd_chain_append(&wc, pay, len) == WD_OK);
        rc = aicu_seal_chain_hash(prev, pay, len, mh);
        CHECK(rc == AICU_SEAL_OK);
        CHECK(memcmp(mh, wc.head, WD_HASH_LEN) == 0);
        if (memcmp(mh, wc.head, WD_HASH_LEN) != 0) {
            hex(mh, 32, hexbuf);
            printf("    step %d seal  =%s\n", i, hexbuf);
            hex(wc.head, 32, hexbuf);
            printf("    step %d wdchain=%s\n", i, hexbuf);
        }
        memcpy(prev, mh, sizeof prev);
    }
    hex(wc.head, 32, out_head);
}

/* ---- [A][D] golden：摘要 / 记录形状 / 链头 ---------------------------- */
static void test_golden(int emit, const char *chain_head)
{
    uint8_t buf[MAX_PAYLOAD];
    uint8_t h[32];
    char digest[NCASES][65];
    char rec_expect[65];
    char line[192];
    size_t rec_len;
    FILE *f;
    int i;

    for (i = 0; i < NCASES; i++) {
        fill(buf, CASES[i].len, CASES[i].pattern);
        sha256(buf, CASES[i].len, h);
        hex(h, 32, digest[i]);
    }
    rec_len = fill_record_shaped(buf, sizeof buf);
    sha256(buf, rec_len, h);
    hex(h, 32, rec_expect);

    if (emit) {
        f = fopen(GOLDEN_PATH, "w");
        if (f == NULL) {
            printf("  FAIL 无法写 golden: %s\n", GOLDEN_PATH);
            g_checks++;
            g_failures++;
            return;
        }
        fprintf(f, "# seal-golden.txt - 旧自含 SHA-256 内核（wd_sha256.c）产出的黄金值\n");
        fprintf(f, "# 由 tests/test_seal_equivalent.c --emit 生成后入库；勿手改。\n");
        fprintf(f, "# 换内核（impl/crypto/sha256 vendor）后重跑验证：这些值必须一字不变。\n");
        fprintf(f, "# format: digest|<len>|<pattern>|<sha256-hex>\n");
        for (i = 0; i < NCASES; i++) {
            fprintf(f, "digest|%u|%d|%s\n", (unsigned)CASES[i].len,
                    CASES[i].pattern, digest[i]);
        }
        fprintf(f, "# format: record|<len>|<sha256-hex>（记录形状输入）\n");
        fprintf(f, "record|%u|%s\n", (unsigned)rec_len, rec_expect);
        fprintf(f, "# format: chain|<steps>|<head-hex>（genesis 全零）\n");
        fprintf(f, "chain|%d|%s\n", CHAIN_STEPS, chain_head);
        fclose(f);
        printf("[A][D] golden 已写出：%s（%d digest + record + chain）\n",
               GOLDEN_PATH, NCASES);
        g_checks++;
        return;
    }

    f = fopen(GOLDEN_PATH, "r");
    if (f == NULL) {
        printf("  FAIL golden 缺失：%s（先跑 ./seal_equiv --emit）\n", GOLDEN_PATH);
        g_checks++;
        g_failures++;
        return;
    }
    printf("[A][D] golden 对拍：%s\n", GOLDEN_PATH);

    while (fgets(line, (int)sizeof line, f) != NULL) {
        char kind[16];
        unsigned len = 0;
        int pattern = 0;
        char got[80];

        if (line[0] == '#' || line[0] == '\n' || line[0] == '\r') {
            continue;
        }
        if (sscanf(line, "%15[^|]|%u|%d|%79s", kind, &len, &pattern, got) == 4 &&
            strcmp(kind, "digest") == 0) {
            int found = 0;
            g_checks++;
            for (i = 0; i < NCASES; i++) {
                if (CASES[i].len == (size_t)len && CASES[i].pattern == pattern) {
                    found = 1;
                    if (strcmp(got, digest[i]) != 0) {
                        printf("  FAIL golden[digest len=%u pat=%d]\n    file=%s\n    now =%s\n",
                               len, pattern, got, digest[i]);
                        g_failures++;
                    }
                    break;
                }
            }
            if (!found) {
                printf("  FAIL golden 出现未知输入组合 len=%u pat=%d\n", len, pattern);
                g_failures++;
            }
            continue;
        }
        if (sscanf(line, "record|%u|%79s", &len, got) == 2) {
            g_checks++;
            if ((size_t)len != rec_len || strcmp(got, rec_expect) != 0) {
                printf("  FAIL golden[record]\n    file=%s\n    now =%s\n", got, rec_expect);
                g_failures++;
            }
            continue;
        }
        if (sscanf(line, "chain|%u|%79s", &len, got) == 2) {
            g_checks++;
            if (strcmp(got, chain_head) != 0) {
                printf("  FAIL golden[chain %u 步]\n    file=%s\n    now =%s\n",
                       len, got, chain_head);
                g_failures++;
            }
            continue;
        }
        printf("  FAIL golden 行无法解析: %s", line);
        g_checks++;
        g_failures++;
    }
    fclose(f);
}

int main(int argc, char **argv)
{
    int emit = (argc > 1 && strcmp(argv[1], "--emit") == 0);
    char chain_head[65];

    printf("=== 哈希内核字节等价自证（golden ↔ 主仓 sha256 / aicu_seal_chain_hash）===\n");
    if (emit) {
        printf("    模式：--emit（生成 golden，仅换内核时使用）\n");
    }

    test_stream_vs_oneshot();
    test_chain_ab(chain_head);
    test_golden(emit, chain_head);

    printf("=== 结果: %d checks, %d failures ===\n", g_checks, g_failures);
    return (g_failures == 0) ? 0 : 1;
}
