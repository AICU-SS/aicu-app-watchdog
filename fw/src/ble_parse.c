/*
 * ble_parse.c - BLE 心率测量解析（S0-2）
 *
 * 状态: 已实现（x86 测试见 html/x86-emu/test_s0.c）
 * 计划: doc/🟠-decision/01-开发计划.md S0-2
 * 上游: Bluetooth SIG Heart Rate Service 1.0（0x2A37）
 *
 * 严格解析：任何"声明了字段但长度不够"的包一律拒绝，绝不按长度猜。
 */

#include "ble_heart_data.h"

/* Flags 位（0x2A37） */
#define BLE_HRM_FLAG_HR_16BIT     0x01u  /* bit0：心率 uint16（小端）        */
#define BLE_HRM_FLAG_CONTACT_DET  0x02u  /* bit1：接触已检测（仅 bit2=1 有效）*/
#define BLE_HRM_FLAG_CONTACT_SUP  0x04u  /* bit2：接触被支持                 */
#define BLE_HRM_FLAG_ENERGY       0x08u  /* bit3：能量消耗存在（uint16, kJ） */
#define BLE_HRM_FLAG_RR           0x10u  /* bit4：RR 间期存在（成对 uint16） */
/* bit5-7 保留：忽略，不断言为 0 */

static uint16_t read_u16_le(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static void ble_hrm_clear(ble_hrm_t *out)
{
    out->heart_rate        = 0;
    out->contact_supported = false;
    out->contact_detected  = false;
    out->has_energy        = false;
    out->energy_expended   = 0;
    out->rr_count          = 0;
    out->rr_truncated      = false;
    for (size_t i = 0; i < BLE_HRM_MAX_RR; i++) {
        out->rr_ms[i] = 0;
    }
}

/* 内部实现：成功时写满 out；失败时返回错误码（由公共包装负责清零） */
static wd_status_t ble_hrm_parse_impl(const uint8_t *data, size_t len,
                                      ble_hrm_t *out)
{
    if (data == NULL || len < 2u) {
        /* 最小合法包 = flags(1) + 心率(1) */
        return WD_ERR_INVALID_ARG;
    }

    uint8_t flags = data[0];
    size_t  pos   = 1;

    /* --- 心率值 --- */
    if ((flags & BLE_HRM_FLAG_HR_16BIT) != 0u) {
        if (len < pos + 2u) {
            return WD_ERR_INVALID_ARG;
        }
        out->heart_rate = read_u16_le(&data[pos]);
        pos += 2u;
    } else {
        out->heart_rate = data[pos];
        pos += 1u;
    }

    /* --- 接触状态（两位都按 flags 原样记录，语义解释权交调用方）--- */
    out->contact_supported = (flags & BLE_HRM_FLAG_CONTACT_SUP) != 0u;
    out->contact_detected  = (flags & BLE_HRM_FLAG_CONTACT_DET) != 0u;

    /* --- 能量消耗（kJ）--- */
    if ((flags & BLE_HRM_FLAG_ENERGY) != 0u) {
        if (len < pos + 2u) {
            return WD_ERR_INVALID_ARG;
        }
        out->has_energy      = true;
        out->energy_expended = read_u16_le(&data[pos]);
        pos += 2u;
    }

    /* --- RR 间期：整个剩余部分，成对 uint16，单位 1/1024 s --- */
    if ((flags & BLE_HRM_FLAG_RR) != 0u) {
        size_t remain = len - pos;
        if (remain < 2u || (remain % 2u) != 0u) {
            /* 声明有 RR 却凑不出整数个 → 截断/畸形包，拒绝 */
            return WD_ERR_INVALID_ARG;
        }
        size_t count = remain / 2u;
        if (count > BLE_HRM_MAX_RR) {
            count = BLE_HRM_MAX_RR;
            out->rr_truncated = true;   /* 诚实标记截断，不静默丢弃 */
        }
        for (size_t i = 0; i < count; i++) {
            uint16_t raw = read_u16_le(&data[pos + 2u * i]);
            /* 1/1024 s → ms（四舍五入；raw*1000 最大 65535000，uint32 不溢出） */
            out->rr_ms[i] = (uint16_t)(((uint32_t)raw * 1000u + 512u) / 1024u);
        }
        out->rr_count = (uint8_t)count;
    }

    return WD_OK;
}

wd_status_t ble_hrm_parse(const uint8_t *data, size_t len, ble_hrm_t *out)
{
    if (out == NULL) {
        return WD_ERR_INVALID_ARG;
    }

    /* 先清零：失败路径不得留下部分解析结果 */
    ble_hrm_clear(out);

    wd_status_t st = ble_hrm_parse_impl(data, len, out);
    if (st != WD_OK) {
        /* 解析可能已写入部分字段再失败——契约要求失败即全零 */
        ble_hrm_clear(out);
    }
    return st;
}
