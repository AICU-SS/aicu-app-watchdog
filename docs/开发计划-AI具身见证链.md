# Watchdog4heart-BT 开发计划：AI 具身见证链（S1/S2 原型）

- **状态**：S0 已执行（2026-10-18）——判决核 / HRM 规范解析 / 可信时间三个模块已实现，
  x86 测试 **295 断言全过、零警告**；BLE 客户端连接路径待华为手环 9 到货 bench 验证。
  S1-S3 见证链模块仍为占位阶段。
- **日期**：2026-10-18
- **上游依据**：`aicu-ss/doc/AICU-SS-AI具身设计路线-收敛版-2026-10-18.md` §12–§19
- **原型方案**：§19 —— 虚拟 bus + 固定指针直写（**TF 卡 + MMC + ESP32 + 传感器**）
- **本仓定位**：AICU-SS 架构标准的**参考实现**；当前阶段是 **S1/S2 原型落点**

---

## 0. 目标与边界

### 要验证什么

**只验证语义层**——直写、封印、链式哈希、偏移/原始双视图。**不验证物理隔离。**

| 层 | 本阶段 | 说明 |
|---|---|---|
| 语义层（直写/封印/链式哈希/双视图） | ✅ **做** | 这是真正的差异化 |
| 虚拟 bus（固定指针 + 日志结构） | ✅ **做** | 跑在普通硬件上 |
| 物理 bus（Egress Node 固件锁死 / CXL） | ❌ **后置** | 量产阶段才做 |

### 明确不做

- ❌ 不申请医疗器械注册证
- ❌ 不宣称医疗用途（诊断/预警/治疗）——见 AICU-SS 收敛版 §8.6 宣称词表
- ❌ 不实现 OTA（原型阶段；且按 §14.1，"不可更改"要求应用层不含 OTA）
- ❌ 不做 SS 硬件（RC 膜电位电路）——本仓用 ESP32 模拟判决

### 硬件 BOM（§19）

| 元件 | 说明 |
|---|---|
| **ESP32** | 自带 SD/MMC 主机控制器（SD 卡 4-bit 模式）与 SPI 模式 |
| **TF / microSD 卡** | 日志结构记录主体（NAND，不可靠但大容量） |
| **传感器** | PPG / 心率模块（或沿用 BLE 心率带） |
| **+ FRAM/MRAM 锚点** | **几 KB**，存写指针 + 链式哈希最新值（§19.3 关键补丁） |

---

## 1. 阶段划分

### S0 · 归一（前置，¥0）—— ✅ 已执行（2026-10-18）

把既有代码整理到可承载见证链的状态。

| # | 任务 | 状态 | 落地 |
|---|---|---|---|
| S0-1 | **PhysicField 迁入** | ✅ 完成 | `algorithm/physical_algorithm.{h,c}` → `firmware/inc/wd_physic.h` + `src/wd_physic.c`（判决核；`wd_physic_*` API，params 结构体参数化）。同时删除被其取代的 3 对历史冗余占位（`math_derivatrive_calc.h`/`discrete_derivative.c`、`threahold_integral_alarm.h`/`time_integral_accum.c`、`alarm_trigger_logic.c`） |
| S0-2 | **修：猜字节心率解析** | ✅ 完成（待 bench） | `firmware/inc/ble_heart_data.h` + `src/ble_parse.c`：按 Bluetooth SIG HRS 规范解析 0x2A37（flags 位定宽度/接触/EE/RR，截断畸形一律拒绝）；`.ino` 的 scanner+猜字节路径整体废弃，改为 GATT 客户端（扫描→连接→订阅 0x2A37 通知）。含「猜字节回归」测试用例 |
| S0-3 | **修：断网夜间判定失效** | ✅ 完成 | `firmware/inc/wd_time.h` + `src/wd_time.c`：NTP 同步后按经过时间外推（毫秒回绕安全），12h 外推上限；**时间不可信 → 保持待命（armed）+ 记录打 time_untrusted 标记**（漏检致命 > chatter 可容忍），不再用假小时 |
| S0-4 | **修：报警不解除** | ✅ 完成 | 判决核新增确定性解除：持续低于阈值 10 帧 → 积分清零、等级归零（实测轨迹：帧 19 integral=32.81 仍 level 2 → 帧 25 解除）；`.ino` 的 latch 改为「判决核 NORMAL 即解除」，5 分钟超时降为兜底 |
| S0-5 | **修：验证报告与代码不符** | ✅ 完成 | `x86-emu/algorithm_verification.md` 重写：函数标注实际行号、轨迹表换成真实运行输出、Python 镜像（`test_algorithm.py`）与重复的 `algorithm/main_test.c` 删除，C 测试套件为唯一权威 |
| S0-6 | **数据源选型** | ✅ 已核实（待 bench） | 见下方「数据源选型」小节 |

