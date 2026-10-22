/*
 * wd_crc32.c - 自包含 CRC-32（IEEE 802.3，反射式）
 *
 * 多项式 0xEDB88320（0x04C11DB7 的反射形式），初值 0xFFFFFFFF，终值取反。
 * 经典检查值：CRC32("123456789") = 0xCBF43926（测试锁定，见表生成正确性）。
 */

#include "wd_crc32.h"

static uint32_t g_table[256];
static int g_table_ready = 0;

static void crc32_build_table(void)
{
    uint32_t i;
    int j;

    for (i = 0; i < 256; i++) {
        uint32_t c = i;
        for (j = 0; j < 8; j++) {
            c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
        }
        g_table[i] = c;
    }
    g_table_ready = 1;
}

uint32_t wd_crc32(const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    uint32_t crc = 0xFFFFFFFFu;
    size_t i;

    if (!g_table_ready) {
        crc32_build_table();
    }
    if (p == NULL) {
        return 0u; /* 参数错误不伪装成合法 CRC；调用方须自行判 NULL */
    }
    for (i = 0; i < len; i++) {
        crc = g_table[(crc ^ p[i]) & 0xFFu] ^ (crc >> 8);
    }
    return crc ^ 0xFFFFFFFFu;
}
