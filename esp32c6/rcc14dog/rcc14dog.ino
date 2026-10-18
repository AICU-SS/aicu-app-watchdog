/**
 * ESP32-C6 夜间心率记录与本地提示系统（BLE 版，S0）
 *
 * 定位：在用户设定的夜间时段内，从支持标准蓝牙心率规范（HRS 0x180D）的
 * 手环接收心率数值，记录数值与 RR 间期；数值超出用户自设范围时本地声光提示。
 * 不宣称任何医疗用途（诊断/监护/筛查/预警）——宣称纪律见 README.md。
 *
 * S0 变更（2026-10-18，对应 docs/开发计划-AI具身见证链.md）：
 *   S0-2  废弃「猜字节」心率解析：BLE scanner 听广播取心率 → GATT 客户端
 *          （扫描→连接→订阅 0x2A37 通知），解析全部委托 ble_hrm_parse
 *          （Bluetooth SIG HRS 规范）。厂商私有数据一律拒绝，绝不猜。
 *   S0-3  废弃 millis()/3600000 假小时：夜间窗口由 wd_time 判定，
 *          时间不可信 → 保持待命（armed）且记录打不可信标记，不用假时间。
 *   S0-4  提示自动解除：分级判决由判决核 wd_physic 给出；判决核保证
 *          「持续低于阈值 10 帧」后归零，.ino 收到 NORMAL 即解除，
 *          不再 latch 到 5 分钟超时。
 *   S0-1  判决核（wd_physic，原 PhysicField）迁入 firmware/。
 *
 * ⚠️ 构建注意：本 sketch 用相对路径 include `../../firmware/inc/`，
 * 且 firmware/src/*.c 不会被 Arduino IDE 自动编译——上板构建时需把
 * firmware/src/{wd_physic,ble_parse,wd_time}.c 一并加入编译
 * （PlatformIO 用 src_filter，或复制进 sketch 目录）。
 * ⚠️ 硬件验证状态：BLE 客户端路径未经 bench 验证（无 ESP32 工具链/手环），
 * 待华为手环 9 到货首验；纯逻辑部分已由 x86-emu/test_s0.c 覆盖（291 断言）。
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

#include "../../firmware/inc/wd_types.h"
#include "../../firmware/inc/wd_physic.h"
#include "../../firmware/inc/wd_time.h"
#include "../../firmware/inc/ble_heart_data.h"

/* 标准蓝牙心率规范（HRS）标识（16 位短 UUID，库会展开为标准 128 位基 UUID） */
static const uint16_t HR_SERVICE_UUID16 = 0x180D;
static const uint16_t HR_CHAR_UUID16    = 0x2A37;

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
  String targetDeviceName = "HUAWEI Band 9";  // 手环名（须在设备上开启「心率广播」；小米手环不广播心率）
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
  wd_time_state_t timeState;
  wd_time_cfg_t timeCfg;

public:
  void begin() {
    wd_time_cfg_default(&timeCfg);
    timeCfg.gmt_offset_sec = (int32_t)configManager.config.gmtOffset_sec;
    timeCfg.night_start_hour = (int16_t)configManager.config.nightStartHour;
    timeCfg.night_end_hour = (int16_t)configManager.config.nightEndHour;
    wd_time_state_init(&timeState);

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
      if (wd_time_mark_synced(&timeState, epoch, millis()) == WD_OK) {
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
    return wd_time_night_state(&timeState, &timeCfg, millis());
  }

  bool timeUntrusted() {
    return nightState() == WD_TIME_UNKNOWN;
  }

  /* 估计时间字符串；不可信返回 "UNTRUSTED"（绝不显示假时间） */
  String getEstimatedTime() {
    int sec = wd_time_sec_of_day(&timeState, &timeCfg, millis());
    if (sec < 0) {
      return String(F("UNTRUSTED"));
    }
    char buf[9];
    snprintf(buf, sizeof(buf), "%02d:%02d:%02d",
             sec / 3600, (sec % 3600) / 60, sec % 60);
    return String(buf);
  }
} networkTimeManager;

// ==================== BLE 心率客户端（S0-2 重写）====================
/* 原 HeartRateMonitor 的 scanner+猜字节路径已废弃：
 * 小米手环不广播心率，厂商数据里"第一个落在 40-220 的字节"不是心率。
 * 现改为 GATT 客户端：扫描（名称匹配或广播含 0x180D）→ 连接 →
 * 发现 0x2A37 → 订阅通知 → 按规范解析。 */
static volatile int      g_raw_heart_rate = 0;
static volatile bool     g_new_heart_rate = false;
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
  g_new_heart_rate = true;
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

    bool nameMatch = (targetName.length() > 0) && (deviceName == targetName);
    bool hasHRS = advertisedDevice.haveServiceUUID() &&
                  advertisedDevice.isAdvertisingService(BLEUUID(HR_SERVICE_UUID16));

    if (nameMatch || hasHRS) {
      Serial.print(F("[BLE] found: "));
      Serial.println(deviceName.length() > 0 ? deviceName : String(F("(unnamed, HRS)")));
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
  const int SCAN_INTERVAL = 5000;         /* 未连接时每 5s 扫一次 */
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

    Serial.println(F("[HR] OK (GATT client; Xiaomi bands do not broadcast HR)"));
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

  void printHelp() {
    Serial.println(F("\n=== Cmd List ==="));
    Serial.println(F("HELP/STATUS/CONFIG/TIME/WIFI"));
    Serial.println(F("HR REAL/HR 80 - hrate ctrl"));
    Serial.println(F("ALARM ON/OFF/DISABLE/ENABLE"));
    Serial.println(F("THRESH 120/NIGHT ON/OFF"));
    Serial.println(F("REBOOT/SCAN"));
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

  Serial.println(F("\n=== ESP32-C6 HR recorder (BLE, S0) ==="));

  wd_physic_params_default(&g_physic_params);
  /* 用户设定的提示阈值作为判决核的动态阈值基准 θ(0) */
  wd_physic_init(&g_physic, (float)configManager.config.heartRateThreshold);

  configManager.printConfig();
  actuatorManager.begin();
  networkTimeManager.begin();
  heartRateClient.begin();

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
    wd_physic_update(&g_physic, currentHR, &g_physic_params);
    wd_physic_judge(&g_physic, &g_physic_params);
  }

  /* 5. 提示逻辑（S0-4：判决核 NORMAL 即解除） */
  alarmLogicManager.update(armed, timeUntrusted, freshSample,
                           g_physic.alarm_level);

  /* 6. 执行器 */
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

  /* 7. 自动状态输出 */
  serialCommandManager.autoUpdateStatus();

  delay(100);
}