**验收对照**：三个缺陷各有对应测试用例（test_s0.c 295 断言）✅；验证报告每一项都能在代码中定位到实际函数 ✅。
**遗留**：BLE 客户端连接路径无 ESP32 工具链/手环，未经 bench 验证——纯逻辑已由 x86 覆盖，射频路径待硬件。

#### 数据源选型（S0-6，2026-10-18 核实）

| 候选 | 结论 | 依据 |
|---|---|---|
| 小米手环（Mi Smart Band 5） | ❌ **不广播心率** | 实测广播中无心率值（经常为空 N/A）；BLE 心率服务需建立连接，手环通常只接受已配对手机 → scanner 路线放弃 |
| **华为手环 9** | ✅ **支持「心率广播」** | 华为官方支持页 + 兼容性清单：设备端「设置 > 心率广播」，标准蓝牙心率规范（HRS 0x180D / 0x2A37），**三方设备搜索并建立连接后**接收心率数值通知（GATT，非无连接广播）；单连接设备（开启后断开与运动健康 App 的连接）；需手动开启 |

详细核实过程与来源：`docs/心率广播数据源核实-2026-10-18.md`。
**bench 待验证项**：实际连接稳定性、夜间连续通知频率、断连重连行为、广播名匹配。

### S1 · 见证（核心）

建立"封印 + 不可篡改记录"。

| # | 任务 | 模块 |
|---|---|---|
| S1-1 | **链式哈希**：`h_n = H(h_{n-1} ‖ record_n)` | `wd_chain` |
| S1-2 | **直写持久化区**：日志结构追加写 + 持久化写指针 | `wd_dwregion` |
| S1-3 | **锚点**：写指针 + 链式哈希最新值，存于 FRAM/MRAM，写入原子 | `wd_anchor` |
| S1-4 | **虚拟总线**：固定指针直写的抽象层 | `wd_vbus` |

**验收（硬指标）**：

- 连续写入 N 条后断电，**重启后链式哈希校验通过**
- 人为篡改 TF 卡中间任意一条记录 → **校验必定失败**（检出率 100%）
- 人为损坏**最后一条** → 锚点检出，且能回溯到上一个有效状态（判为污染，非篡改）
- 写指针更新必须是原子的：模拟"写到一半断电"，不得出现指针指向半条记录

### S2 · 契约与视图

| # | 任务 | 模块 |
|---|---|---|
| S2-1 | **阈值契约**：阈值 + 版本号 + 签名（对齐 GB 44496「版本号读取」） | `wd_contract` |
| S2-2 | **偏移/原始双视图**：OS 侧只读偏移视图；取证/年检读原始视图 | `wd_view` |

**验收**：

- 每条记录可回答：当时生效的**阈值版本**是多少
- 同一份数据，OS 侧 API 返回偏移值，**无法反推原始值**（base 不可达）
- 取证接口返回原始值

### S3 · 服务口

| # | 任务 | 模块 |
|---|---|---|
| S3-1 | **取证口 = 年检口**（同一入口复用） | `wd_svcport` |
| S3-2 | **写入 append-only**：追加允许，修改禁止 | `wd_svcport` |
| S3-3 | **挑战响应分权**：取证方只读令牌 / 年检机构年检令牌 | `wd_svcport` |

**验收**：以只读令牌尝试写入 → 拒绝；以年检令牌写入 → 只能追加，不能修改既有记录。

### S4 · 物理化（后置，不在本批次）

- Egress Node 固件锁死（Secure Boot V2 + `JTAG_DISABLE` + `UART_DOWNLOAD_DIS` + 无 OTA）
- 迁移到 CXL 通道（§18.6）
- **与联网模块拆成两个芯片**（§14.2 矛盾 E）

---

## 2. 模块清单与状态

| 模块 | 头文件 | 实现 | 阶段 | 状态 |
|---|---|---|---|---|
| 判决核（原 PhysicField） | `firmware/inc/wd_physic.h` | `firmware/src/wd_physic.c` | S0-1/4 | ✅ 已实现 + 测试 |
| BLE HRM 解析 | `firmware/inc/ble_heart_data.h` | `firmware/src/ble_parse.c` | S0-2 | ✅ 已实现 + 测试 |
| 可信时间与夜间窗口 | `firmware/inc/wd_time.h` | `firmware/src/wd_time.c` | S0-3 | ✅ 已实现 + 测试 |
| 链式哈希 | `firmware/inc/wd_chain.h` | `firmware/src/wd_chain.c` | S1 | ⚪ 占位 |
| 直写持久化区 | `firmware/inc/wd_dwregion.h` | `firmware/src/wd_dwregion.c` | S1 | ⚪ 占位 |
| 锚点 | `firmware/inc/wd_anchor.h` | `firmware/src/wd_anchor.c` | S1 | ⚪ 占位 |
| 虚拟总线 | `firmware/inc/wd_vbus.h` | `firmware/src/wd_vbus.c` | S1 | ⚪ 占位 |
| 阈值契约 | `firmware/inc/wd_contract.h` | `firmware/src/wd_contract.c` | S2 | ⚪ 占位 |
| 双视图 | `firmware/inc/wd_view.h` | `firmware/src/wd_view.c` | S2 | ⚪ 占位 |
| 服务口 | `firmware/inc/wd_svcport.h` | `firmware/src/wd_svcport.c` | S3 | ⚪ 占位 |

