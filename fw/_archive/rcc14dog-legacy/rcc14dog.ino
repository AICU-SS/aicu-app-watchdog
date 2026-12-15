/**
 * ESP32-C6 夜间心率记录与本地提示系统（BLE 版，S0）
 *
 * 定位：在用户设定的夜间时段内，从自制 DIY 生命体征设备（标准蓝牙
 * 心率 HRS 0x180D + 血氧 PLX 0x1822）接收数值，记录心率与 RR 间期
 * （血氧只记录不判决）；心率超出用户自设范围时本地声光提示。
 * 不宣称任何医疗用途（诊断/监护/筛查/预警）——宣称纪律见 README.md。
 *
 * 数据源换代（2026-12-15，见 doc/🔵-physical/01-硬件规格与协议.md）：
 *   现成手环路线全部放弃（小米手环 5 广播无心率值；华为手环 9 行为
 *   不可控且无血氧通道）。改由自建设备按标准 BLE 报心率 + 血氧，
 *   本 sketch 仍是 GATT 客户端，只是多订阅一个 PLX 通道。
 *   新增 ble_spo2（PLX 0x2A5E 解析，51 断言）；血氧为可选通道，
 *   设备不提供 0x1822 时降级 unsupported，不影响心率。
 *
 * S0 变更（2026-10-18，对应 doc/🟠-decision/01-开发计划.md）：
 *   S0-2  废弃「猜字节」心率解析：BLE scanner 听广播取心率 → GATT 客户端
 *          （扫描→连接→订阅 0x2A37 通知），解析全部委托 ble_hrm_parse
 *          （Bluetooth SIG HRS 规范）。厂商私有数据一律拒绝，绝不猜。
 *   S0-3  废弃 millis()/3600000 假小时：夜间窗口由 wd_time 判定，
 *          时间不可信 → 保持待命（armed）且记录打不可信标记，不用假时间。
 *   S0-4  提示自动解除：分级判决由判决核 wd_physic 给出；判决核保证
 *          「持续低于阈值 10 帧」后归零，.ino 收到 NORMAL 即解除，
 *          不再 latch 到 5 分钟超时。
 *   S0-1  判决核（wd_physic，原 PhysicField）迁入 fw/。
 *
 * S1 变更（2026-10-23，对应 doc/🟠-decision/01-开发计划.md S1 集成收口）：
 *   见证链接线：每个新鲜样本经 wd_session 住链（TELEMETRY/ALARM/NOTIFY/
 *   ACK 四类记录的组装政策全在 fw/，x86 可测——本 sketch 只做
 *   介质适配 + 喂数据的薄胶水层）。记录窗口 = 待命窗口（夜间或时间不
 *   可信；日间解除待命则不记——设备没在看守，不占链上空间）。
 *   介质布局：SD_MMC 单文件 [锚点双槽 2×52B | 直写区 64KB]；
 *   FAT 上 erase = 写 0xFF 模式（NAND 语义），掉电半落盘风险记账见
 *   fw/README.md 技术债。串口新增 ACK（模拟家属应答通道）与
 *   RECLAIM（运维自愈）命令，STATUS 增链信息。
 *
 * ⚠️ 构建注意：本 sketch 用相对路径 include `../inc/`，
 * 且 fw/src 下的 .c 不会被 Arduino IDE 自动编译——上板构建时需把
 * fw/src/{wd_physic,ble_parse,ble_spo2,wd_time,wd_crc32,wd_sha256,wd_chain,
 * wd_anchor,wd_dwregion,wd_vbus,wd_record,wd_escalate,wd_handover,
 * wd_session}.c 一并加入编译
 * （PlatformIO 用 src_filter，或复制进 sketch 目录）。
 * ⚠️ 硬件验证状态：BLE 客户端路径与见证链 SD 路径均未经 bench 验证
 * （无 ESP32 工具链 / DIY 设备实物 / SD 模组），待硬件到货首验；纯逻辑部分已由
 * html/x86-emu/test_s0.c（291 断言）、test_s1_*.c（见证链侧 841+ 断言，
 * 含掉电重启集成用例）与 test_spo2.c（51 断言）覆盖。
 */

#include <WiFi.h>
#include <NTPClient.h>
#include <WiFiUdp.h>
#include <BLEDevice.h>
#include <BLEUtils.h>
#include <BLEScan.h>
#include <BLEAdvertisedDevice.h>
#include <BLEClient.h>
#include <BLERemoteService.h>
#include <BLERemoteCharacteristic.h>
#include <FS.h>
#include <SD_MMC.h>

#include "../inc/wd_types.h"
#include "../inc/wd_physic.h"
#include "../inc/wd_time.h"
#include "../inc/ble_heart_data.h"
#include "../inc/ble_spo2.h"        /* PLX 0x2A5E 血氧解析（DIY 设备）      */
#include "../inc/wd_anchor.h"    /* WD_ANCHOR_SLOT_SIZE：锚点双槽布局 */
#include "../inc/wd_record.h"    /* WD_CLOCK_* / WD_REC_TYPE_*         */
#include "../inc/wd_escalate.h"  /* WD_ESC_CHANNEL_* / ACK method      */
#include "../inc/wd_session.h"   /* 见证会话：设备运行期唯一住链路径   */
#include "../inc/wd_sha256.h"    /* 角色身份哈希（明文身份不入链）    */

/* 数据源契约（2026-12-15 起）：自制 DIY 生命体征设备，
 * 规格见 doc/🔵-physical/01-硬件规格与协议.md。
 *
 * 心率走标准蓝牙心率规范（HRS）；血氧走 Bluetooth SIG Pulse Oximeter
 * Service（PLX）。两者都是已采纳标准，因此任何符合规格的设备都能接——
 * 设备换 MCU、换光学前端、换算法都不影响本文件。 */
static const uint16_t HR_SERVICE_UUID16  = 0x180D;
static const uint16_t HR_CHAR_UUID16     = 0x2A37;
static const uint16_t PLX_SERVICE_UUID16 = 0x1822;
static const uint16_t PLX_CONT_CHAR_UUID16 = 0x2A5E;

// ==================== 配置 ====================
struct SystemConfig {
  const char* ssid = "Hi_juice";
  const char* password = "aa555888";
  const char* ntpServer = "ntp.aliyun.com";
  long gmtOffset_sec = 8 * 3600;
  int daylightOffset_sec = 0;
  int nightStartHour = 23;               // 夜间开始时间
  int nightEndHour = 7;                  // 夜间结束时间
  int heartRateThreshold = 140;          // 提示阈值（用户自设，非医疗建议）
  int heartRateFilterSize = 5;           // 滑动平均窗口
  int consecutiveTriggers = 3;           // 连续超标多少帧触发本地提示
  unsigned long staleMs = 10000;         // 超过此时间没有新数据 → 数据饥饿
  // DIY 设备广播名（按**前缀**匹配，后缀可带序号，如 AICU-VITAL-01）
  String targetDeviceName = "AICU-VITAL-";
};

// ==================== 判决核（wd_physic，S0-1 迁入）====================
static wd_physic_field_t  g_physic;
static wd_physic_params_t g_physic_params;

