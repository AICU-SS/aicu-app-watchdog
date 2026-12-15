/*
 * wd_record.c - 见证记录格式（N3）
 *
 * 状态: 已实现（x86 测试见 html/x86-emu/test_s1_record.c）
 * 计划: doc/🟠-decision/01-开发计划.md N3（S1 扩充需求）
 * 上游: 同上 N1/N2/N3；时钟三态口径见 wd_time.h 调用方策略
 *
 * 线格式偏移写死（OFF_* 宏），总数由 _Static_assert 锁定为
 * WD_RECORD_HEAD_SIZE。字段取舍说明：
 *   - dot1/dot2/threshold ×100 → int16（±327.67，覆盖判决核正常量程：
 *     速度 0~20 次/帧、阈值默认 100.0；饱和值由测试锁定）；
 *   - integral ×100 → int32（积分上限 integral_max 可配，默认 50.0，
 *     int16 太窄，int32 留足调参空间）；
 *   - hr 用 int16 原值（0~250 次/分，留负值给传感器异常码）；
 *   - 记录 CRC 与帧 CRC 分层：帧 CRC 保介质传输，记录 CRC 保记录被
 *     搬进移交数据包（N2）后的独立可验。
 */

#include "wd_record.h"

#include "wd_crc32.h"

#include <string.h>

/* ---- 线格式偏移（改布局必须递增 WD_RECORD_VERSION） ---- */
#define OFF_MAGIC        0u
#define OFF_VERSION      4u
#define OFF_PAYLOAD_LEN  8u
#define OFF_TYPE         12u
#define OFF_CLOCK_TRUST  13u
#define OFF_FLAGS        14u
#define OFF_RSVD1        15u
#define OFF_TS           16u
#define OFF_HR           20u
#define OFF_DOT1         22u
#define OFF_DOT2         24u
#define OFF_THRESHOLD    26u
#define OFF_INTEGRAL     28u
#define OFF_BELOW        32u
#define OFF_ALARM        34u
#define OFF_RSVD2        35u
#define OFF_ATTR_TIME    36u
#define OFF_ATTR_BASIS   40u
#define OFF_ATTR_TOKENS  44u
#define OFF_ATTR_RESULT  48u
#define OFF_CRC          52u

_Static_assert(WD_RECORD_HEAD_SIZE == 56u, "record head size drifted");
_Static_assert(OFF_CRC + 4u == WD_RECORD_HEAD_SIZE, "crc must end at head");

