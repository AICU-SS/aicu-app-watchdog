# src/ — 源码与头文件（扁平）

2026-12-15 治理轮起 `inc/` 与 `src/` 合并为本目录。本仓头文件只有 app 自己的
（没有对外稳定 ABI 承诺），分两目录只是多一层跳转；cane / tomato 的 `fw/` 也是扁平的。

## 依赖顺序

```
wd_types.h          （基础：状态码、帧头、锚点结构、介质抽象）

vendor 内核（主仓抄本，只读；见 ../README.md「主仓 vendoring 纪律」）：
sha256.h            ← 哈希内核（impl/crypto 抄本）
aicu_seal.h         ← 链式哈希 + 锚点契约 + 后端函数指针表（impl/seal 抄本）
aicu_seal_file.c    ← 文件后端（主仓 storage_file.c 抄本；单槽 FILE*，仅 PC/模拟用）
aicu_bus_handler.h  ← hex / cmd token / 事件→JSON（impl/bus 抄本）
aicu_port.h         ← 传输抽象接口（impl/transport 抄本）
specs/*.h           ← 主仓只读标准头（bus 协议枚举、witness record 常量等）

见证链：
aicu_seal.h ──┬── wd_chain.h      链式哈希语义（chain_step → aicu_seal_chain_hash）
              ├── wd_dwregion.h   直写持久化区（依赖 wd_chain；定义 wd_record_cb）
              │      └── wd_vbus.h       虚拟总线（**唯一写入口**）
              └── wd_anchor.h     锚点（定义 wd_small_media_t）
                     └── wd_anchor_backend.h  锚点 → aicu_seal_backend_t 适配（新增）
                            └── wd_contract.h  阈值契约（S2 占位）
        wd_vbus.h ──┬── wd_session.h   见证会话（唯一住链路径）
                    └── wd_svcport.h   取证/年检口（S3 占位）
        wd_view.h              偏移/原始双视图（S2 占位）

设备协议与判决（不依赖见证链，可独立使用）：
    wd_physic.h       判决核（只依赖 wd_types.h 的状态码）
    ble_heart_data.h  HRM 心率解析 0x2A37（定义在 ble_parse.c）
    ble_spo2.h        PLX 血氧解析 0x2A5E
    wd_time.h         可信时间

域桥接（bridge 层，见 wd_bus_endpoint.h 的四层分离说明）：
    wd_bus_endpoint.h  switch(cmd) → wd_session_*；只经会话下探 vbus，不直接碰介质
```

`ble_heart_data.h` 与 `ble_spo2.h` 是**并列的两个协议解析器**，互不依赖：两者只跟
"标准蓝牙特性"打交道，不跟"哪家设备"打交道。这是数据源可替换的前提——换设备只影响
上板 sketch 里的扫描/订阅逻辑，不影响解析层。

## 分层铁律（改本目录前必读）

| 层 | 归属 | 能做什么 |
|---|---|---|
| ① transport | 本仓自选（BLE GATT / USB CDC / 将来 HTTP） | 收发字节流 |
| ② handler | 主仓 `impl/bus/` 抄本（`aicu_bus_handler.*`） | 纯函数：hex / 精确 token / 事件→JSON。**零存储语义** |
| ③ bridge | 本仓 `wd_bus_endpoint.*` | `switch(cmd)` → 域接口。app 特有，不上升 |
| ④ vbus | 本仓 `wd_vbus.*` | 存储语义总线：唯一写入口 + 降级只读 + 两阶段验证 |

**③ 调 ④ 的 seal，不是替换 ④；② 是协议工具，不是存储层。**
这两句读反了就会写出「用 JSON 层替掉唯一写入口」或「用单槽后端替掉双槽掉电保护」的事故
（分类判据与后果见 `doc/🟠-decision/01-开发计划.md` 与 fw/README 的分类铁律表）。

## 约定

1. **include guard**：`WD_<NAME>_H` / `BLE_<NAME>_H` / `AICU_*`（vendor 抄本沿用主仓）
2. **C++ 兼容**：本仓头文件用 `extern "C"` 包裹（上板 sketch 是 C++）
3. **只放声明**：不放在头文件中定义变量或实现函数（避免多重定义；`static inline` 纯函数除外）
4. **依赖显式**：用到哪个类型就 include 哪个头文件，不依赖间接包含
5. **vendor 抄本禁改**：`sha256.*` / `aicu_seal*` / `aicu_bus_handler.*` / `aicu_port.h`
   由主仓 `scripts/vendor_impl.ps1` 管理；要改去主仓母版，否则 `.vendor/impl.lock` 校验会红

## 历史清理

- **2026-12-15（治理轮）**：`inc/` 扁平化进本目录；自研 `wd_sha256.{h,c}` **删除**
  （换成 `sha256.*` vendor 内核 + `aicu_seal_chain_hash` 链式入口，字节等价有 golden 对拍）。
- **2026-12-15**：5 个 0 字节占位文件删除（`baseline_gradient_fit.h`、`dynamic_damping_ctrl.h`、
  `impedance_adjust.c`、`main.c`、旧 `src/README.md`）。理由：**占位文件不传递任何信息**。
- 更早已删除：`math_derivatrive_calc.h`、`threahold_integral_alarm.h`（拼写错误，功能被 `wd_physic.h` 取代）。