// ==================== 配置管理器 ====================
class ConfigManager {
public:
  SystemConfig config;
  void printConfig() {
    Serial.println(F("\n=== Config ==="));
    Serial.print(F("WiFi: "));
    Serial.println(config.ssid);
    Serial.print(F("Night: "));
    Serial.print(config.nightStartHour);
    Serial.print(F("-"));
    Serial.println(config.nightEndHour);
    Serial.print(F("HR Thresh: "));
    Serial.println(config.heartRateThreshold);
    Serial.print(F("Target: "));
    Serial.println(config.targetDeviceName);
  }
} configManager;

// ==================== 可信时间（S0-3，wd_time）====================
class NetworkTimeManager {
private:
  WiFiUDP ntpUDP;
  NTPClient* timeClient = nullptr;
  bool timeSynced = false;
  unsigned long lastSyncTime = 0;
  const unsigned long SYNC_INTERVAL = 24UL * 3600UL * 1000UL;
  wd_time_state_t tsState;
  wd_time_cfg_t tsCfg;

public:
  void begin() {
    wd_time_cfg_default(&tsCfg);
    tsCfg.gmt_offset_sec = (int32_t)configManager.config.gmtOffset_sec;
    tsCfg.night_start_hour = (int16_t)configManager.config.nightStartHour;
    tsCfg.night_end_hour = (int16_t)configManager.config.nightEndHour;
    wd_time_state_init(&tsState);

    Serial.print(F("WiFi: "));
    Serial.println(configManager.config.ssid);
    WiFi.begin(configManager.config.ssid, configManager.config.password);

    int attempts = 0;
    while (WiFi.status() != WL_CONNECTED && attempts < 20) {
      delay(500);
      Serial.print(F("."));
      attempts++;
    }

    if (WiFi.status() == WL_CONNECTED) {
      Serial.println(F("\nWiFi OK"));
      Serial.print(F("IP: "));
      Serial.println(WiFi.localIP());

      timeClient = new NTPClient(ntpUDP, configManager.config.ntpServer,
                                 configManager.config.gmtOffset_sec,
                                 configManager.config.daylightOffset_sec);
      timeClient->begin();
      syncTime();
    } else {
      Serial.println(F("\nWiFi FAIL - time stays untrusted"));
    }
  }

  bool syncTime() {
    if (timeClient && timeClient->forceUpdate()) {
      /* 把 NTP 结果登记进 wd_time：此后按经过时间外推，超 12h 判不可信 */
      int32_t epoch = (int32_t)timeClient->getEpochTime();
      if (wd_time_mark_synced(&tsState, epoch, millis()) == WD_OK) {
        timeSynced = true;
        lastSyncTime = millis();
        Serial.println(F("NTP OK"));
        return true;
      }
    }
    Serial.println(F("NTP FAIL - time stays untrusted"));
    return false;
  }

  void update() {
    if (!timeSynced && WiFi.status() == WL_CONNECTED) {
      syncTime();
    }
    if (timeSynced && (millis() - lastSyncTime > SYNC_INTERVAL)) {
      timeSynced = false;   // 到期重新同步；重同步前按外推+超期规则处理
    }
  }

  /* 夜间窗口判定（NIGHT / DAY / UNKNOWN）。UNKNOWN 时调用方应保持待命。 */
  wd_night_state_t nightState() {
    return wd_time_night_state(&tsState, &tsCfg, millis());
  }

  /* 见证链时钟口径用：原始状态/配置只读暴露（wd_session 自己推导） */
  const wd_time_state_t* timeState() { return &tsState; }
  const wd_time_cfg_t* timeCfg() { return &tsCfg; }

  bool timeUntrusted() {
    return nightState() == WD_TIME_UNKNOWN;
  }

  /* 估计时间字符串；不可信返回 "UNTRUSTED"（绝不显示假时间） */
  String getEstimatedTime() {
    int sec = wd_time_sec_of_day(&tsState, &tsCfg, millis());
    if (sec < 0) {
      return String(F("UNTRUSTED"));
    }
    char buf[9];
    snprintf(buf, sizeof(buf), "%02d:%02d:%02d",
             sec / 3600, (sec % 3600) / 60, sec % 60);
    return String(buf);
  }
} networkTimeManager;

// ==================== BLE 客户端（S0-2 重写；2026-12-15 加血氧）====================
/* 原 HeartRateMonitor 的 scanner+猜字节路径已废弃：
 * 小米手环不广播心率，厂商数据里"第一个落在 40-220 的字节"不是心率。
 * 现改为 GATT 客户端：扫描（名称前缀匹配 / 广播含 0x180D / 广播含 0x1822）
 * → 连接 → 发现 0x2A37（心率，必需）与 0x2A5E（血氧，可选）→ 订阅通知
 * → 按规范解析。DIY 设备契约见 doc/🔵-physical/01-硬件规格与协议.md。 */
static volatile int      g_raw_heart_rate = 0;
static volatile bool     g_new_heart_rate = false;
static volatile uint16_t g_last_rr_ms = 0;      /* 最近一个 RR 间期（无则 0）  */
static volatile uint32_t g_parse_errors = 0;    /* 畸形/截断 HRM 包计数 */
static volatile uint32_t g_contact_lost = 0;    /* 设备报告脱离接触计数 */
static volatile bool     g_ble_connected = false;

/* 通知回调运行在 BLE 栈任务上下文：只做解析+置标志，不做重活 */
static void hrmNotifyCallback(BLERemoteCharacteristic* pChar,
                              uint8_t* pData, size_t length, bool isNotify)
{
  (void)pChar;
  (void)isNotify;

  ble_hrm_t hrm;
  if (ble_hrm_parse(pData, length, &hrm) != WD_OK) {
    g_parse_errors++;          /* 拒绝，绝不猜字节 */
    return;
  }
  /* 设备明确报告"支持接触检测但未检测到接触"→ 该样本来源不可信，拒绝 */
  if (hrm.contact_supported && !hrm.contact_detected) {
    g_contact_lost++;
    return;
  }
  g_raw_heart_rate = (int)hrm.heart_rate;
  /* 规范 RR 间期（线上 1/1024 s，已由解析层换算为毫秒）；无 RR 字段记 0 */
  g_last_rr_ms = (hrm.rr_count > 0u) ? hrm.rr_ms[0] : 0;
  g_new_heart_rate = true;
}

// ==================== BLE 血氧客户端（PLX，2026-12-15 新增）====================
/* 血氧只做"记录 + 趋势"，不参与分级判决：
 * 单点 SpO2 的临床解释力弱，且本仓不宣称医疗用途（见 README 宣称纪律）。
 * 因此这里只维护"最新可用样本"，判决核不读它。 */
static volatile int      g_spo2_percent = 0;        /* 0..100                 */
static volatile int      g_spo2_pulse_rate = 0;     /* bpm                    */
static volatile bool     g_new_spo2 = false;
static volatile bool     g_spo2_usable = false;
static volatile bool     g_spo2_low_perfusion = false;
static volatile uint32_t g_spo2_parse_errors = 0;   /* 畸形/越界包            */
static volatile uint32_t g_spo2_rejected = 0;       /* 状态位判定不可用       */
static volatile bool     g_spo2_subscribed = false; /* 设备是否提供 0x1822    */

