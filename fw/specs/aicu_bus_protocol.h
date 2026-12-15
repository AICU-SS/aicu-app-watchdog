// aicu_bus_protocol.h — AICU-SS 通用物理事件总线协议（2026-12-15）
//
// 定位：固件（ESP32 / RP2040 / ...）与业务层（HTML / 小程序 / PC）之间的"开发合同"。
// 约束：固件只认本协议，不认业务；业务层换一个，固件一行不改。
//
// 🔴 CONTROL（主仓 specs/，改 = 走修宪流程）
// 📚 配套文档：aicu-ss/doc/bus-protocol.md
// 📚 扩展说明：aicu-ss/knowledge/F-愿景与方法论/F27-渠道维度解耦.md
// 🔗 HTML 侧参考实现：tomato-html/core/mock-source.js（协议级模拟器）
// 🔗 固件侧参考实现：aicu-app-tomato-fw（ESP32-S3）
//
// ⚠️ 本文件是 vendor 抄本，主仓母版在 aicu-ss/specs/aicu_bus_protocol.h
//    同步工具：aicu-ss/scripts/vendor_impl.ps1

#ifndef AICU_BUS_PROTOCOL_H
#define AICU_BUS_PROTOCOL_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// ==================== 下行指令（HTML → 固件）====================

typedef enum {
    CMD_SET_MODE       = 0x01,  // 设置模式 + 时长 + 阈值
    CMD_SET_THRESHOLD  = 0x02,  // 单独调整某传感器阈值
    CMD_ARM            = 0x03,  // 启用物理反射（GPIO 输出 + 阈值生效）
    CMD_DISARM         = 0x04,  // 停用物理反射
    CMD_PING           = 0x05   // 心跳，返回 device_ts
} aicu_cmd_t;

// CMD_SET_MODE payload
typedef struct {
    uint8_t  mode;             // 业务自定义（固件不解释），如 MODE_FOCUS / MODE_MEETING
    uint32_t duration_sec;     // 模式时长（秒）
    float    threshold;        // 默认干扰阈值 0.0–1.0
    uint32_t device_ts;        // HTML 收到的 firmware ts（对账锚点）
} aicu_cmd_set_mode_t;

// CMD_SET_THRESHOLD payload
typedef struct {
    uint8_t  source_id;        // 哪个传感器
    float    threshold;
} aicu_cmd_set_threshold_t;

// ==================== 上行事件（固件 → HTML）====================

typedef enum {
    EVT_DISTURBANCE    = 0x10,  // 传感器越界（已就地封印）
    EVT_STATE_CHANGE   = 0x11,  // 状态切换
    EVT_HEARTBEAT      = 0x12,  // 周期上报
    EVT_SENSOR_READING = 0x13   // 原始读数（可选）
} aicu_evt_t;

// source 枚举 — 按渠道维度分区，新增渠道 = 扩枚举值，不改变量名/不改事件结构
//
// 分区约定（高位区分渠道类型）：
//   0x01-0x0F  硬件渠道·基本（GPIO 直读 / 板载外设）
//   0x10-0x1F  硬件渠道·扩展（BLE 传感器 / I²C / OneWire）
//   0x20-0x2F  通信渠道（WiFi HTTP / BLE 代理 / 云端下发 —— 同量纲异源）
//
// 语义：同一物理量（如 float 34.2 °C）可同时来自不同渠道——
//   DHT22 硬件 → SRC_DHT
//   Open-Meteo → SRC_WIFI_API
// 判决层看值、封印层原样记录 source、加权层（如 RCIntegrator）按渠道加置信度权重。
// app 不区分来源、不做 source switch-case，只把 source 当数据头原样封印。
//
// 详见：aicu-ss/knowledge/F-愿景与方法论/F27-渠道维度解耦.md
typedef enum {
    // === 0x01-0x0F 硬件渠道·基本 ===
    SRC_TOUCH  = 0x01,   // 硬件触摸
    SRC_MIC    = 0x02,   // 硬件麦克风
    SRC_PIR    = 0x03,   // 硬件 PIR 红外占用检测
    SRC_BUTTON = 0x04,   // 硬件按钮

    // === 0x10-0x1F 硬件渠道·扩展 ===
    SRC_GPIO_N = 0x10,   // 通用 GPIO 输入（占位，可扩展）
    SRC_DHT    = 0x11,   // DHT22 / DS18B20 温湿度
    SRC_HRS    = 0x12,   // BLE 0x2A37 心率（MAX30102 / 类似）
    SRC_PLX    = 0x13,   // BLE 0x2A5E 血氧（MAX30102 / 类似）

    // === 0x20-0x2F 通信渠道（同量纲异源） ===
    SRC_WIFI_API    = 0x20,  // ESP32 WiFi GET 外部 API（如 Open-Meteo 气温）
    SRC_BLE_PROXY   = 0x21,  // 手机 App BLE 代理转发（如 Apple Health 体温、GPS 海拔）
    SRC_CLOUD_PUSH  = 0x22,  // 云端对账服务下发（如昨日均值气温、3 天预报）
    SRC_CALIBRATION = 0x23   // 校准事件（低权重、非实时）
} aicu_source_t;

// 事件结构体（通用格式，不绑定业务）
typedef struct {
    aicu_evt_t   event;
    aicu_source_t source;
    float        intensity;     // 越界幅度 0.0–1.0
    uint64_t     device_ts;     // 固件时钟戳（HTML 只读这个）
    uint8_t      sealed;        // 1 = 已就地封印到 NVS
    uint8_t      hash[32];      // SHA-256 封印锚点（连续事件链）
} aicu_evt_record_t;

// ==================== 对账接口 ====================
// HTTP: GET /api/aicu/events?since=<device_ts>
// 返回 JSON: { events: [...], sealed_count: N }

// ==================== 硬约束 ====================

// 1. 固件不解释 mode 值 — 只存 NVS + 计时 + GPIO 输出
// 2. HTML 只读 device_ts — 不允许用本地时间覆盖
// 3. 断网时固件独立运行 — NVS 封印事件，不丢
// 4. sealed_count 对账 — sealed_count 不一致时触发 reconcile.js
// 5. 新增渠道只扩 source 枚举 — 不改 aicu_evt_record_t 结构；硬件渠道加 0x10-0x1F、
//    通信渠道加 0x20-0x2F；同一物理量可来自不同渠道，app 不做 source switch-case
// 6. CMD_SET_THRESHOLD 只对硬件渠道有意义 — 通信渠道（WiFi API / Cloud Push）阈值由
//    判决层（RCIntegrator / wd_physic）内部加权，不走总线 SET_THRESHOLD

#ifdef __cplusplus
}
#endif

#endif // AICU_BUS_PROTOCOL_H
