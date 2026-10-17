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
```

## 约定

1. **include guard**：`WD_<NAME>_H`
2. **C++ 兼容**：所有头文件用 `extern "C"` 包裹（ESP32 侧 `.ino` 是 C++）
3. **只放声明**：不放在头文件中定义变量或实现函数（避免多重定义）
4. **依赖显式**：用到哪个类型就 include 哪个头文件，不依赖间接包含

## 历史遗留占位

`baseline_gradient_fit.h`、`ble_heart_data.h`、`dynamic_damping_ctrl.h`、`math_derivatrive_calc.h`、`threahold_integral_alarm.h` 目前为 **0 字节**，S0 阶段统一处理（含重命名），见 `../README.md`。