static void spo2NotifyCallback(BLERemoteCharacteristic* pChar,
                               uint8_t* pData, size_t length, bool isNotify)
{
  (void)pChar;
  (void)isNotify;

  ble_spo2_t ox;
  if (ble_spo2_parse(pData, length, &ox) != WD_OK) {
    g_spo2_parse_errors++;     /* 整包拒收，绝不猜 */
    return;
  }
  if (!ox.has_normal) {
    g_spo2_parse_errors++;     /* 本仓只消费 SpO2PR-Normal */
    return;
  }

  /* 不可用的原因必须留痕：静默丢弃会造成见证链无标记空窗 */
  if (!ox.usable) {
    g_spo2_rejected++;
    g_spo2_usable = false;
    g_spo2_low_perfusion = ox.low_perfusion;
    return;
  }

  g_spo2_percent      = (int)ox.spo2_percent;
  g_spo2_pulse_rate   = (int)ox.pulse_rate;
  g_spo2_usable       = true;
  g_spo2_low_perfusion = ox.low_perfusion;  /* 低灌注：可用但降权 */
  g_new_spo2 = true;
}

class MyClientCallbacks : public BLEClientCallbacks {
  void onConnect(BLEClient* pClient) {
    (void)pClient;
    g_ble_connected = true;
    Serial.println(F("[BLE] connected"));
  }
  void onDisconnect(BLEClient* pClient) {
    (void)pClient;
    g_ble_connected = false;
    Serial.println(F("[BLE] disconnected - will rescan"));
  }
};

class MyBLEScanCallbacks : public BLEAdvertisedDeviceCallbacks {
  void onResult(BLEAdvertisedDevice advertisedDevice) {
    String deviceName = advertisedDevice.getName().c_str();
    String targetName = configManager.config.targetDeviceName;

    /* 三条匹配路径，任一命中即可连：
     *   ① 名称前缀匹配（DIY 设备默认 AICU-VITAL-，序号可变）
     *   ② 广播含 HRS 服务（0x180D）——兼容任何标准心率设备
     *   ③ 广播含 PLX 服务（0x1822）——兼容只声明血氧的设备
     * 只按精确全名匹配会让"换一台 DIY 板子"变成改代码，故改用前缀。 */
    bool nameMatch = (targetName.length() > 0) && deviceName.startsWith(targetName);
    bool hasHRS = advertisedDevice.haveServiceUUID() &&
                  advertisedDevice.isAdvertisingService(BLEUUID(HR_SERVICE_UUID16));
    bool hasPLX = advertisedDevice.haveServiceUUID() &&
                  advertisedDevice.isAdvertisingService(BLEUUID(PLX_SERVICE_UUID16));

    if (nameMatch || hasHRS || hasPLX) {
      Serial.print(F("[BLE] found: "));
      Serial.println(deviceName.length() > 0
                       ? deviceName
                       : String(hasHRS ? F("(unnamed, HRS)") : F("(unnamed, PLX)")));
      s_foundDevice = advertisedDevice;   /* 拷贝，供 connect 使用 */
      s_deviceFound = true;
      pBLEScan->stop();                   /* 官方示例模式：找到即停 */
    }
  }

public:
  BLEAdvertisedDevice s_foundDevice;
  bool s_deviceFound = false;
  BLEScan* pBLEScan = nullptr;
};

class HeartRateClient {
private:
  unsigned long lastScanTime = 0;
  const unsigned long SCAN_INTERVAL = 5000UL;  /* 未连接时每 5s 扫一次 */
  const int SCAN_SECONDS = 3;
  const unsigned long SIM_FEED_INTERVAL = 1000;  /* 模拟心率按 1Hz 喂（对齐真实通知节律）*/
  unsigned long lastSimFeed = 0;

  BLEScan* pBLEScan = nullptr;
  BLEClient* pClient = nullptr;
  MyBLEScanCallbacks* callbacks = nullptr;
  MyClientCallbacks* clientCallbacks = nullptr;

  bool connected = false;
  unsigned long lastDataMs = 0;
  bool wasStale = false;
  uint32_t staleIntervals = 0;

  /* 滑动平均（与原实现一致的滤波，喂给判决核的是滤波值） */
  int* heartRateBuffer = nullptr;
  int bufferIndex = 0;
  int bufferSum = 0;
  int bufferCount = 0;

  bool useSimulatedHeartRate = false;
  int simulatedHeartRate = 80;

  bool tryConnect() {
    pClient = BLEDevice::createClient();
    pClient->setClientCallbacks(clientCallbacks);
    if (!pClient->connect(&callbacks->s_foundDevice)) {
      Serial.println(F("[BLE] connect failed"));
      return false;
    }
    BLERemoteService* svc = pClient->getService(BLEUUID(HR_SERVICE_UUID16));
    if (svc == nullptr) {
      Serial.println(F("[BLE] no HR service"));
      pClient->disconnect();
      return false;
    }
    BLERemoteCharacteristic* chr = svc->getCharacteristic(BLEUUID(HR_CHAR_UUID16));
    if (chr == nullptr || !chr->canNotify()) {
      Serial.println(F("[BLE] no notifiable HR measurement"));
      pClient->disconnect();
      return false;
    }
    chr->registerForNotify(hrmNotifyCallback);
    connected = true;
    lastDataMs = millis();
    Serial.println(F("[BLE] subscribed to HR measurement"));

    /* 血氧通道是**可选**的：设备可能只实现 HRS（无光学血氧前端）。
     * 因此 0x1822 发现或订阅失败都不影响心率通道，只标记 unsupported。 */
    g_spo2_subscribed = false;
    BLERemoteService* plx = pClient->getService(BLEUUID(PLX_SERVICE_UUID16));
    if (plx == nullptr) {
      Serial.println(F("[BLE] no PLX service - SpO2 unsupported"));
    } else {
      BLERemoteCharacteristic* ox = plx->getCharacteristic(BLEUUID(PLX_CONT_CHAR_UUID16));
      if (ox == nullptr || !ox->canNotify()) {
        Serial.println(F("[BLE] no notifiable PLX continuous measurement"));
      } else {
        ox->registerForNotify(spo2NotifyCallback);
        g_spo2_subscribed = true;
        Serial.println(F("[BLE] subscribed to PLX continuous measurement"));
      }
    }
    return true;
  }

public:
  void begin() {
    Serial.println(F("[HR] init BLE client..."));

    BLEDevice::init("ESP32-C6-HR");
    pBLEScan = BLEDevice::getScan();
    callbacks = new MyBLEScanCallbacks();
    callbacks->pBLEScan = pBLEScan;
    pBLEScan->setAdvertisedDeviceCallbacks(callbacks);
    pBLEScan->setActiveScan(true);
    pBLEScan->setInterval(100);
    pBLEScan->setWindow(50);

    clientCallbacks = new MyClientCallbacks();

    int filterSize = configManager.config.heartRateFilterSize;
    heartRateBuffer = new int[filterSize];
    for (int i = 0; i < filterSize; i++) heartRateBuffer[i] = 0;
    bufferSum = 0;
    bufferIndex = 0;
    bufferCount = 0;

    Serial.println(F("[HR] OK (GATT client; DIY device = HRS 0x180D + PLX 0x1822)"));
  }

  void update() {
    unsigned long now = millis();

    if (useSimulatedHeartRate) {
      /* 模拟值按 1Hz 置新鲜标志——判决核的时间基准是"每样本一帧" */
      if (now - lastSimFeed >= SIM_FEED_INTERVAL) {
        lastSimFeed = now;
        g_new_heart_rate = true;
      }
      return;
    }

    if (connected) {
      /* 连接态：数据由通知回调驱动；此处只监控饥饿 */
      if (now - lastDataMs > configManager.config.staleMs) {
        if (!wasStale) {
          wasStale = true;
          staleIntervals++;
          Serial.println(F("[HR] STALE - no data (sensor offline?)"));
        }
      }
      return;
    }

    if (now - lastScanTime > SCAN_INTERVAL) {
      lastScanTime = now;
      callbacks->s_deviceFound = false;
      pBLEScan->start(SCAN_SECONDS);   /* 阻塞扫描；找到即停 */
      if (callbacks->s_deviceFound) {
        if (tryConnect()) {
          wasStale = false;
        }
      }
    }
  }

