/**
 * ESP32-C6 夜间心率报警系统 (内置 BLE 版本)
 * 使用 ESP32 Arduino 核心自带的 BLE 库，避免 NimBLE 配置冲突
 */

#include <WiFi.h>
#include <NTPClient.h>
#include <WiFiUdp.h>
#include <BLEDevice.h>
#include <BLEUtils.h>
#include <BLEScan.h>
#include <BLEAdvertisedDevice.h>

// ==================== 配置管理器 ====================
struct SystemConfig {
  const char* ssid = "Hi_juice";
  const char* password = "aa555888";
  const char* ntpServer = "ntp.aliyun.com";
  long gmtOffset_sec = 8 * 3600;
  int daylightOffset_sec = 0;
  int nightStartHour = 23;
  int nightEndHour = 7;
  int heartRateThreshold = 140;
  int heartRateFilterSize = 5;
  int consecutiveTriggers = 3;
  String targetDeviceName = "Mi Smart Band 5";
};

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

// ==================== 网络时间管理器 ====================
WiFiUDP ntpUDP;
NTPClient *timeClient = nullptr;

class NetworkTimeManager {
private:
  bool timeSynced = false;
  unsigned long lastSyncTime = 0;
  const unsigned long SYNC_INTERVAL = 24 * 3600 * 1000;

public:
  void begin() {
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
      if (syncTime()) {
        timeSynced = true;
        lastSyncTime = millis();
      }
    } else {
      Serial.println(F("\nWiFi FAIL"));
    }
  }

  bool syncTime() {
    if (timeClient && timeClient->forceUpdate()) {
      Serial.println(F("NTP OK"));
      Serial.print(F("Time: "));
      Serial.println(getFormattedTime());
      return true;
    }
    Serial.println(F("NTP FAIL"));
    return false;
  }

  String getFormattedTime() {
    if (!timeClient) return "N/A";
    timeClient->update();
    return timeClient->getFormattedTime();
  }

  int getCurrentHour() {
    if (!timeClient) return -1;
    timeClient->update();
    return timeClient->getHours();
  }

  bool isNightTime() {
    int currentHour = getCurrentHour();
    if (currentHour < 0) {
      currentHour = (millis() / 3600000) % 24;
      return (currentHour >= 20 || currentHour < 8);
    }
    
    int start = configManager.config.nightStartHour;
    int end = configManager.config.nightEndHour;
    
    if (start < end) {
      return (currentHour >= start && currentHour < end);
    } else {
      return (currentHour >= start || currentHour < end);
    }
  }

  void update() {
    if (!timeSynced && WiFi.status() == WL_CONNECTED) {
      if (syncTime()) {
        timeSynced = true;
        lastSyncTime = millis();
      }
    }
    if (timeSynced && (millis() - lastSyncTime > SYNC_INTERVAL)) {
      timeSynced = false;
    }
  }
} networkTimeManager;

// ==================== 心率监测管理器 ====================
static int rawHeartRate = 0;
static bool newHeartRateAvailable = false;
static int* heartRateBuffer = nullptr;
static int bufferIndex = 0;
static int bufferSum = 0;
static int bufferCount = 0;
static bool useSimulatedHeartRate = false;
static int simulatedHeartRate = 80;

// 内置 BLE 扫描回调类
class MyBLEScanCallbacks : public BLEAdvertisedDeviceCallbacks {
  void onResult(BLEAdvertisedDevice advertisedDevice) {
    String deviceName = advertisedDevice.getName().c_str();
    String targetName = configManager.config.targetDeviceName;
    
    if (deviceName == targetName) {
      Serial.println(F("[BLE] Found: ") + deviceName);
      
      // 打印地址
      Serial.print(F("[BLE] Addr: "));
      Serial.println(advertisedDevice.getAddress().toString().c_str());
      
      // 打印制造商数据
      if (advertisedDevice.haveManufacturerData()) {
        std::string mData = advertisedDevice.getManufacturerData();
        Serial.print(F("[BLE] Manuf data len: "));
        Serial.println(mData.length());
        
        Serial.print(F("[BLE] Manuf data (hex): "));
        for (int i = 0; i < mData.length(); i++) {
          uint8_t b = (uint8_t)mData[i];
          if (b < 0x10) Serial.print("0");
          Serial.print(b, HEX);
          Serial.print(" ");
        }
        Serial.println();
        
        // 尝试解析小米手环数据
        if (mData.length() >= 4) {
          // 小米手环的心率可能在不同位置，尝试几种可能
          for (int i = 0; i < mData.length(); i++) {
            uint8_t hr = (uint8_t)mData[i];
            if (hr >= 40 && hr <= 220) {
              Serial.print(F("[BLE] Possible HR at idx "));
              Serial.print(i);
              Serial.print(F(": "));
              Serial.println(hr);
              
              rawHeartRate = hr;
              newHeartRateAvailable = true;
              break;
            }
          }
        }
      }
    }
  }
};

