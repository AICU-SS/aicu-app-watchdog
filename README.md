# 心率看门狗蓝牙版 (Watchdog4heart-BT)

> **⚠️ 项目暂停**：小米手环心率广播条件苛刻，等待华为手环9测试后再继续开发

---

## 📁 项目概述

基于 BLE-scanner 模式的智能手环心率硬件看门狗，用于夜间心率过高时的声光报警。

**目标**：夜间睡眠时监测心率，当心率超过阈值时触发报警，防止夜间唤醒失效。

---

## 📅 项目状态

| 阶段 | 状态 | 说明 |
|------|------|------|
| BLE 心跳监听 | 已完成 | 可扫描小米手环广播 |
| 基础报警功能 | 已完成 | 蜂鸣器+LED报警 |
| 硬件优化 | 未开始 | 等待新硬件 |
| 系统集成 | 未开始 | 等待新硬件 |

---

## ⚠️ 项目暂停原因

**小米手环心率广播限制**：
- 小米手环仅在特定条件下广播心率数据
- 需要手环处于"正在测量心率"状态
- 广播间隔不规律，难以实现可靠监听
- 测试发现心率数据经常为空（N/A）

**后续计划**：
- 等待华为手环9到货后重新测试
- 华为手环支持连续心率广播，更适合此应用场景

---

## 📁 项目结构

```
Watchdog4heart-BT/
├── README.md              # 项目总览（本文件）
├── LICENSE               # Apache 2.0
├── esp32c6/              # ESP32-C6 固件
│   └── rcc14dog/         # 主程序
│       └── rcc14dog.ino  # Arduino 源码
└── docs/                 # 文档目录
```

---

## 🔧 硬件需求

- **主控**：ESP32-C6 开发板
- **蜂鸣器**：有源蜂鸣器（GPIO 4）
- **LED**：LED指示灯（GPIO 5）
- **电源**：3.3V 供电

---

## 🚀 快速开始

### 环境要求
- Arduino IDE 2.0+
- ESP32 开发板支持包
- 内置 BLE 库（无需额外安装）

### 配置参数

在 `rcc14dog.ino` 中修改配置：

```cpp
struct SystemConfig {
  const char* ssid = "Hi_juice";           // WiFi SSID
  const char* password = "aa555888";       // WiFi 密码
  String targetDeviceName = "Mi Smart Band 5";  // 手环名称
  int heartRateThreshold = 140;            // 报警阈值
  int nightStartHour = 23;                 // 夜间开始时间
  int nightEndHour = 7;                    // 夜间结束时间
};
```

### 串口命令

连接串口后可用命令：

| 命令 | 功能 |
|------|------|
| `HELP` | 显示命令列表 |
| `STATUS` | 显示系统状态 |
| `CONFIG` | 显示配置 |
| `HR 80` | 设置模拟心率 |
| `HR REAL` | 使用真实心率 |
| `THRESH 140` | 设置报警阈值 |
| `ALARM ON/OFF` | 手动控制报警 |
| `NIGHT ON/OFF` | 夜间模式开关 |
| `REBOOT` | 重启系统 |

---

## 📊 功能特性

- ✅ WiFi 连接与 NTP 时间同步
- ✅ BLE 扫描与设备发现
- ✅ 心率滤波（滑动平均）
- ✅ 夜间模式自动检测
- ✅ 声光报警输出
- ✅ 串口命令控制
- ✅ 模拟心率测试模式

---

## 📝 代码说明

### 核心组件

1. **ConfigManager** - 配置管理
2. **NetworkTimeManager** - 网络时间同步
3. **HeartRateMonitor** - 心率监测
4. **AlarmLogicManager** - 报警逻辑
5. **ActuatorManager** - 执行器控制
6. **SerialCommandManager** - 串口命令

### 报警逻辑

```
禁用模式 → 夜间检测 → 待机模式 → 心率超标计数 → 报警触发
                                   ↓
                              连续超标3次
```

---

## 📅 历史记录

| 日期 | 版本 | 说明 |
|------|------|------|
| 2024-XX-XX | v0.1 | 初始版本，BLE扫描 + 串口输出 |
| 2024-XX-XX | v0.2 | 添加报警逻辑和GPIO控制 |
| 2024-XX-XX | v0.3 | 添加NTP时间同步 |
| 2024-XX-XX | v0.4 | 修复NimBLE兼容性问题 |
| 2024-XX-XX | v0.5 | 切换到内置BLE库，优化代码大小 |

---

## 📄 许可证

Apache 2.0 License - 详见 LICENSE 文件

---

## 📞 联系方式

如有问题或建议，欢迎提交 Issue 或 PR。

---

> *等待华为手环9测试后继续开发*