  /* 有新样本则输出滤波后的心率并返回 true */
  bool consumeSample(int* hrOut) {
    if (useSimulatedHeartRate) {
      if (!g_new_heart_rate) return false;
      g_new_heart_rate = false;
      *hrOut = simulatedHeartRate;
      return true;
    }

    if (!g_new_heart_rate) return false;
    g_new_heart_rate = false;

    int raw = g_raw_heart_rate;
    int filterSize = configManager.config.heartRateFilterSize;
    bufferSum = bufferSum - heartRateBuffer[bufferIndex] + raw;
    heartRateBuffer[bufferIndex] = raw;
    bufferIndex = (bufferIndex + 1) % filterSize;
    if (bufferCount < filterSize) bufferCount++;
    *hrOut = bufferSum / bufferCount;

    lastDataMs = millis();
    wasStale = false;
    return true;
  }

  void setSimulatedHeartRate(int hr) {
    if (hr < 0) {
      useSimulatedHeartRate = false;
      Serial.println(F("[HR] Back to real"));
    } else if (hr >= 40 && hr <= 240) {
      useSimulatedHeartRate = true;
      simulatedHeartRate = hr;
      lastSimFeed = millis();
      Serial.print(F("[HR] Sim: "));
      Serial.print(hr);
      Serial.println(F(" bpm"));
    }
  }

  bool isUsingSimulatedData() { return useSimulatedHeartRate; }
  bool isConnected() { return connected; }
  bool isStale() {
    return !useSimulatedHeartRate &&
           (millis() - lastDataMs > configManager.config.staleMs);
  }
  uint32_t parseErrors() { return g_parse_errors; }
  uint32_t contactLost() { return g_contact_lost; }
} heartRateClient;

// ==================== 见证链存储（S1：SD_MMC 介质适配）====================
/* 布局（SD_MMC 单文件 WITNESS_PATH）：
 *   [0,               2*WD_ANCHOR_SLOT_SIZE)  锚点双槽（wd_small_media_t）
 *   [2*WD_ANCHOR_SLOT_SIZE, +WITNESS_REGION)   直写区（wd_media_t）
 * 记录发射政策（哪些样本成记录、沿迹去重、升级推进、应答配对）全住在
 * fw/wd_session.c——本段只是介质适配 + 喂数据的薄胶水层，不含政策。
 *
 * FAT 语义差异与记账：
 *   - erase = 写 0xFF 模式（NAND 语义：scan 把 0xFF 当写前沿）；新建
 *     文件必须预填 0xFF——FAT 新建文件是全 0，会被 scan 误判为「坏
 *     magic 写到一半」而看不到空区的写前沿。
 *   - 掉电原子性：FAT 不保证掉电时半落盘可检测，锚点双槽 + 扫描恢复
 *     兜底「可检测污染」，但 perceived-written-but-not 窗口比裸分区大。
 *     产品级应换 raw 分区或掉电安全 FS（见 fw/README.md 技术债）。
 *   - 容量：64KB 直写区 ≈ 430 样本@1Hz（每帧约 152B）；NO_SPACE 后
 *     只读不写，RECLAIM 回收。 */
#define WITNESS_PATH      "/wit.bin"
#define WITNESS_REGION    65536u
#define WITNESS_ANCHOR    (2u * WD_ANCHOR_SLOT_SIZE)
#define WITNESS_TOTAL     (WITNESS_ANCHOR + WITNESS_REGION)

static wd_session_t g_session;
static bool         g_witness_ok = false;
static int          g_witness_init_err = -1;
static uint32_t     g_judge_cost_ms = 0;   /* 最近一次判决耗时（算力归因）   */
static uint8_t      g_notify_channels = 0; /* 通知脉冲通道（代表示意用）     */
static unsigned long g_notify_until = 0;   /* 通知脉冲截止 ms（0 = 无脉冲）  */

/* ---- 介质适配（wd_media_t / wd_small_media_t → Arduino File） ---- */
typedef struct {
  File*     file;
  uint32_t  base;   /* 本介质在文件内的起始偏移（bulk = 锚点区之后）       */
} sd_ctx_t;

static sd_ctx_t g_sd_bulk_ctx;
static sd_ctx_t g_sd_small_ctx;
static File     g_witness_file;

static wd_status_t sd_read_at(sd_ctx_t* c, uint32_t off, void* buf, size_t len)
{
  if (!c->file->seek(c->base + off)) {
    return WD_ERR_IO;
  }
  if ((size_t)c->file->read((uint8_t*)buf, len) != len) {
    return WD_ERR_IO;
  }
  return WD_OK;
}

static wd_status_t sd_bulk_read(void* ctx, uint32_t off, void* buf, size_t len)
{
  return sd_read_at((sd_ctx_t*)ctx, off, buf, len);
}

static wd_status_t sd_write_at(sd_ctx_t* c, uint32_t off, const void* buf,
                               size_t len)
{
  if (!c->file->seek(c->base + off)) {
    return WD_ERR_IO;
  }
  if ((size_t)c->file->write((const uint8_t*)buf, len) != len) {
    return WD_ERR_IO;
  }
  return WD_OK;
}

static wd_status_t sd_bulk_write(void* ctx, uint32_t off, const void* buf,
                                 size_t len)
{
  return sd_write_at((sd_ctx_t*)ctx, off, buf, len);
}

/* NAND 语义擦除：写 0xFF 模式（FAT 无块擦除原语） */
static wd_status_t sd_bulk_erase(void* ctx, uint32_t off, size_t len)
{
  sd_ctx_t* c = (sd_ctx_t*)ctx;
  uint8_t ff[512];

  memset(ff, 0xFF, sizeof(ff));
  if (!c->file->seek(c->base + off)) {
    return WD_ERR_IO;
  }
  while (len > 0u) {
    size_t chunk = (len > sizeof(ff)) ? sizeof(ff) : len;
    if ((size_t)c->file->write(ff, chunk) != chunk) {
      return WD_ERR_IO;
    }
    len -= chunk;
  }
  return WD_OK;
}

static wd_status_t sd_bulk_sync(void* ctx)
{
  (void)ctx;
  g_witness_file.flush();   /* FAT 提交：fsync 语义的最近似物 */
  return WD_OK;
}

static wd_status_t sd_small_read(void* ctx, uint32_t off, void* buf, size_t len)
{
  return sd_read_at((sd_ctx_t*)ctx, off, buf, len);
}

static wd_status_t sd_small_write(void* ctx, uint32_t off, const void* buf,
                                  size_t len)
{
  return sd_write_at((sd_ctx_t*)ctx, off, buf, len);
}