> S0 重组：原「离散微分 / 时间积分 / 报警判决」三对历史占位（含拼写错误文件名）已删除——
> 其功能由判决核 `wd_physic` 统一承担；保留 4 个 0 字节占位（`baseline_gradient_fit`、
> `dynamic_damping_ctrl`、`impedance_adjust`、`main`）属后续阶段。详见 `firmware/README.md`。

---

## 3. 占位规范（重要）

占位**不是空实现**。所有未实现函数必须遵守：

1. **返回 `WD_ERR_NOT_IMPLEMENTED`**，不得返回 `WD_OK`（避免"假成功"）
2. **不得有空函数体**（`{}` 会被误认为可用）
3. 每个文件带**文件头注释**：模块职责、对应阶段、依赖、上游依据章节
4. 头文件用 **include guard**，并声明 C 链接（`extern "C"`）以便 C++ (.ino) 调用

```c
/* 正确示例 */
wd_status_t wd_chain_append(wd_chain_t *ctx, const void *rec, size_t len)
{
    (void)ctx; (void)rec; (void)len;   /* 未实现，显式消参 */
    return WD_ERR_NOT_IMPLEMENTED;     /* 绝不可返回 WD_OK */
}
```

---

## 4. 关键设计约束（来自上游审评，勿违反）

| # | 约束 | 出处 |
|---|---|---|
| 1 | **写入必须 append-only**：追加=污染（可检测），修改=篡改（不可检测） | §14.4 |
| 2 | **"模拟直写"= 日志结构 + 原子写指针**（NAND 不能覆写） | §19.2 |
| 3 | **NAND 不能覆写，与 append-only 同向**——介质缺陷正是要的安全性质 | §19.2 |
| 4 | **必须有锚点**（FRAM/MRAM，几 KB），否则 TF 卡掉电会断链 | §19.3 |
| 5 | **不叫"模拟内存"**，叫「直写持久化区 / B 区」——避免诱导 Optane memory mode 死因 | §19.1 |
| 6 | **base（偏移变换基准）必须 OS 不可达**，否则 offset+base=raw，双视图失效 | §16.3 问题 B |
| 7 | **判决下沉**：OS 只拿"是否触发"的结果，不拿原始值 | §16.3 问题 A |
| 8 | **对外宣称「防伪造+防篡改」，不宣称"防劫持"** | §13.4 |

---

## 5. 与 AICU-SS 主仓的关系

- 本仓是**参考实现**（EXAMPLE），**不是宪法**（`specs/` 在主仓，红线 #1 不动）
- 本仓验证成功的语义，未来才考虑上升为主仓标准
- 主仓的 `firmware/ss-balance-v1/` 是天平异常检测；本仓是心率看门狗——**两个应用锚**

---

## 6. 现状备注（2026-10-18 S0 后）

- `firmware/` 的 S0 三模块（`wd_physic` / `ble_heart_data+ble_parse` / `wd_time`）**已实现**，
  x86 测试 295 断言全过（`x86-emu/test_s0.c`），固件整体 `gcc -fsyntax-only` 零警告。
- `esp32c6/rcc14dog/rcc14dog.ino` 已重写：调用上述三个模块；BLE 路径为 GATT 客户端
  （连接 + 订阅 0x2A37 通知）。⚠️ 未经 bench 验证（无 ESP32 工具链/手环），
  待华为手环 9 到货首验；上板构建须把 `firmware/src/*.c` 一并编入（见 `firmware/README.md`）。
- S1-S3 见证链模块（`wd_chain` 等 7 个）仍为占位，按「§3 占位规范」实现。
- 历史 0 字节占位只剩 4 个（`baseline_gradient_fit.h`、`dynamic_damping_ctrl.h`、
  `impedance_adjust.c`、`main.c`），属后续阶段，有意留白。

---

*本计划依据 `aicu-ss/doc/AICU-SS-AI具身设计路线-收敛版-2026-10-18.md`（§12 制度审评、§13–§19 架构审评）制定。变更本计划前请先确认上游文档未冲突。*