class HeartRateMonitor {
private:
  unsigned long lastScanTime = 0;
  const int SCAN_INTERVAL = 5000;
  bool isScanning = false;
  BLEScan* pBLEScan;
  MyBLEScanCallbacks* callbacks;

public:
  void begin() {
    Serial.println(F("[HR] Init..."));
    
    // 初始化内置 BLE
    BLEDevice::init("ESP32-C6-HR");
    
    // 获取扫描器
    pBLEScan = BLEDevice::getScan();
    
    // 创建回调实例
    callbacks = new MyBLEScanCallbacks();
    pBLEScan->setAdvertisedDeviceCallbacks(callbacks);
    
    // 设置扫描参数
    pBLEScan->setActiveScan(true);
    pBLEScan->setInterval(100);
    pBLEScan->setWindow(50);
    
    // 初始化滤波缓冲区
    int filterSize = configManager.config.heartRateFilterSize;
    heartRateBuffer = new int[filterSize];
    for (int i = 0; i < filterSize; i++) heartRateBuffer[i] = 0;
    bufferSum = 0;
    bufferIndex = 0;
    bufferCount = 0;
    
    Serial.println(F("[HR] OK"));
  }

  void update() {
    if (useSimulatedHeartRate) return;
    
    unsigned long now = millis();
    
    if (!isScanning && (now - lastScanTime > SCAN_INTERVAL)) {
      isScanning = true;
      Serial.println(F("[BLE] Scanning..."));
      
      // 扫描 3 秒
      pBLEScan->start(3);
      
      lastScanTime = now;
      isScanning = false;
    }
  }

  int getLatestHeartRate() {
    if (useSimulatedHeartRate) {
      return simulatedHeartRate;
    }
    
    if (!newHeartRateAvailable) return -1;
    
    newHeartRateAvailable = false;
    
    int filterSize = configManager.config.heartRateFilterSize;
    bufferSum = bufferSum - heartRateBuffer[bufferIndex] + rawHeartRate;
    heartRateBuffer[bufferIndex] = rawHeartRate;
    bufferIndex = (bufferIndex + 1) % filterSize;
    
    if (bufferCount < filterSize) bufferCount++;
    int filteredHR = bufferSum / bufferCount;
    
    return filteredHR;
  }
  
  void setSimulatedHeartRate(int hr) {
    if (hr < 0) {
      useSimulatedHeartRate = false;
      Serial.println(F("[HR] Back to real"));
    } else if (hr >= 40 && hr <= 240) {
      useSimulatedHeartRate = true;
      simulatedHeartRate = hr;
      Serial.print(F("[HR] Sim: "));
      Serial.print(hr);
      Serial.println(F(" bpm"));
    }
  }
  
  bool isUsingSimulatedData() {
    return useSimulatedHeartRate;
  }
} heartRateMonitor;

// ==================== 报警逻辑管理器 ====================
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
  const unsigned long ALARM_TIMEOUT = 5 * 60 * 1000;
  bool manualOverride = false;