static void witnessAttachMedia(wd_media_t* m, wd_small_media_t* sm)
{
  g_sd_bulk_ctx.file  = &g_witness_file;
  g_sd_bulk_ctx.base  = WITNESS_ANCHOR;
  g_sd_small_ctx.file = &g_witness_file;
  g_sd_small_ctx.base = 0u;

  m->read        = sd_bulk_read;
  m->write       = sd_bulk_write;
  m->erase       = sd_bulk_erase;
  m->sync        = sd_bulk_sync;
  m->ctx         = &g_sd_bulk_ctx;
  m->capacity    = WITNESS_REGION;
  m->erase_block = 512u;   /* SD 扇区 */
  m->write_unit  = 1u;     /* FAT 字节级 */

  sm->read     = sd_small_read;
  sm->write    = sd_small_write;
  sm->ctx      = &g_sd_small_ctx;
  sm->capacity = WITNESS_ANCHOR;
}

/* 新建文件预填 0xFF（NAND 写前沿语义，见段注） */
static bool witnessPrefill(uint32_t total)
{
  uint8_t ff[512];
  uint32_t have = (uint32_t)g_witness_file.size();
  uint32_t remain;

  if (have >= total) {
    return true;
  }
  memset(ff, 0xFF, sizeof(ff));
  if (!g_witness_file.seek(have)) {
    return false;
  }
  remain = total - have;
  while (remain > 0u) {
    size_t chunk = (remain > sizeof(ff)) ? sizeof(ff) : remain;
    if ((size_t)g_witness_file.write(ff, chunk) != chunk) {
      return false;
    }
    remain -= (uint32_t)chunk;
  }
  g_witness_file.flush();
  return true;
}

static void witnessBegin()
{
  if (!SD_MMC.begin("/sdcard", true)) {   /* 1-bit 模式：兼容无 4-bit 排线的模组 */
    Serial.println(F("[WIT] SD_MMC mount FAIL - witness chain OFFLINE"));
    return;
  }
  if (!SD_MMC.exists(WITNESS_PATH)) {
    File f = SD_MMC.open(WITNESS_PATH, FILE_WRITE);   /* 创建 */
    if (!f) {
      Serial.println(F("[WIT] create FAIL - witness chain OFFLINE"));
      return;
    }
    f.close();
  }
  /* "r+"：读写、不截断、不 append（ESP32 FS 的 FILE_WRITE 带 O_APPEND，
   * 随机offset写会全部被赶到文件尾——必须用字符串模式显式避开） */
  g_witness_file = SD_MMC.open(WITNESS_PATH, "r+");
  if (!g_witness_file) {
    Serial.println(F("[WIT] open FAIL - witness chain OFFLINE"));
    return;
  }
  if (!witnessPrefill(WITNESS_TOTAL)) {
    Serial.println(F("[WIT] prefill FAIL - witness chain OFFLINE"));
    return;
  }

  wd_media_t m;
  wd_small_media_t sm;
  witnessAttachMedia(&m, &sm);
  /* 错误码透出：CHAIN_BROKEN = 提交区证损锁死；扫描降级不报错但
   * read_only=1（STATUS 可见，写入返 DEGRADED，RECLAIM 自愈）。 */
  g_witness_init_err = (int)wd_session_init(&g_session, &m, 0u,
                                            WITNESS_REGION, &sm);
  if (g_witness_init_err != WD_OK) {
    Serial.print(F("[WIT] session init err="));
    Serial.println(g_witness_init_err);
    return;
  }
  g_witness_ok = true;

  /* 通知对象（启动期配置，不跨重启——与判据表同理，setup 每次重设）。
   * 明文身份不入链，链上只有 SHA-256 哈希（隐私纪律同 N1）。 */
  uint8_t h[WD_HASH_LEN];
  wd_sha256("family", 6u, h);
  wd_session_set_target(&g_session, 1u, h);
  wd_sha256("emergency", 9u, h);
  wd_session_set_target(&g_session, 2u, h);

  wd_session_info_t info;
  wd_session_get_info(&g_session, &info);
  Serial.print(F("[WIT] chain head="));
  Serial.print(info.head_seq);
  Serial.print(F(" read_only="));
  Serial.println(info.read_only ? F("YES(degraded)") : F("no"));
}

/* 链上时间戳口径（喂样本 / 应答共用，单一出处）：外推纪元 + 三态可信度。
 * 不可信时 ts=0（不写假时间，seq 仍是顺序真相源）。 */
static void witnessStamp(uint32_t *ts, uint8_t *trust)
{
  uint32_t now_ms = (uint32_t)millis();
  int32_t epoch = wd_time_epoch_est(networkTimeManager.timeState(),
                                    networkTimeManager.timeCfg(), now_ms);
  *ts = (epoch < 0) ? 0u : (uint32_t)epoch;
  *trust = wd_session_clock_trust(networkTimeManager.timeState(),
                                  networkTimeManager.timeCfg(), now_ms);
}

/* 每个新鲜样本喂一次（判决核 judge 之后、待命窗口内由调用方调用）。
 * 时钟口径：样本时刻都是外推值——诚实标 EXTRAPOLATED；不可信时 ts=0
 * + UNTRUSTED（链上 seq 仍是顺序真相源，不用假时间）。 */
static void witnessFeedSample(int hr, uint16_t rr_ms)
{
  if (!g_witness_ok) {
    return;
  }
  static unsigned long last_err_print = 0;

  wd_session_in_t in;
  wd_session_out_t out;
  wd_traj_point_t pt;
  uint32_t ts;
  uint8_t trust;

  witnessStamp(&ts, &trust);
  memset(&in, 0, sizeof(in));
  in.ts = ts;
  in.clock_trust = trust;
  in.attrib_basis = WD_ATTRIB_BASIS_PPG | WD_ATTRIB_BASIS_TIME;
  in.attrib_time_ms = g_judge_cost_ms;
  in.attrib_tokens = 0u;    /* 规则判决无词元消耗——诚实零值 */
  in.field = &g_physic;
  pt.ts = in.ts;
  pt.hr = (int16_t)hr;
  pt.rr_ms = rr_ms;
  in.traj = &pt;
  in.traj_n = 1u;

  wd_status_t st = wd_session_update(&g_session, &in, &out);
  if (st != WD_OK) {
    /* 写失败不静默，但限流（DEGRADED 时每样本都会失败，10s 一条足够） */
    if ((uint32_t)(millis() - last_err_print) > 10000u) {
      last_err_print = millis();
      Serial.print(F("[WIT] update err="));
      Serial.println((int)st);
    }
    return;
  }
  if (out.notify_level > 0u) {
    /* 通知发射：本地代表示意（真实 APP/SMS/CALL 外发属产品级，
     * 本原型用 LED/蜂鸣节律区分 + 串口留痕；配对键 notify_seq 在链上） */
    g_notify_channels = out.notify_channels;
    g_notify_until = millis() + 3000u;
    Serial.print(F("[WIT] NOTIFY level="));
    Serial.print(out.notify_level);
    Serial.print(F(" ch=0x"));
    Serial.print(out.notify_channels, HEX);
    Serial.println(F(" (local indication)"));
  }
}

// ==================== 本地提示逻辑（S0-4）====================
/* 分级判决来自判决核 wd_physic（0 正常 / 1 预警 / 2 高危）；
 * 判决核保证"持续低于阈值 10 帧"才回到 NORMAL，因此 .ino 收到 NORMAL
 * 即可解除——滞回只住在判决核一处，不拆成两处。 */
enum AlarmStateType {
  ALARM_STATE_DISABLED,
  ALARM_STATE_STANDBY,
  ALARM_STATE_TRIGGERED
};

