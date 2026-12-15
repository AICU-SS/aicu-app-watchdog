# watchdog 文档入口

本目录是 **aicu-app-watchdog**（医疗看护域 ESP32-C6 生命体征记录设备 + firmware 判决核）所有参考文档的权威集中地。

参考 `aicu-app-cane` / `aicu-app-tomato` 的**三层截断**模式：物理层（硬件事实）/ 判决层（规约与算法）/ 产品层（定位与使用）。
**分层判据是「改动会不会迫使代码跟着改」**——会迫使的进 🔵 / 🟠，不会的进 🟣。

## 🔵 物理层（CONTROL：改此章 = 必须同步改 fw）

| 文件 | 内容 | 改动需同步 |
|---|---|---|
| [01-硬件规格与协议.md](🔵-physical/01-硬件规格与协议.md) | **数据源唯一基准**：为什么不用现成手环、参考 BOM、GATT 契约（HRS `0x180D` + PLX `0x1822`）、字节布局与 SFLOAT 编解码、采样节律、bench 七项检查单、未决项 | `fw/src/ble_parse.c`、`fw/src/ble_spo2.c`、`fw/rcc14dog/*.ino` |
| [02-模拟器说明书.md](🔵-physical/02-模拟器说明书.md) | **PC C 模拟器 + HTML 模拟器**：2478 断言 / 508 断言 / 编译命令 / 数据喂入方式 / 能模拟 vs 不能模拟的边界 | fw C 源码 / html core/*.js |
| [pinout-C6.json](🔵-physical/pinout-C6.json) | **L2 pinout 数据** — watchdog BLE Central 零 GPIO（只有调试串口 + LED）| `fw/tools/check_l2.py` 静态校验 |

### 静态校验器（fw/tools/）

| 脚本 | 扫描目标 | 用途 |
|---|---|---|
| `check_l3.py` | `fw/src` 目录 | L3 零平台依赖检查（硬平台头文件/函数/反向依赖） |
| `check_l2.py` | `pinout-*.json` | L2 pinout 规则检查（strapping/flash/重叠/控制器数）|

运行：`python fw/tools/check_l3.py fw/src` / `python fw/tools/check_l2.py doc/🔵-physical/pinout-C6.json`

知识教案：[E12-L2-L3静态校验器设计规范](../../aicu-ss/knowledge/E-案例与实测数据/E12-L2-L3静态校验器设计规范.md)

## 🟠 判决层（CONTROL：改此章 = 必须同步改 fw）

| 文件 | 内容 | 改动需同步 |
|---|---|---|
| [01-开发计划.md](🟠-decision/01-开发计划.md) | **执行主线**：S0–S4 阶段划分、模块清单、验收标准、占位规范、关键设计约束（原 8 条 + 新增 4 条）、S1 新增需求 N1–N6 | 全 `fw/src/*` 的阶段归属 |
| [02-数学模型.md](🟠-decision/02-数学模型.md) | 判决核数学流程（心率一阶/二阶导数 → RC 积分累积 → 动态阈值 → 0/1/2 判决） | `fw/src/wd_physic.c` |
| [03-见证链架构.md](🟠-decision/03-见证链架构.md) | **战略层主线**：两层抽象、见证内核三层、升级阶梯与双态、四域适配、算力归因、经济模型与支付方、架构约束复核 | `fw/src/wd_chain.c`、`wd_dwregion.c`、`wd_anchor.c`、`wd_vbus.c` |
| [04-证据链规格.md](🟠-decision/04-证据链规格.md) | 外部实证依据汇编（A 精度 / B 司法采信 / C AEB 责任与 EDR / D 护理机器人制度 / E 交通预案 / F 农机 / G 医保长护险 / H 词元算电）——引用外部结论以此为准 | 不改代码，只作论证依据 |

## 🟣 产品层

| 文件 | 内容 |
|---|---|
| [01-项目定位.md](🟣-产品/01-项目定位.md) | **先看这个**：本仓为什么在 AICU 组织里、取舍代价、架构匹配度评估（11 项逐条打分） |

## 📁 历史参考（已移出本仓）

- 2026-12-15：`数据源选型沿革-2026-10-18.md`（华为手环 9 选型过程稿，已降级）移至主仓外部归档 `e:\code\AICU-SS\_archive\watchdog-history\_archive-doc\`。
- 本目录暂无 `_reference/`：该 app 没有需要随仓跟踪的历史锚点（旧过程稿一律进外部归档，见上）。

## 🔗 阅读顺序

1. [项目定位](🟣-产品/01-项目定位.md)——本仓在 AICU 组织中的角色（宪法示例出处）
2. [见证链架构](🟠-decision/03-见证链架构.md)——战略层：架构是什么、为什么成立、往哪去
3. [证据链规格](🟠-decision/04-证据链规格.md)——方案里每个外部断言的事实依据
4. [硬件规格与协议](🔵-physical/01-硬件规格与协议.md)——数据源契约：怎么接、字段怎么解、边界在哪
5. [开发计划](🟠-decision/01-开发计划.md) §0 目标与边界 / §1 阶段划分 / §4 关键设计约束
6. 实现前读开发计划 §3 占位规范

## 上游依据

本仓的开发计划依据主仓 `aicu-ss` 的架构审评结果制定：

- `aicu-ss/doc/A01-AI具身设计路线-收敛版.md` §12–§19（§19 原型落地方案为本仓直接依据）
- `aicu-ss/doc/A09-Watchdog4heart-BT仓库核查.md` —— 本仓既有代码的核查结果

> 开发计划「§4 关键设计约束」现为 **12 条硬约束**（原 8 条 + 2026-10-18 复核新增 4 条），违反会导致见证链失效。

## 代码侧导航

| 位置 | 内容 |
|---|---|
| `fw/README.md` | 固件模块状态表、构建与测试命令、vendor 纪律、技术债 |
| `fw/TASKS.md` | 固件层任务登记（与本仓根 `TASKS.md` §0 互为登记区） |
| `html/README.md` | Web 调试台（core / web / tests 三层） |
| 本仓根 `TASKS.md` | 任务与交互状态**唯一**管理入口 |