static void put_u32(uint8_t *b, uint32_t v)
{
    b[0] = (uint8_t)(v & 0xFFu);
    b[1] = (uint8_t)((v >> 8) & 0xFFu);
    b[2] = (uint8_t)((v >> 16) & 0xFFu);
    b[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static uint32_t get_u32(const uint8_t *b)
{
    return (uint32_t)b[0] | ((uint32_t)b[1] << 8) |
           ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
}

static void put_u16(uint8_t *b, uint16_t v)
{
    b[0] = (uint8_t)(v & 0xFFu);
    b[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static uint16_t get_u16(const uint8_t *b)
{
    return (uint16_t)((uint16_t)b[0] | ((uint16_t)b[1] << 8));
}

int16_t wd_record_fixed16(float v)
{
    /* ×100 饱和到 int16（±327.67） */
    float scaled = v * 100.0f;

    if (scaled > 32767.0f) {
        return (int16_t)32767;
    }
    if (scaled < -32768.0f) {
        return (int16_t)(-32768);
    }
    return (int16_t)((int32_t)scaled); /* 截断，测试锁定行为 */
}

int32_t wd_record_fixed32(float v)
{
    float scaled = v * 100.0f;

    if (scaled > 2147483647.0f) {
        return (int32_t)0x7FFFFFFF;
    }
    if (scaled < -2147483648.0f) {
        return (int32_t)(-2147483647 - 1);
    }
    return (int32_t)scaled;
}

float wd_record_fixed16_to_float(int16_t v)
{
    return (float)v / 100.0f;
}

float wd_record_fixed32_to_float(int32_t v)
{
    return (float)v / 100.0f;
}

wd_status_t wd_record_build(const wd_record_t *rec, const void *payload,
                            size_t payload_len, uint8_t *out,
                            size_t out_size, size_t *out_len)
{
    if (rec == NULL || out == NULL || (payload == NULL && payload_len > 0)) {
        return WD_ERR_INVALID_ARG;
    }
    if (payload_len > WD_RECORD_MAX_PAYLOAD) {
        return WD_ERR_INVALID_ARG; /* 永世放不下的长度，不是空间问题 */
    }
    if (rec->clock_trust > (uint8_t)WD_CLOCK_SYNCED) {
        return WD_ERR_INVALID_ARG; /* 三态之外不猜 */
    }
    if (out_size < WD_RECORD_HEAD_SIZE + payload_len) {
        return WD_ERR_NO_SPACE;
    }

    memset(out, 0, WD_RECORD_HEAD_SIZE);
    put_u32(out + OFF_MAGIC, WD_RECORD_MAGIC);
    put_u32(out + OFF_VERSION, WD_RECORD_VERSION);
    put_u32(out + OFF_PAYLOAD_LEN, (uint32_t)payload_len);
    out[OFF_TYPE] = (uint8_t)(rec->type & 0xFFu);
    out[OFF_CLOCK_TRUST] = rec->clock_trust;
    out[OFF_FLAGS] = rec->flags;
    out[OFF_RSVD1] = 0u;
    put_u32(out + OFF_TS, rec->ts);
    put_u16(out + OFF_HR, (uint16_t)rec->hr);
    put_u16(out + OFF_DOT1, (uint16_t)rec->dot1_x100);
    put_u16(out + OFF_DOT2, (uint16_t)rec->dot2_x100);
    put_u16(out + OFF_THRESHOLD, (uint16_t)rec->threshold_x100);
    put_u32(out + OFF_INTEGRAL, (uint32_t)rec->integral_x100);
    put_u16(out + OFF_BELOW, rec->below_frames);
    out[OFF_ALARM] = rec->alarm_level;
    out[OFF_RSVD2] = 0u;
    put_u32(out + OFF_ATTR_TIME, rec->attrib_time_ms);
    put_u32(out + OFF_ATTR_BASIS, rec->attrib_basis);
    put_u32(out + OFF_ATTR_TOKENS, rec->attrib_tokens);
    put_u32(out + OFF_ATTR_RESULT, rec->attrib_result);
    /* CRC 覆盖 [0, OFF_CRC)（含定长全部，不含负载——负载自身入链后
     * 由帧/链保护；记录 CRC 的职责是定长头在搬运中的完整性） */
    put_u32(out + OFF_CRC, wd_crc32(out, OFF_CRC));
    if (payload_len > 0) {
        memcpy(out + WD_RECORD_HEAD_SIZE, payload, payload_len);
    }
    if (out_len != NULL) {
        *out_len = WD_RECORD_HEAD_SIZE + payload_len;
    }
    return WD_OK;
}

wd_status_t wd_record_parse(const uint8_t *buf, size_t buf_len,
                            wd_record_t *rec, const uint8_t **payload,
                            size_t *payload_len)
{
    uint32_t plen;
    uint32_t crc;

    if (buf == NULL || rec == NULL) {
        return WD_ERR_INVALID_ARG;
    }
    if (buf_len < WD_RECORD_HEAD_SIZE) {
        return WD_ERR_INVALID_ARG; /* 半条记录 */
    }
    if (get_u32(buf + OFF_MAGIC) != WD_RECORD_MAGIC) {
        return WD_ERR_INVALID_ARG; /* 不是记录（调用方放错容器） */
    }
    if (get_u32(buf + OFF_VERSION) != WD_RECORD_VERSION) {
        /* 版本不符拒载，不猜旧布局（与锚点同纪律） */
        return WD_ERR_VERSION_MISMATCH;
    }
    crc = get_u32(buf + OFF_CRC);
    if (crc != wd_crc32(buf, OFF_CRC)) {
        return WD_ERR_CHAIN_BROKEN; /* 定长头被改/搬坏 */
    }
    plen = get_u32(buf + OFF_PAYLOAD_LEN);
    if (plen > WD_RECORD_MAX_PAYLOAD ||
        buf_len < WD_RECORD_HEAD_SIZE + (size_t)plen) {
        return WD_ERR_INVALID_ARG; /* 负载长度说谎/越界 */
    }

    memset(rec, 0, sizeof(*rec));
    rec->magic = WD_RECORD_MAGIC;
    rec->version = WD_RECORD_VERSION;
    rec->type = get_u32(buf + OFF_TYPE) & 0xFFu;
    rec->clock_trust = buf[OFF_CLOCK_TRUST];
    rec->flags = buf[OFF_FLAGS];
    rec->ts = get_u32(buf + OFF_TS);
    rec->hr = (int16_t)get_u16(buf + OFF_HR);
    rec->dot1_x100 = (int16_t)get_u16(buf + OFF_DOT1);
    rec->dot2_x100 = (int16_t)get_u16(buf + OFF_DOT2);
    rec->threshold_x100 = (int16_t)get_u16(buf + OFF_THRESHOLD);
    rec->integral_x100 = (int32_t)get_u32(buf + OFF_INTEGRAL);
    rec->below_frames = get_u16(buf + OFF_BELOW);
    rec->alarm_level = buf[OFF_ALARM];
    rec->attrib_time_ms = get_u32(buf + OFF_ATTR_TIME);
    rec->attrib_basis = get_u32(buf + OFF_ATTR_BASIS);
    rec->attrib_tokens = get_u32(buf + OFF_ATTR_TOKENS);
    rec->attrib_result = get_u32(buf + OFF_ATTR_RESULT);
    rec->crc32 = crc;
    if (payload != NULL) {
        *payload = (plen > 0) ? buf + WD_RECORD_HEAD_SIZE : NULL;
    }
    if (payload_len != NULL) {
        *payload_len = plen;
    }
    return WD_OK;
}