class AlarmLogicManager {
private:
  AlarmStateType currentState = ALARM_STATE_DISABLED;
  int triggerCount = 0;
  unsigned long alarmStartTime = 0;
  const unsigned long ALARM_TIMEOUT = 5UL * 60UL * 1000UL;  /* 兜底，非主解除路径 */
  bool manualOverride = false;

public:
  void update(bool armed, bool timeUntrusted, bool freshSample, uint8_t judgeLevel) {
    if (manualOverride) return;

    switch (currentState) {
      case ALARM_STATE_DISABLED:
        /* 夜间或时间不可信 → 待命。不可信是保守方向：漏检致命 > 误报可容忍 */
        if (armed) {
          currentState = ALARM_STATE_STANDBY;
          triggerCount = 0;
          if (timeUntrusted) {
            Serial.println(F("[ALARM] armed (time UNTRUSTED - records must be marked)"));
          } else {
            Serial.println(F("[ALARM] armed (night)"));
          }
        }
        break;

      case ALARM_STATE_STANDBY:
        if (!armed) {
          currentState = ALARM_STATE_DISABLED;
          triggerCount = 0;
          Serial.println(F("[ALARM] disarmed (day)"));
        } else if (freshSample) {
          if (judgeLevel >= WD_PHYSIC_LEVEL_DANGER) {
            triggerCount++;
            if (triggerCount >= configManager.config.consecutiveTriggers) {
              currentState = ALARM_STATE_TRIGGERED;
              alarmStartTime = millis();
              Serial.println(F("[ALARM] TRIGGERED (local alert)"));
            }
          } else {
            triggerCount = 0;
          }
        }
        break;

      case ALARM_STATE_TRIGGERED:
        if (!armed) {
          currentState = ALARM_STATE_DISABLED;
          Serial.println(F("[ALARM] released (day)"));
        } else if (freshSample && judgeLevel == WD_PHYSIC_LEVEL_NORMAL) {
          /* S0-4：判决核的 NORMAL 已内含"持续回落"滞回，立即解除 */
          currentState = ALARM_STATE_STANDBY;
          triggerCount = 0;
          Serial.println(F("[ALARM] released (HR back to normal)"));
        } else if (millis() - alarmStartTime > ALARM_TIMEOUT) {
          /* 兜底：数据饥饿等异常情况下不永久 latch */
          currentState = ALARM_STATE_STANDBY;
          triggerCount = 0;
          Serial.println(F("[ALARM] released (timeout backstop)"));
        }
        break;
    }
  }

  AlarmStateType getState() { return currentState; }

  void manualTriggerAlarm() {
    manualOverride = true;
    currentState = ALARM_STATE_TRIGGERED;
    alarmStartTime = millis();
    Serial.println(F("[ALARM] Manual trigger"));
  }

  void manualResetAlarm() {
    manualOverride = false;
    currentState = ALARM_STATE_STANDBY;
    triggerCount = 0;
    Serial.println(F("[ALARM] Manual reset"));
  }

  void forceDisable() {
    manualOverride = true;
    currentState = ALARM_STATE_DISABLED;
    triggerCount = 0;
    Serial.println(F("[ALARM] Force disable"));
  }
} alarmLogicManager;

// ==================== 执行器 ====================
class ActuatorManager {
private:
  const int BUZZER_PIN = 4;
  const int LED_PIN = 5;
  bool alarmActive = false;

  void blinkLed(unsigned long intervalMs) {
    unsigned long now = millis();
    int state = (now / intervalMs) % 2;
    digitalWrite(LED_PIN, state);
    digitalWrite(BUZZER_PIN, LOW);
  }

public:
  void begin() {
    pinMode(BUZZER_PIN, OUTPUT);
    pinMode(LED_PIN, OUTPUT);
    digitalWrite(BUZZER_PIN, LOW);
    digitalWrite(LED_PIN, LOW);
  }

  void triggerAlarm() {
    if (!alarmActive) {
      alarmActive = true;
      Serial.println(F("[ACT] local alert ON"));
    }
    digitalWrite(BUZZER_PIN, HIGH);
    digitalWrite(LED_PIN, HIGH);
  }

  void stopAlarm() {
    if (alarmActive) {
      alarmActive = false;
      Serial.println(F("[ACT] local alert OFF"));
    }
    digitalWrite(BUZZER_PIN, LOW);
    digitalWrite(LED_PIN, LOW);
  }

  void indicateStandby() { blinkLed(1000); }   /* 待命：1s 心跳 */
  void indicateDisabled() { blinkLed(250); }   /* 日间：快闪 */
  void indicateWarn() {                          /* 预警：常亮不发声 */
    digitalWrite(LED_PIN, HIGH);
    digitalWrite(BUZZER_PIN, LOW);
  }
  /* 通知代表示意（见证链 NOTIFY 发射时的本地节律，非 S0 报警态）：
   * CALL 4Hz+蜂鸣点鸣 / SMS 2Hz / APP 1Hz——真实外发通道属产品级 */
  void indicateNotify(uint8_t channels) {
    unsigned long now = millis();
    unsigned long interval = 1000;
    if ((channels & WD_ESC_CHANNEL_CALL) != 0u) {
      interval = 250;
    } else if ((channels & WD_ESC_CHANNEL_SMS) != 0u) {
      interval = 500;
    }
    int state = (now / interval) % 2;
    digitalWrite(LED_PIN, state);
    digitalWrite(BUZZER_PIN,
                 ((channels & WD_ESC_CHANNEL_CALL) != 0u) ? state : LOW);
  }
} actuatorManager;

// ==================== 串口命令 ====================
class SerialCommandManager {
private:
  String inputBuffer = "";
  unsigned long lastHelpTime = 0;
  const unsigned long HELP_INTERVAL = 10000;

public:
  void processCommands() {
    while (Serial.available()) {
      char c = Serial.read();
      if (c == '\n' || c == '\r') {
        if (inputBuffer.length() > 0) {
          processCommand(inputBuffer);
          inputBuffer = "";
        }
      } else {
        inputBuffer += c;
      }
    }
  }

  void processCommand(String cmd) {
    cmd.trim();
    cmd.toUpperCase();

    if (cmd == "HELP" || cmd == "?") {
      printHelp();
    } else if (cmd == "STATUS") {
      printStatus();
    } else if (cmd == "CONFIG") {
      configManager.printConfig();
    } else if (cmd.startsWith("HR ")) {
      handleHeartRateCommand(cmd.substring(3));
    } else if (cmd.startsWith("THRESH ")) {
      handleThresholdCommand(cmd.substring(7));
    } else if (cmd == "ALARM ON") {
      alarmLogicManager.manualTriggerAlarm();
    } else if (cmd == "ALARM OFF") {
      alarmLogicManager.manualResetAlarm();
    } else if (cmd == "DISABLE") {
      alarmLogicManager.forceDisable();
    } else if (cmd == "ENABLE") {
      alarmLogicManager.manualResetAlarm();
    } else if (cmd == "NIGHT ON") {
      configManager.config.nightStartHour = 0;
      configManager.config.nightEndHour = 24;
      Serial.println(F("[CMD] Night mode all day"));
    } else if (cmd == "NIGHT OFF") {
      configManager.config.nightStartHour = 23;
      configManager.config.nightEndHour = 7;
      Serial.println(F("[CMD] Night 23:00-07:00"));
    } else if (cmd == "TIME") {
      Serial.print(F("[TIME] est="));
      Serial.print(networkTimeManager.getEstimatedTime());
      Serial.print(F(" trusted="));
      Serial.println(networkTimeManager.timeUntrusted() ? F("NO") : F("yes"));
    } else if (cmd == "WIFI") {
      Serial.print(F("[WIFI] "));
      Serial.println(WiFi.status() == WL_CONNECTED ? F("OK") : F("Disconnected"));
    } else if (cmd == "REBOOT") {
      Serial.println(F("[SYS] Reboot..."));
      ESP.restart();
    } else if (cmd == "SCAN") {
      Serial.println(F("[CMD] Force rescan on next cycle"));
    } else if (cmd.startsWith("ACK ")) {
      handleAckCommand(cmd.substring(4));
    } else if (cmd == "RECLAIM") {
      handleReclaimCommand();
    } else if (cmd == "WITNESS") {
      printWitness();
    } else {
      Serial.println(F("[CMD] Unknown cmd"));
    }
  }

