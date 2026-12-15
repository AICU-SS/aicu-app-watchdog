# inc/ — 头文件

## 依赖顺序

```
wd_types.h          （基础：状态码、帧头、锚点结构、介质抽象）
    ├── wd_chain.h     链式哈希
    ├── wd_anchor.h    锚点（定义 wd_small_media_t）
    │       └── wd_contract.h  阈值契约（依赖 wd_small_media_t）
    ├── wd_dwregion.h  直写持久化区（依赖 wd_chain；定义 wd_record_cb）
    │       ├── wd_vbus.h      虚拟总线
    │       └── wd_svcport.h   取证/年检口（依赖 wd_record_cb + wd_view）
    └── wd_view.h      偏移/原始双视图

协议与判决（不依赖上述见证链模块，可独立使用）：
    wd_physic.h       判决核（只依赖 wd_types.h 的状态码）
    ble_heart_data.h  HRM 心率解析 0x2A37（只依赖 wd_types.h 的状态码）
    ble_spo2.h        PLX 血氧解析 0x2A5E（只依赖 wd_types.h 的状态码）
    wd_time.h         可信时间（只依赖 wd_types.h 的状态码）
```

`ble_heart_data.h` 与 `ble_spo2.h` 是**并列的两个协议解析器**，互不依赖：两者只跟"标准蓝牙特性"打交道，不跟"哪家设备"打交道。这是数据源可替换的前提——换设备只影响 `.ino` 里的扫描/订阅逻辑，不影响解析层。

## 约定

1. **include guard**：`WD_<NAME>_H` / `BLE_<NAME>_H`
2. **C++ 兼容**：所有头文件用 `extern "C"` 包裹（ESP32 侧 `.ino` 是 C++）
3. **只放声明**：不放在头文件中定义变量或实现函数（避免多重定义）
4. **依赖显式**：用到哪个类型就 include 哪个头文件，不依赖间接包含

## 空占位已清理（2026-12-15）

原 5 个 0 字节占位文件已删除：`baseline_gradient_fit.h`、`dynamic_damping_ctrl.h`、`impedance_adjust.c`（`../src/`）、`main.c`（`../src/`）、`../src/README.md`。理由：**占位文件不传递任何信息**，需要时按阶段新建即可，留着只会让目录树骗人。

- 更早已删除：`math_derivatrive_calc.h`、`threahold_integral_alarm.h`（拼写错误且功能被 `wd_physic.h` 取代）。
- 已填充：`ble_heart_data.h`（S0-2，HRM 规范解析）、`ble_spo2.h`（2026-12-15，PLX 规范解析）。