public:
  void update(bool isNightTime, int currentHeartRate) {
    if (manualOverride) return;
    
    switch (currentState) {
      case ALARM_STATE_DISABLED:
        if (isNightTime) {
          currentState = ALARM_STATE_STANDBY;
          triggerCount = 0;
          Serial.println(F("[ALARM] Night mode"));
        }
        break;
        
      case ALARM_STATE_STANDBY:
        if (!isNightTime) {
          currentState = ALARM_STATE_DISABLED;
          triggerCount = 0;
          Serial.println(F("[ALARM] Day mode"));
        } else if (currentHeartRate > 0) {
          if (currentHeartRate > configManager.config.heartRateThreshold) {
            triggerCount++;
            Serial.print(F("[ALARM] High HR! Count: "));
            Serial.println(triggerCount);
            
            if (triggerCount >= configManager.config.consecutiveTriggers) {
              currentState = ALARM_STATE_TRIGGERED;
              alarmStartTime = millis();
              Serial.println(F("[ALARM] TRIGGERED!"));
            }
          } else {
            triggerCount = 0;
          }
        }
        break;
        
      case ALARM_STATE_TRIGGERED:
        if (!isNightTime) {
          currentState = ALARM_STATE_DISABLED;
          Serial.println(F("[ALARM] Day - released"));
        } else if (millis() - alarmStartTime > ALARM_TIMEOUT) {
          currentState = ALARM_STATE_STANDBY;
          triggerCount = 0;
          Serial.println(F("[ALARM] Timeout"));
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

// ==================== 执行器管理器 ====================
class ActuatorManager {
private:
  const int BUZZER_PIN = 4;
  const int LED_PIN = 5;
  bool alarmActive = false;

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
      Serial.println(F("[ACT] Alarm ON"));
    }
    digitalWrite(BUZZER_PIN, HIGH);
    digitalWrite(LED_PIN, HIGH);
  }
  
  void stopAlarm() {
    if (alarmActive) {
      alarmActive = false;
      Serial.println(F("[ACT] Alarm OFF"));
    }
    digitalWrite(BUZZER_PIN, LOW);
    digitalWrite(LED_PIN, LOW);
  }
  
  void indicateStandby() {
    unsigned long now = millis();
    int state = (now / 1000) % 2;
    digitalWrite(LED_PIN, state);
    digitalWrite(BUZZER_PIN, LOW);
  }
  
  void indicateDisabled() {
    unsigned long now = millis();
    int state = (now / 500) % 2;
    digitalWrite(LED_PIN, state);
    digitalWrite(BUZZER_PIN, LOW);
  }
} actuatorManager;

// ==================== 串口命令管理器 ====================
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
      Serial.print(F("[TIME] "));
      Serial.println(networkTimeManager.getFormattedTime());
    } else if (cmd == "WIFI") {
      Serial.print(F("[WIFI] "));
      Serial.println(WiFi.status() == WL_CONNECTED ? F("OK") : F("Disconnected"));
    } else if (cmd == "REBOOT") {
      Serial.println(F("[SYS] Reboot..."));
      ESP.restart();
    } else if (cmd == "SCAN") {
      Serial.println(F("[CMD] Force scan"));
    } else {
      Serial.println(F("[CMD] Unknown cmd"));
    }
  }
  
  void handleHeartRateCommand(String value) {
    value.trim();
    if (value == "REAL") {
      heartRateMonitor.setSimulatedHeartRate(-1);
    } else {
      int hr = value.toInt();
      if (hr >= 40 && hr <= 240) {
        heartRateMonitor.setSimulatedHeartRate(hr);
      } else {
        Serial.println(F("[CMD] HR invalid (40-240)"));
      }
    }
  }
  
  void handleThresholdCommand(String value) {
    int threshold = value.toInt();
    if (threshold >= 60 && threshold <= 200) {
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
    bool isNight = networkTimeManager.isNightTime();
    int currentHR = heartRateMonitor.getLatestHeartRate();
    
    Serial.println(F("\n=== Status ==="));
    Serial.print(F("Time: "));
    Serial.println(networkTimeManager.getFormattedTime());
    Serial.print(F("Night: "));
    Serial.println(isNight ? F("Yes") : F("No"));
    Serial.print(F("HR src: "));
    Serial.println(heartRateMonitor.isUsingSimulatedData() ? F("Sim") : F("Real"));
    Serial.print(F("HR: "));
    if (currentHR > 0) Serial.print(currentHR); else Serial.print(F("N/A"));
    Serial.println(F(" bpm"));
    
    Serial.print(F("Alarm: "));
    switch (alarmLogicManager.getState()) {
      case ALARM_STATE_DISABLED: Serial.println(F("Off")); break;
      case ALARM_STATE_STANDBY: Serial.println(F("Standby")); break;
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
  
  Serial.println(F("\n=== ESP32-C6 HR Alarm (BLE) ==="));
  
  configManager.printConfig();
  actuatorManager.begin();
  networkTimeManager.begin();
  heartRateMonitor.begin();
  
  Serial.println(F("\nSystem ready!"));
  Serial.println(F("Type HELP for cmds"));
}

void loop() {
  // 1. 处理串口命令
  serialCommandManager.processCommands();
  
  // 2. 更新系统状态
  networkTimeManager.update();
  bool isNight = networkTimeManager.isNightTime();
  heartRateMonitor.update();
  int currentHR = heartRateMonitor.getLatestHeartRate();
  alarmLogicManager.update(isNight, currentHR);
  
  // 3. 控制执行器
  switch (alarmLogicManager.getState()) {
    case ALARM_STATE_DISABLED:
      actuatorManager.indicateDisabled();
      break;
    case ALARM_STATE_STANDBY:
      actuatorManager.indicateStandby();
      break;
    case ALARM_STATE_TRIGGERED:
      actuatorManager.triggerAlarm();
      break;
  }
  
  // 4. 自动状态更新
  serialCommandManager.autoUpdateStatus();
  
  delay(100);
}
