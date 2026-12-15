/*
 * ble_spo2.c - PLX Continuous Measurement（0x2A5E）解析实现
 *
 * 规范依据：Bluetooth SIG Pulse Oximeter Service 1.0.1
 * 数据源：自制 DIY 生命体征设备（doc/🔵-physical/01-硬件规格与协议.md）
 *
 * 三条实现纪律：
 *   1) 不信长度：每个声明存在的字段都先验剩余字节，缺一字节即整包拒收，
 *      绝不返回"部分解析"结果。
 *   2) 不做单位猜测：SpO2 的 SFLOAT 可能是 97（%）或 970（0.1%），
 *      按数值区间归一，超出合理区间即判脏包，不做"看着像就收"。
 *   3) 丢弃不等于静默：usable=false 的样本仍返回完整状态位，调用方据此
 *      产出带原因的记录——见证链不允许无标记空窗。
 */

#include "ble_spo2.h"

#include <string.h>

/* IEEE-11073 16-bit SFLOAT 解码。
 * 返回 false 表示该编码是 NaN / NRes / ±∞ 等非数值。 */
static bool sfloat_decode(uint16_t raw, double *out) {
    int exp;
    int mant;

    if (raw == 0x07FFu || raw == 0x0800u || raw == 0x07FEu || raw == 0x0802u) {
        return false;
    }

    exp = (int)((raw >> 12) & 0x0Fu);
    if (exp & 0x8) {
        exp -= 16; /* 4 位补码 */
    }

    mant = (int)(raw & 0x0FFFu);
    if (mant & 0x800) {
        mant -= 4096; /* 12 位补码 */
    }

    {
        double v = (double)mant;
        int n = exp < 0 ? -exp : exp;
        int k;
        for (k = 0; k < n; ++k) {
            if (exp > 0) {
                v *= 10.0;
            } else {
                v /= 10.0;
            }
        }
        *out = v;
    }
    return true;
}

/* 百分比归一：规范单位是 %，但厂商常用 0.1% 步进。
 * [0,100] 视为已按 % 编码； (100,1000] 视为 0.1% 步进；其余判脏。 */
static bool normalize_percent(double v, uint8_t *out) {
    long rounded;

    if (v < 0.0) {
        return false;
    }
    if (v <= (double)BLE_SPO2_MAX_PERCENT) {
        rounded = (long)(v + 0.5);
    } else if (v <= (double)BLE_SPO2_MAX_PERCENT * 10.0) {
        rounded = (long)(v / 10.0 + 0.5);
    } else {
        return false;
    }

    if (rounded < 0 || rounded > (long)BLE_SPO2_MAX_PERCENT) {
        return false;
    }
    *out = (uint8_t)rounded;
    return true;
}

static bool normalize_pulse_rate(double v, uint16_t *out) {
    long rounded;

    if (v < 1.0 || v > 300.0) {
        return false;
    }
    rounded = (long)(v + 0.5);
    *out = (uint16_t)rounded;
    return true;
}

/* 读一对 SpO2PR（4 字节），推进 *pos。 */
static wd_status_t read_pair(const uint8_t *data, size_t len, size_t *pos,
                             uint8_t *spo2, uint16_t *pr) {
    uint16_t raw_spo2;
    uint16_t raw_pr;
    double v;

    if (len - *pos < 4u) {
        return WD_ERR_INVALID_ARG;
    }

    raw_spo2 = (uint16_t)(data[*pos] | ((uint16_t)data[*pos + 1] << 8));
    raw_pr   = (uint16_t)(data[*pos + 2] | ((uint16_t)data[*pos + 3] << 8));
    *pos += 4u;

    if (!sfloat_decode(raw_spo2, &v) || !normalize_percent(v, spo2)) {
        return WD_ERR_VERSION_MISMATCH;
    }
    if (!sfloat_decode(raw_pr, &v) || !normalize_pulse_rate(v, pr)) {
        return WD_ERR_VERSION_MISMATCH;
    }
    return WD_OK;
}

wd_status_t ble_spo2_parse(const uint8_t *data, size_t len, ble_spo2_t *out) {
    uint8_t flags;
    size_t pos = 1u;
    wd_status_t st;

    if (data == NULL || out == NULL) {
        return WD_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));

    if (len < 1u) {
        return WD_ERR_INVALID_ARG;
    }

    flags = data[0];
    out->has_normal = (flags & 0x01u) != 0;
    out->has_fast   = (flags & 0x02u) != 0;
    out->has_slow   = (flags & 0x04u) != 0;
    out->has_ms     = (flags & 0x08u) != 0;
    out->has_ds     = (flags & 0x10u) != 0;
    /* bit5（Pulse Amplitude Index）本仓不消费，但仍需按其存在性跳过，
     * 否则后续字段错位。这里用一个局部标志，不落结构体。 */
    {
        const bool has_pai = (flags & 0x20u) != 0;
        (void)has_pai; /* 在末尾统一处理，避免未使用告警 */

        if (out->has_normal) {
            st = read_pair(data, len, &pos, &out->spo2_percent, &out->pulse_rate);
            if (st != WD_OK) {
                memset(out, 0, sizeof(*out));
                return st;
            }
        }
        if (out->has_fast) {
            st = read_pair(data, len, &pos, &out->spo2_fast, &out->pr_fast);
            if (st != WD_OK) {
                memset(out, 0, sizeof(*out));
                return st;
            }
        }
        if (out->has_slow) {
            st = read_pair(data, len, &pos, &out->spo2_slow, &out->pr_slow);
            if (st != WD_OK) {
                memset(out, 0, sizeof(*out));
                return st;
            }
        }
        if (out->has_ms) {
            if (len - pos < 2u) {
                memset(out, 0, sizeof(*out));
                return WD_ERR_INVALID_ARG;
            }
            out->ms = (uint16_t)(data[pos] | ((uint16_t)data[pos + 1] << 8));
            pos += 2u;
        }
        if (out->has_ds) {
            if (len - pos < 3u) {
                memset(out, 0, sizeof(*out));
                return WD_ERR_INVALID_ARG;
            }
            out->ds = ((uint32_t)data[pos])
                    | ((uint32_t)data[pos + 1] << 8)
                    | ((uint32_t)data[pos + 2] << 16);
            pos += 3u;
        }
        if (has_pai) {
            if (len - pos < 2u) {
                memset(out, 0, sizeof(*out));
                return WD_ERR_INVALID_ARG;
            }
            pos += 2u; /* 值本身不消费 */
        }
    }

    out->measurement_unavailable = out->has_ms && ((out->ms & BLE_SPO2_MS_MEASUREMENT_UNAVAILABLE) != 0);
    out->invalid_detected        = out->has_ms && ((out->ms & BLE_SPO2_MS_INVALID_DETECTED) != 0);
    out->low_perfusion           = out->has_ds && ((out->ds & BLE_SPO2_DS_LOW_PERFUSION) != 0);
    out->sensor_unconnected      = out->has_ds && ((out->ds & BLE_SPO2_DS_SENSOR_UNCONNECTED) != 0);
    out->sensor_displaced        = out->has_ds && ((out->ds & BLE_SPO2_DS_SENSOR_DISPLACED) != 0);

    out->contact_supported = out->has_ds;
    out->contact_detected  = out->has_ds
                           ? !(out->sensor_unconnected || out->sensor_displaced)
                           : true;

    out->usable = out->has_normal
               && !out->measurement_unavailable
               && !out->invalid_detected
               && !out->sensor_unconnected
               && !out->sensor_displaced;

    return WD_OK;
}