  void handleHeartRateCommand(String value) {
    value.trim();
    if (value == "REAL") {
      heartRateClient.setSimulatedHeartRate(-1);
    } else {
      int hr = value.toInt();
      if (hr >= 40 && hr <= 240) {
        heartRateClient.setSimulatedHeartRate(hr);
      } else {
        Serial.println(F("[CMD] HR invalid (40-240)"));
      }
    }
  }

  void handleThresholdCommand(String value) {
    int threshold = value.toInt();
    if (threshold >= 60 && threshold <= 200) {
      /* 本地测试用途：直接设定判决核的动态阈值基准 */
      g_physic.threshold = (float)threshold;
      configManager.config.heartRateThreshold = threshold;
      Serial.print(F("[CMD] Thresh: "));
      Serial.println(threshold);
    } else {
      Serial.println(F("[CMD] Thresh invalid (60-200)"));
    }
  }

  /* S1 见证链命令：ACK <FAMILY|EMERGENCY> <APP|SMS|CALL>
   * 把「谁、用什么方式应答」住上链（哈希身份 + method 位）——应答是
   * append-only 新记录，配对当前待应答通知（pending_notify_seq）。
   * 无待应答通知时由会话层拒绝：不伪造无依无据的责任事实。 */
  void handleAckCommand(String value) {
    value.trim();
    int sp = value.indexOf(' ');
    if (sp < 0) {
      Serial.println(F("[ACK] usage: ACK FAMILY|EMERGENCY APP|SMS|CALL"));
      return;
    }
    String role = value.substring(0, sp);
    String method = value.substring(sp + 1);
    method.trim();

    uint8_t hash[WD_HASH_LEN];
    if (role == "FAMILY") {
      wd_sha256("family", 6u, hash);
    } else if (role == "EMERGENCY") {
      wd_sha256("emergency", 9u, hash);
    } else {
      Serial.println(F("[ACK] role must be FAMILY or EMERGENCY"));
      return;
    }

    uint16_t m;
    if (method == "APP") {
      m = WD_ESC_ACK_METHOD_APP;
    } else if (method == "SMS") {
      m = WD_ESC_ACK_METHOD_SMS;
    } else if (method == "CALL") {
      m = WD_ESC_ACK_METHOD_CALL;
    } else {
      Serial.println(F("[ACK] method must be APP, SMS or CALL"));
      return;
    }

    if (!g_witness_ok) {
      Serial.println(F("[ACK] witness chain OFFLINE"));
      return;
    }
    uint32_t ts;
    uint8_t trust;
    witnessStamp(&ts, &trust);
    /* 带判决核快照：链上同时留下「应答时刻的判决态」，归因更完整 */
    wd_status_t st = wd_session_ack(&g_session, ts, trust, hash, m,
                                    &g_physic);
    if (st == WD_OK) {
      Serial.print(F("[ACK] sealed role="));
      Serial.print(role);
      Serial.print(F(" method="));
      Serial.println(method);
    } else if (st == WD_ERR_INVALID_ARG) {
      Serial.println(F("[ACK] no pending notify to pair (or bad method)"));
    } else {
      Serial.print(F("[ACK] err="));
      Serial.println((int)st);
    }
  }

  /* 回收（运维出口）：整区封印、序号归零重来——降级自愈 / 手动清理。
   * 序号不回退（全局单调），回收后下一条 = head_seq+1。 */
  void handleReclaimCommand() {
    if (!g_witness_ok) {
      Serial.println(F("[RECLAIM] witness chain OFFLINE"));
      return;
    }
    wd_session_info_t info;
    wd_session_get_info(&g_session, &info);
    if (info.head_seq == 0u && info.sealed_total == 0u) {
      Serial.println(F("[RECLAIM] chain empty - nothing to do"));
      return;
    }
    wd_status_t st = wd_session_reclaim(&g_session, info.head_seq);
    if (st != WD_OK) {
      Serial.print(F("[RECLAIM] err="));
      Serial.println((int)st);
      return;
    }
    wd_session_get_info(&g_session, &info);
    Serial.print(F("[RECLAIM] done - head_seq="));
    Serial.print(info.head_seq);
    Serial.print(F(" sealed_total="));
    Serial.println(info.sealed_total);
  }

  void printWitness() {
    Serial.println(F("\n=== Witness (S1) ==="));
    if (!g_witness_ok) {
      Serial.print(F("OFFLINE (init err="));
      Serial.print(g_witness_init_err);
      Serial.println(F(") - SD mount/open 失败，记录不落地"));
      return;
    }
    wd_session_info_t i;
    wd_session_get_info(&g_session, &i);
    Serial.print(F("head_seq="));
    Serial.print(i.head_seq);
    Serial.print(F(" (next="));
    Serial.print(i.head_seq + 1u);
    Serial.println(F(")"));
    Serial.print(F("sealed_total="));
    Serial.print(i.sealed_total);
    Serial.print(F(" TEL/ALM/NOT/ACK="));
    Serial.print(i.n_telemetry);
    Serial.print('/');
    Serial.print(i.n_alarm);
    Serial.print('/');
    Serial.print(i.n_notify);
    Serial.print('/');
    Serial.println(i.n_ack);
    Serial.print(F("esc_level="));
    Serial.print(i.esc_level);
    Serial.print(F(" pending_notify_seq="));
    Serial.println(i.pending_notify_seq);
    Serial.print(F("read_only="));
    Serial.println(i.read_only ? F("YES(degraded)") : F("no"));
  }

  void printHelp() {
    Serial.println(F("\n=== Cmd List ==="));
    Serial.println(F("HELP/STATUS/CONFIG/TIME/WIFI"));
    Serial.println(F("HR REAL/HR 80 - hrate ctrl"));
    Serial.println(F("ALARM ON/OFF/DISABLE/ENABLE"));
    Serial.println(F("THRESH 120/NIGHT ON/OFF"));
    Serial.println(F("REBOOT/SCAN"));
    Serial.println(F("ACK FAMILY/EMERGENCY APP/SMS/CALL - witness ack"));
    Serial.println(F("RECLAIM/WITNESS - witness chain ops"));
  }

  void printStatus() {
    bool armed = (networkTimeManager.nightState() != WD_TIME_DAY);
    bool untrusted = networkTimeManager.timeUntrusted();

    Serial.println(F("\n=== Status ==="));
    Serial.print(F("Time(est): "));
    Serial.print(networkTimeManager.getEstimatedTime());
    Serial.print(F(" trusted="));
    Serial.println(untrusted ? F("NO") : F("yes"));
    Serial.print(F("Night: "));
    switch (networkTimeManager.nightState()) {
      case WD_TIME_NIGHT:   Serial.println(F("yes")); break;
      case WD_TIME_DAY:     Serial.println(F("no"));  break;
      default:              Serial.println(F("UNKNOWN")); break;
    }
    Serial.print(F("Armed: "));
    Serial.println(armed ? F("yes") : F("no"));
    Serial.print(F("HR src: "));
    Serial.println(heartRateClient.isUsingSimulatedData() ? F("Sim") : F("Real"));
    Serial.print(F("BLE: "));
    Serial.println(heartRateClient.isConnected() ? F("connected") : F("scanning"));
    /* 血氧三态：未连接 / 设备不提供 PLX / 有值。三态必须能分开，
     * 否则"没接上"和"接上了但设备不支持"在日志里长得一样。 */
    Serial.print(F("SpO2: "));
    if (!heartRateClient.isConnected()) {
      Serial.println(F("n/a (not connected)"));
    } else if (!g_spo2_subscribed) {
      Serial.println(F("unsupported (no PLX 0x1822)"));
    } else {
      Serial.print(g_spo2_percent);
      Serial.print(F("% PR "));
      Serial.print(g_spo2_pulse_rate);
      Serial.print(F(" usable="));
      Serial.print(g_spo2_usable ? F("yes") : F("no"));
      Serial.print(F(" lowPerf="));
      Serial.print(g_spo2_low_perfusion ? F("yes") : F("no"));
      Serial.print(F(" rej="));
      Serial.print(g_spo2_rejected);
      Serial.print(F(" err="));
      Serial.println(g_spo2_parse_errors);
    }
    Serial.print(F("HR: "));
    Serial.print(g_physic.phi, 0);
    Serial.println(F(" bpm"));
    Serial.print(F("Judge: level="));
    Serial.print(g_physic.alarm_level);
    Serial.print(F(" integral="));
    Serial.print(g_physic.integral, 2);
    Serial.print(F(" theta="));
    Serial.println(g_physic.threshold, 1);
    Serial.print(F("Data: "));
    Serial.println(heartRateClient.isStale() ? F("STALE") : F("fresh"));
    Serial.print(F("Parse errs: "));
    Serial.print(heartRateClient.parseErrors());
    Serial.print(F(" contact lost: "));
    Serial.println(heartRateClient.contactLost());

    Serial.print(F("Alert: "));
    switch (alarmLogicManager.getState()) {
      case ALARM_STATE_DISABLED:  Serial.println(F("Off")); break;
      case ALARM_STATE_STANDBY:   Serial.println(F("Standby")); break;
      case ALARM_STATE_TRIGGERED: Serial.println(F("Active!")); break;
    }

    Serial.print(F("WiFi: "));
    Serial.println(WiFi.status() == WL_CONNECTED ? F("OK") : F("Disconnected"));

    /* S1 见证链一行摘要（详见 WITNESS 命令） */
    if (g_witness_ok) {
      wd_session_info_t wi;
      wd_session_get_info(&g_session, &wi);
      Serial.print(F("Witness: head="));
      Serial.print(wi.head_seq);
      Serial.print(F(" sealed="));
      Serial.print(wi.sealed_total);
      Serial.print(F(" TEL/ALM/NOT/ACK="));
      Serial.print(wi.n_telemetry);
      Serial.print('/');
      Serial.print(wi.n_alarm);
      Serial.print('/');
      Serial.print(wi.n_notify);
      Serial.print('/');
      Serial.print(wi.n_ack);
      Serial.print(F(" esc="));
      Serial.print(wi.esc_level);
      Serial.print(F(" pend="));
      Serial.print(wi.pending_notify_seq);
      Serial.print(F(" read_only="));
      Serial.println(wi.read_only ? F("YES(degraded)") : F("no"));
    } else {
      Serial.print(F("Witness: OFFLINE err="));
      Serial.println(g_witness_init_err);
    }
  }

  void autoUpdateStatus() {
    static unsigned long lastUpdate = 0;
    unsigned long now = millis();

    if (now - lastUpdate > HELP_INTERVAL) {
      lastUpdate = now;
      printStatus();
    }
  }
} serialCommandManager;

// ==================== 主程序 ====================
void setup() {
  Serial.begin(115200);
  delay(1000);

  Serial.println(F("\n=== ESP32-C6 HR recorder (BLE + witness chain, S0-S1) ==="));

  wd_physic_params_default(&g_physic_params);
  /* 用户设定的提示阈值作为判决核的动态阈值基准 θ(0) */
  wd_physic_init(&g_physic, (float)configManager.config.heartRateThreshold);

  configManager.printConfig();
  actuatorManager.begin();
  networkTimeManager.begin();
  heartRateClient.begin();
  witnessBegin();   /* S1：见证链介质适配（SD 失败不影响其余功能） */

  Serial.println(F("\nSystem ready! Type HELP for cmds"));
}

void loop() {
  /* 1. 串口命令 */
  serialCommandManager.processCommands();

  /* 2. 时间与待命状态（S0-3：UNKNOWN 也保持待命，记录打不可信标记） */
  networkTimeManager.update();
  bool armed = (networkTimeManager.nightState() != WD_TIME_DAY);
  bool timeUntrusted = networkTimeManager.timeUntrusted();

  /* 3. 心率数据（真实：BLE 通知；模拟：1Hz 喂入） */
  heartRateClient.update();
  int currentHR = 0;
  bool freshSample = heartRateClient.consumeSample(&currentHR);

  /* 4. 判决核（S0-1）：只有新鲜样本进入动力学 */
  if (freshSample) {
    uint32_t t0 = micros();
    wd_physic_update(&g_physic, currentHR, &g_physic_params);
    wd_physic_judge(&g_physic, &g_physic_params);
    /* 算力归因：本次判决耗时（向上取整 ms，避免快判决记 0） */
    g_judge_cost_ms = (uint32_t)((micros() - t0 + 999u) / 1000u);
  }

  /* 5. 提示逻辑（S0-4：判决核 NORMAL 即解除） */
  alarmLogicManager.update(armed, timeUntrusted, freshSample,
                           g_physic.alarm_level);

  /* 5.5 见证链（S1）：待命窗口内每个新鲜样本住链（日间不记——设备
   * 没在看守，不占链上空间；记录窗口 = 待命窗口） */
  if (freshSample && armed) {
    witnessFeedSample(currentHR, g_last_rr_ms);
  }

  /* 6. 执行器（S1 通知脉冲优先：链上发出通知的 3s 窗口内让位给
   * indicateNotify 代表示意，过期清零交回状态指示） */
  if (g_notify_until != 0u && (long)(millis() - g_notify_until) < 0) {
    actuatorManager.indicateNotify(g_notify_channels);
  } else {
    g_notify_until = 0u;
    g_notify_channels = 0u;
    switch (alarmLogicManager.getState()) {
    case ALARM_STATE_DISABLED:
      actuatorManager.indicateDisabled();
      break;
    case ALARM_STATE_STANDBY:
      if (freshSample && g_physic.alarm_level == WD_PHYSIC_LEVEL_WARN) {
        actuatorManager.indicateWarn();      /* 一级偏离：常亮不发声 */
      } else {
        actuatorManager.indicateStandby();
      }
      break;
    case ALARM_STATE_TRIGGERED:
      actuatorManager.triggerAlarm();
      break;
    }
  }

  /* 7. 自动状态输出 */
  serialCommandManager.autoUpdateStatus();

  delay(100);
}
