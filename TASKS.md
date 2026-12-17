# TASKS — 任务交互文档（aicu-app-watchdog）🔄 已解除归档（2026-12-15）

> 用途：本仓任务与交互状态的**唯一管理入口**。任何会话/协作者（含 AI）开工前先读本文件；状态变化必须回写本文件。
> 立档：2026-10-20（组织级并行纪律落地轮）。上游依据：`../AGENTS.md`、`../CONSTRAINTS.md`、
> 主仓《A01-AI具身设计路线-收敛版.md》、本仓 `doc/🟠-decision/01-开发计划.md`。

## 0. 进行中（并行互斥登记区）

> **开工前必读** —— 组织级约束见 `../CONSTRAINTS.md` §4.3。
> 本组织是「单人开发者 + 多个 AI 助手」模式，多个 AI 可能被同时派到本仓。
>
> - **开工前**：在下方登记一行
> - **收工后**：把条目移到完成记录，清空本区
> - **撞车**：若已有他人条目且涉及**相同文件** → **停手，报告用户请求仲裁，不得抢改**
> - **不撞车**（不同文件）：允许并行，但登记必须写明文件清单以便判重

登记格式：

```
- [进行中] <AI 标识/会话> · <YYYY-MM-DD> · <目标文件清单> · <一句话目标>
```

**当前：**

```
- [已完成 2026-12-15] 豆包AI/治理轮 · 2026-12-15 · doc/**(三层截断) + fw/**(inc→src 扁平、specs/seal/bus vendor、Makefile、tests/) + html/**(core+web+tests) + README/TASKS · 按《App 仓治理执行方案》做四阶段治理（doc 分层 → 固件解耦 → HTML 前端 → 收尾）——四阶段全部落地，见 §6
```

---

## 1. 本仓定位（一句话）

AICU-SS **第一应用锚**（2026-12-14 归档 → 2026-12-15 解除归档）：医疗看护域的 ESP32-C6 生命体征记录设备 + firmware 判决核。参考实现，不定义标准。当前数据源为**自制 DIY 生命体征设备**（标准 BLE HRS `0x180D` + PLX `0x1822`），不再使用现成手环。

## 2. 当前状态

| 项 | 状态 | 证据 |
|---|---|---|
| S0 判决核 / HRM 规范解析 / 可信时间 | ✅ 已落地 | 提交 `4cfff7d`：x86 测试 **295 断言全过**；`fw/src/wd_physic.c`、`ble_parse.c`、`wd_time.c` |
| 战略层定稿 + 架构约束复核 | ✅ 已落地 | 提交 `238cf13`：方案阐述 + 证据链汇编，架构约束复核新增 4 条，S1 扩充 N1–N6 |
| PLX 血氧解析（DIY 数据源） | ✅ 已落地（2026-12-15） | `fw/src/ble_spo2.c` + `fw/tests/test_spo2.c`：**51 断言全过**；`.ino` 已订阅 `0x2A5E` 并在 STATUS 输出血氧三态 |
| 固件层解耦（2026-12-15 治理轮） | ✅ 已落地 | `inc/` 扁平化进 `fw/src/`；主仓 `impl/`+`specs/` 抄本 8 个 + `.vendor/impl.lock`（`verify` → `VERIFY OK (29 mappings)`）；自研 `wd_sha256` 删除、链内核换 `aicu_seal_chain_hash`（golden 对拍 35 断言）；新增 `wd_anchor_backend`（锚点契约适配，54 断言）+ `wd_bus_endpoint`（bridge 层，50 断言）；`fw/Makefile` 统一构建；新增 `wd_notify_port`（通知投递重试，78 断言）；2026-12-15 **Phase 4 渠道→量纲匹配**（`wd_physic_match_source` + `wd_physic_set_ambient` + 组合升级，新增 31 断言）。**全量 2478 断言全绿**，见 §6 |
| HTML 调试台（2026-12-15 治理轮） | ✅ 已落地 | `html/{core,web,tests}` 全量重建为**真状态机**（硬编码 fw 政策，非随机 mock）：判决核 / 升级阶梯 / 会话发射政策 / 指令面四层可观察；**652 断言 11 套件全绿**（含 fw 头文件逐值对拍、真 HTTP E2E、页面接线静态校验、通知投递、写权仲裁 48、**bus-client 26 / witness-chain 57 直接测试**）——2026-12-15 Phase 1 扩 SOURCE 渠道分区枚举，schema.js PROVENANCE 新增 source 对拍门禁；2026-12-16 加写权仲裁（W2 租约）；2026-12-16 补 bus-client / witness-chain 直接测试 |
| 见证链骨架 | 🟡 S1-1~S1-4 + N1/N2/N3 + S1 集成收口已实现，S2/S3 占位 | 提交 `6129eda`（CRC-32 + 锚点双槽）+ `496c4bb`（直写持久化区，掉电矩阵）+ `b3a6807`（虚拟总线）+ `2fba329`（N1 升级阶梯）+ `675be11`（N2 移交数据包）+ `a05089f`（帧线格式显式化）+ `ced63f9`（wd_session 见证会话）+ `0a2270b`（.ino 接线）：见证链侧测试 **1758 断言全过** + 19 项反向验证；`wd_contract.c`/`wd_view.c`/`wd_svcport.c` 仍占位 |
| 占位规范遵守情况 | ✅ 符合 | 占位返回 `WD_ERR_NOT_IMPLEMENTED`，禁 `WD_OK`、禁空函数体（见各文件头注释） |
| 对齐宪法版本 | ✅ **已声明（v0.9）** | README 顶部「对齐声明」块：宪法 v0.9（tag `v0.9`=`d281ac2`）+ 对齐层级（第一应用锚·医疗看护域参考实现）+ 技术债清单 TD-1~TD-7（A1，2026-10-22） |

## 3. 任务清单

| # | 任务 | 负责 | 状态 | 验收标准 |
|---|---|---|---|---|
| A1 | README 顶部补「对齐宪法版本 + 对齐层级」声明 | 待派 | ✅ 已完成 | 格式见 `../CONSTRAINTS.md` §6.2——已落地：对齐 v0.9 + 层级（第一应用锚）+ TD-1~TD-7 技术债清单 |
| A2 | S1-1 链式哈希实现 | 待派 | ✅ 已完成 | **必须先跑主仓 KAT**（见 §4 第 8 条）——已跑，12/12 通过；x86 测试 44 断言全过；replay 双校验（断链字段 + 封印）均有反向验证 |
| A3 | 其余 S1 占位模块填充（N1–N6） | 待派 | 📦 归档冻结（N4 硬件 bench 未做，不再在本仓推进） | S1-2/3/4 + N1 + N2 + N3 + **S1 集成收口（wd_session + .ino 接线）**已实现（提交 `6129eda` CRC-32+锚点 / `496c4bb` dwregion / `b3a6807` vbus / `6ecec0b` N3 / `2fba329` N1 / `675be11` N2 / `a05089f` 帧线显式化 / `ced63f9` wd_session / `0a2270b` .ino，均见 §6；见证链侧 1758 断言全过 + 19 项反向验证）；N4 卡硬件、N5/N6 属 S3，不在本批 |

## 4. 交互协议

1. **状态唯一来源**：本文件。状态变化必须回写并提交，不得只在对话里说。
2. **验证回报**：任何"跑通/通过"必须附命令与输出摘要。
3. **不越界**：本仓不定义标准（标准在主仓 specs/）；架构级问题上交主仓线二拍板。
4. **占位规范**：未实现一律 `WD_ERR_NOT_IMPLEMENTED`，禁 `WD_OK`、禁空函数体；占位必须能编译。
5. **并行互斥**：开工前登记 §0，撞车停手交用户仲裁（`../CONSTRAINTS.md` §4.3）。
6. **回灌纪律**：新增 `.c`/`.h`/测试文件，同一提交内必须更新本文件与 README（§4.4）。
7. **提交规范**：commit message 用中文、`类型: 描述` 格式（feat/fix/doc/chore）。
8. 🔑 **密码学原语必须先自证**：实现 SHA-256 时，**不得凭记忆写初始常量**。
   实现完成后必须跑主仓黄金测试向量 `../aicu-ss/specs/kat/sha256-v1.txt`，
   全部通过后在 README 声明「已通过 SHA-256 KAT v1」。
   该 KAT 含 55/56/63/64/65/119/120 字节**分块边界**向量——
   只跑 `""` 和 `"abc"` 就宣称"已验证"的一律不算通过。

## 5. 风险与备忘

- **KAT 时机正好**：本仓 `wd_chain.c` 截至立档时仍为占位，SHA-256 尚未实现。
  主仓 KAT v1 于实现前发布，属于未雨绸缪而非亡羊补牢——请务必在实现时就用上。
  **（2026-10-22 已应验）**：S1-1 实现当日即跑 KAT v1 十二向量全过，未凭记忆写常量。
- **跨仓参考姿势**：对齐见证链时参考 cane-sdk 的**设计思路与决策**
  （`cane-sdk/doc/08-见证链适配与路线.md`），**不得** include 或链接其代码（CONSTRAINTS §一.1、§三）。
- **宣称红线**：对外只讲「防伪造 + 防篡改」，绝不宣称「防劫持」；"监测心率"一类表述已踩线，见主仓收敛版 §8.2/§8.6。
- **移交包验证边界（N2，2026-10-22 记账）**：包内验证（封印双锚 + 全帧区
  重放 + 帧尾 CRC）证明「包自洽」；对「改 payload + 同步重算 self_hash +
  同步封印 + 同步头 CRC + 同步帧 CRC」的全同步重构攻击，包内无法分辨——
  **包自洽 ≠ 与链上位一致**。后者需锚点对拍/设备签名（S3 wd_svcport / N6
  授权结构），不在 N2 范围。已配「全同步差一步」用例锁定当前能力面
  （只忘帧 CRC → 精确红）。
- **帧头无自校验（既有事实）**：帧头的 seq/ts/magic/len 不进 self_hash
  也不进帧 CRC（CRC 只覆盖 payload）——改帧头 ts 无任何层兜底。判决核
  侧 ts 的可信度由记录层 clock_trust 三态表达（TD-3），链上 ts 本身按
  「仅供参考」口径。若要 ts 入链保护属 TD 新项，待拍板。
- **SD/FAT 介质路径技术债（S1 集成收口，2026-10-23 记账）**：`.ino` 见证链
  走 SD_MMC 单文件。erase 只能写 0xFF 模式（FAT 无块擦除，且扫描恢复把
  0xFF 当写前沿——新建文件必须预填，否则被误判「坏 magic 写一半」）；
  随机 offset 写必须 `"r+"` 打开（`FILE_WRITE` 带 `O_APPEND` 会把帧区
  顺序写全部赶到文件尾）；掉电半落盘窗口比裸分区大（锚点双槽 + 扫描
  恢复兜底「可检测污染」，perceived-written-but-not 窗口更大）；容量
  64KB ≈ 430 样本 @1Hz。产品级应换 raw 分区或掉电安全 FS。明细见
  `fw/README.md`「技术债：SD_MMC/FAT 介质路径」。
- **会话层 pending 守卫的覆盖边界（2026-10-23 记账）**：删 `wd_session`
  的 pending 守卫不变红——下层 `wd_esc_ack_build` 拒 `notify_seq==0`
  （「配对键 0 = 无所指」）掩盖了变异，两层守卫在当前线格式下不可区分。
  诚实记账为覆盖边界，未伪造测试；若要分开锁定需改线格式语义。
- **流程教训两则（2026-10-23）**：① 头注释里文档化的构建命令必须真跑——
  `test_s1_crc_anchor` 的构建命令自出生（`6129eda`）就漏列 `wd_chain.c`/
  `wd_sha256.c`（`fake_media.h` 收集回调经 `wd_chain_verify` 复核），
  文档化命令从来链接不过，本轮全量回归才现形；② 零长 NULL 指针也是 UB——
  `memcpy(dst, NULL, 0)` 被 UBSan 实锤（`wd_sha256` update 残留块分支），
  只跑普通构建发现不了，ASan/UBSan 双跑是刚需。

## 6. 完成记录

- **2026-12-16（§0 残留条目归并；2026-12-17 清账）**：**03 号规约立档 + 写权仲裁落地**。两条 §0「进行中」条目经 `git log`/`git show` 核对已在历史提交完成，归并如下：
  - **规约文档**（commit `195c628`）：`doc/🔵-physical/03-资源占用与共享-规约.md` 立档（一设备多前端 / BLE 单连接槽位 / 资源三分类 / 写权三档 + 写权入链），`doc/README.md` 补索引行；该提交未动引脚 / GATT / `fw/` / `html/` 代码（仅 TASKS.md、doc/README.md、规约.md 三个文件）。
  - **写权仲裁代码**（commit `72f2563`）：`html/core/write-arbiter.js` W2 租约落地 + 调试台面板 + `test_write_arbiter.js`，政策与断言口径详记见本条下方「写权仲裁从文档变代码」段；后续 L3 外部链接 / 跨仓路径 / `fw/inc` 扁平化提示修正在 `153e91e`。
- **2026-12-16**：**核心模块直接测试补面（bus-client / witness-chain），core 源码零改动**。
  此前 `html/core/bus-client.js` 与 `html/core/witness-chain.js` 只有经 fsm / mock-bus 的**间接**覆盖，
  本轮各补一个直接套件并接入 `tests/run_all.js`：
  - `tests/test_witness_chain.js`（**57 断言**）：`createChain` 默认口径与 opts 透传；`seal` 正常路径
    （seq 单调、record 带 seq/hash=null/prevHash=null、字段保留）与 read_only / init_error 拒写（状态零改动、
    透出原错误码）；`sync` 提交点（`persistedThroughSeq` 只在 sync 后前进，未提交帧不持久化）及其两条拒写面；
    `reclaim` 内容清空 / 序号不回退 / 降级自愈 / upto<seq 拒 / init_error 拒；`counts` 四类计数
    （ACK = NOTIFY 带 `NOTIFY_FLAG_ACK`）、空链全 0、counts 不 mutate 链。
  - `tests/test_bus_client.js`（**26 断言**）：`MockBusClient.cmd` 委托 `bus.handle`（PING/拒绝面/空行
    返回码与文案不吞、log 留痕）、`sample` 委托 `feedSample` 推进会话；`HttpBusClient` 剥尾部斜杠、
    POST `/api/cmd` 与 `/api/sample`、请求体带 line / 合并 opts、响应归一化（包内无 ret → ret 落回 HTTP
    status；无 json → json 取整包）、空 base 走相对路径；node 侧 `module.exports` 双类出口。
  **断言数**：前端 569 → **652**（+`test_witness_chain.js` 57、+`test_bus_client.js` 26；
  9 → **11 套件**）。`fw/` 零改动；未触碰任何 core 源码。
- **2026-12-16**：**写权仲裁从文档变代码（W2 租约）+ 写权用户可见**。
  03 号规约 §5 把「写权 W1/W2 仲裁器」列为 ⬜（tomato 有、本仓没有）。本轮按同一判据
  在本仓**自己实现**（不跨仓 `require`，`CONSTRAINTS.md` §一.1）：
  `html/core/write-arbiter.js`——持有者 `NONE/REMOTE/LOCAL/SAFETY`（优先级递增）、
  租约默认 30s（断链察觉级）、**同级不回抢**（两台手机不许同时写：BLE 只有一个槽位）、
  **token 换代**（被抢/过期即刻作废，旧 token 写入一律 `STALE_TOKEN` —— 这就是
  「覆盖 ≠ 成功」的代码形态）、惰性过期且 `EXPIRE` 只发一次、过期后拿旧 token 交还
  也拒（不许替下一个人交权）、非法 holder/租约一律 `ERR_INVALID_ARG` 不放行。
  **刻意不写链**：现有记录类型只有 ALARM/NOTIFY/TELEMETRY（`wd_record.h`），写权事件
  要入链需固件先加记录类型——那属链格式变更，不在前端擅自假装（进 §5 遗留）。
  **调试台**：`index.html` 加写权面板（持有者/客户端/token/租约剩余 + 七个动作按钮），
  `app.js` 接 `WdWriteArbiter`，被抢后旧 token 试写**当场红字**，让「写权是安全属性」
  肉眼可验而不是只在文档里成立。
  **断言数**：前端 508 → **569**（+`test_write_arbiter.js` 48；`test_page.js` 74 → 86，
  9 套件）。固件侧零改动（未碰 `fw/`），`testrun` 基线不变。
- **2026-12-15**：**通知真实送达（补 P1 缺口：发送 → 回执 → ACK 入链）**。
  通道按用户拍板＝**本机/局域网 webhook**。
  **固件侧**：新增 `fw/src/wd_notify_port.{h,c}`——零平台依赖的投递端口，只做
  「把一条已入链的通知投出去」的重试状态机（`IDLE/SENDING/DELIVERED/FAILED`，
  3 次 / 退避 `backoff×2^(attempts-1)`＝200/400ms / 参数拒载 / 终态幂等 /
  `send==NULL` 判 FAILED 且记 `INVALID_ARG`）。**刻意不入链、不产生 ACK**：
  状态枚举里没有应答态（测试 N7 显式断言），真 HTTP/BLE 由 `wd_notify_send_fn` 回调注入。
  `fw/tests/test_notify_port.c` **78 断言**，Makefile 加目标并进 `TESTALL`/`testrun`。
  **调试台侧**：`html/core/notify-sender.js`（`NotifySender` + `HttpWebhookTransport` +
  `FakeTransport`，与 C 侧同政策；**结构上没有 session 引用 → 不可能产生 ACK**）；
  `serve.js` 加 `POST /api/webhook`（回 `{ok,notify_seq}`，**绝不自动 ACK**）、
  `POST /api/sink-mode`、`GET /api/deliveries`、`POST /api/inbox/ack`（家属确认＝真 ACK）、
  `POST /api/degrade`；`app.js` 改为**薄客户端**（页面不再自建会话，状态机/链/收件端都在
  node 侧同一份 stack 里，seq 与 pending 只有一套口径）；`index.html` 加投递面板。
  **实测抓到的真 bug**：`sinkMode` 曾塞进 `newStack()`，点「重置会话」会把「收件端故障」
  悄悄改回「可用」→ 失败路径演示不出来。已把收件端提为模块级（网关是与会话无关的实体），
  并加 e2e `E8` 锁定。
  **断言数**：固件 2369 → **2447**（+`test_notify_port` 78，15 个程序）；
  前端 423 → **507**（新增 `test_notify_sender.js` 51；`e2e_http_test.js` 26 → 52，8 套件）。
  **真浏览器实跑（内置浏览器，端口 3914）**：跑一段波形 → `NOTIFY L2 seq=22` 入链后
  `投递送达（试 1 次，2xx）`、`/api/deliveries` 记 `收下 200 seq=22 L2 ch=7`、
  `pending_notify_seq` 仍为 22（**200 ≠ 应答**）；点「家属确认」→ ACK 入链 `seq=25`、
  `ack#22` 配对、pending 归零、`ACK 1`。把收件端设为故障后同一波形 →
  `投递失败（试 3 次，最后错误 500）`，三次 500 全部留痕、pending 保持 22。
- **2026-12-15**：**四阶段治理轮 · 阶段3（HTML 调试台）+ 阶段4（收尾）**。
  html/ 从零重建为 **A 型（硬编码真实状态机）**：`core/schema.js`（枚举逐字抄 fw 头文件，
  带 PROVENANCE）、`core/watchdog-physic.js`（判决核逐行对照 wd_physic.c）、
  `core/watchdog-escalate.js`（判据表求值 + 超时保守口径）、`core/witness-chain.js`
  （记录顺序模拟，**hash=null**——前端不重算封印，避免第三份真理）、
  `core/watchdog-fsm.js`（会话发射政策：TELEMETRY/ALARM 沿迹去重/NOTIFY/ACK 配对/降级只读）、
  `core/mock-bus.js`（指令面 1:1 对齐 wd_bus_endpoint.c，含拒绝面）、`core/bus-client.js`（传输层二选一）；
  `web/`（零依赖 serve.js + index.html + app.js + style.css）；`tests/` 7 套件 **423 断言全绿**，
  其中 `test_schema.js` **真解析 fw 头文件逐值对拍**、`e2e_http_test.js` 走真 HTTP、
  `test_page.js` 做接线静态校验。
  **真浏览器实跑（内置浏览器）**：跑一段波形 → `head_seq=24`、`TELEMETRY 20 / ALARM 3 / NOTIFY 1`，
  ALARM 只在 lv 0→1→2 跃迁处出现，L1 通知 `channel_mask=3`；`ACK <hex64> 1` → ret=0、pending 归零、
  ACK 计数 +1；`ARM 1` → ret=-2 `unsupported_in_watchdog_domain`。修掉一个真 bug：
  classic script 共享全局作用域导致 5 个模块都写 `const S` → `Identifier 'S' has already been declared`，
  已给各模块套 IIFE 并记进 html/README。
  **实测发现（已拍板并修）**：固件**默认判据表**原为 L1 `below_frames≥20` / L2 `≥8`，
  与判决核互斥（`release_frames(10)` 即解除清零；阈下积分每帧 ×0.9，`alarm=2` 只在 6 帧内成立）
  → 一帧都发不出 NOTIFY。按 `release_frames` 口径**重定为 L1=6 / L2=3**（`wd_escalate.c`
  头注释 ①② 写上界推导；`wd_escalate.h` 声明自定义表同受此界约束）。
  两端回归锁定：固件 `test_s1_session.c` **G3e** 走真实判决核动力学断言两级都真触发；
  前端 `test_fsm.js` **F5** 同构回归 + `test_schema.js` 直接对 fw 源码算两个上界；
  页面删除「可观察判据表」开关（不再需要），打开即默认表。
  **断言数**：固件 2243 → **2369**（escalate 175→178、session 841→964）；
  前端 415 → **423**。真浏览器复验（默认表）：同样波形 `NOTIFY 0 → 1`，
  `head_seq=24`、`esc_level=2`、`pending_notify_seq=22`。
  另清掉一批过期路径引用：`src/*.c|h` 头注释里的 `html/x86-emu/test_*.c` 改为
  `fw/tests/`、10 个测试文件头部的 gcc 手工命令改为 `cd fw && make <target>`
  （旧命令里还列着已删的 `src/wd_sha256.c`）、`wd_handover.h`/`wd_session.h` 的
  `wd_sha256` 依赖表述改为 SHA-256 / `aicu_seal_chain_hash`。

- **2026-12-15**：**四阶段治理轮 · 阶段1+2**（按《App 仓治理执行方案》，分类选折中 C）。
  **阶段1（doc 三层截断）**：`doc/` 按「改此章是否迫使改代码」分 `🔵-physical/` `🟠-decision/` `🟣-产品/`
  （六个文档 `git mv` 保历史，`doc/README.md` 重写为导航入口）；《数据源选型沿革》移出仓外到
  `../_archive/watchdog-history/_archive-doc/`（并建 README 写分流判据），34 个文件的旧路径引用
  用 BOM 感知脚本批量回灌（`TASKS.md` 只改 2 处活引用，历史段不篡改）。`knowledge/` 抽取判定为
  **no-op**（可复用数学已由主仓 `knowledge/A01-RC电路与时间常数` 覆盖）。
  **阶段2（固件解耦）**：① 结构——`inc/` 合并进 `src/`（本仓头文件无对外 ABI），旧 `html/x86-emu/*.c`
  十个测试迁入 `fw/tests/`（**2053 断言一条不丢**），`fake_media.h`→`fw/sim/`，旧 sketch 归档；
  ② vendoring——主仓 `impl/MANIFEST.txt` 新增 15 条 watchdog 映射（累计 29），抄入 `specs/*.h ×7`、
  `sha256.{c,h}`、`aicu_seal.{c,h}`+`aicu_seal_file.c`、`aicu_bus_handler.{c,h}`、`aicu_port.h`，
  `fw/.vendor/impl.lock` 锁哈希，`verify` 返回 `VERIFY OK (29 mappings)`；
  ③ 哈希换源（阻塞项）——先证后换：旧实现 vs 主仓 sha256 全等（19 组边界 + 链级 4 步）→ 旧实现
  `--emit` 产出 `tests/kat/seal-golden.txt` 入库 → 删 `wd_sha256.{c,h}`、6 个调用点改走
  `aicu_seal_chain_hash`（replay 分块仍用同内核流式入口）→ golden 一字不变（`test_seal_equivalent` 35 断言）；
  ④ **保留而非替换**：`wd_vbus`（存储语义总线·唯一写入口）与 `wd_anchor`（双槽 ping-pong + CRC 提交点）
  按分类铁律**不动**，另加 `wd_anchor_backend.{c,h}` 适配 `aicu_seal_backend_t`（54 断言，含与直接
  `wd_anchor_update` 写出的介质字节 memcmp 零漂移）；新增 `wd_bus_endpoint.{c,h}` 作 bridge 层
  （四层分离写进头注释：transport 自选/handler 纯函数/bridge 域桥接/vbus 存储语义），指令面
  `PING`/`STATUS`/`ACK`/`RECLAIM`，总线运营指令明确 `unsupported_in_watchdog_domain`（50 断言）；
  ⑤ 构建——`fw/Makefile`（13 个测试程序 + `testall`/`testrun`/`seal_equiv`/`clean`），
  全量 `make testrun` = **2369 断言 0 失败 / ALL GREEN**，`-Wall -Wextra` 零警告。
  **两处有意偏离方案并写进代码注释**：锚点 `write_ptr` 是字节偏移非条数（头注释明示「不要用
  `aicu_seal_advance()` 驱动本后端」）；`write_pointer > 0xFFFFFFFF` 时 `save` **拒绝而非静默截断**，
  且锚点坏时不伪装 genesis（必须显式 `format`）。
  **未做**：阶段3 HTML 前端、阶段4 收尾推送；`.ino` 编译验证仍受 TD-8 约束。

- **2026-12-15**：**解除归档 + DIY 数据源换代 + 目录三分**（本批次）。
  ① 目录：`docs→doc`、`firmware→fw`、`esp32c6/rcc14dog→fw/rcc14dog`、`x86-emu→html/x86-emu`、
  `algorithm→html/algorithm`（全部 `git mv` 保留历史），删 5 个 0 字节占位文件，46 个文件路径引用批量修正；
  ② 数据源：新建 `doc/DIY生命体征设备-规格与协议.md` 作为唯一基准，原《心率广播数据源核实》改名为
  《数据源选型沿革》并加降级声明；
  ③ 血氧：新建 `fw/inc/ble_spo2.h` + `fw/src/ble_spo2.c`（PLX `0x2A5E` 解析）+ `html/x86-emu/test_spo2.c`
  **51 断言全过**；`.ino` 加 PLX 订阅（可选通道，缺失不致命）、设备名前缀 `AICU-VITAL-`、扫描三路匹配、STATUS 血氧三态；
  ④ 回归：`test_s1` 44 断言仍全过（证明路径重构无损）。
  **未做**：`.ino` 编译验证（无 Arduino 工具链，见 TD-8）、真机 bench（DIY 设备未打样）。
- **2026-10-20**：建立本文件（组织级并行纪律落地轮），新增 §0 进行中登记区与 §4 交互协议第 5/6/8 条。
  同轮主仓发布 `specs/kat/sha256-v1.txt` 黄金测试向量。
- **2026-10-22**：A2（S1-1 链式哈希）完工，提交 `5b0c3e7`。新增 `fw/inc/wd_sha256.h` + `src/wd_sha256.c`
  （FIPS 180-4 自包含流式实现）、重写 `src/wd_chain.c`（h_n=H(h_{n-1}‖payload_n)；
  genesis 全零、设备种子化归 S1-3）、新增 `html/x86-emu/kat/sha256-v1.txt`（自主仓复制，
  运行时对拍非抄录）、新增 `html/x86-emu/test_s1.c`。测试 **44 断言全过**，其中 KAT v1
  **12/12**（含 55/56/63/64/65/119/120 分块边界 + 1000B 多块）。
  实现期抓出并修复测试套件自身三个真 bug：① `parse_hex32` 循环界写成 64 次
  （应 32 次），读到字符串 NUL 致全部向量误判「expected 非法」；② `build_kat_input`
  分支顺序错，`"A" x 55` 被引号分支吞成长度 1；③ 缺 `[vectors]` 段门，`[format]`
  说明行被当向量。另发现并修补实现缺口：replay 原只验 self_hash 自洽，
  **改 prev_hash 断链字段的篡改检测不到**——已补「断链字段校验」（帧内 prev_hash
  必须等于链上携带的上一帧 self_hash），并配两个篡改用例（self_hash / prev_hash）
  + 两项反向验证（篡改 KAT 一字节 → 精确红；删断链校验 → prev_hash 用例精确红）。
  `fw/README.md` 同步：模块状态表两行转 ✅、补 S1 测试命令、声明「已通过
  SHA-256 KAT v1」。遗留边界（已写进代码注释）：crc32 属 S1-2 帧格式职责本层不验；
  replay 自零 genesis 起算，种子化验链待 S1-3 扩展入参。
- **2026-10-22**：A1（README 对齐声明）完工。根 README 顶部新增「对齐声明」块：
  宪法 **v0.9**（annotated tag = `d281ac2`）+ 对齐层级（第一应用锚 · 医疗看护域
  参考实现，语义对齐 specs v0.9 记录层五节，不定义标准）+ 「对齐技术债清单」
  TD-1~TD-7（genesis 种子化 / 帧头与 §3.1 固定头映射 / 时钟三态 / CRC 归属 /
  SM3 替换路径 / 算力归因 / 真机 bench）——满足主仓 M2 验收「文档层对齐须附
  技术债清单」。同提交同步：状态表、项目结构、历史记录、收尾行。
  注：CONSTRAINTS.md §6.2 原文在本沙箱不存在（组织根目录文件未随仓库克隆），
  格式按主仓 TASKS M2 验收标准自拟，已如实记入本记录。
- **2026-10-22**：A3（S1-2/3/4 持久化栈）完工，三个独立提交：`6129eda`（CRC-32 +
  锚点双槽，73 断言）、`496c4bb`（直写持久化区，303 断言）、`b3a6807`（虚拟总线，128 断言）。
  新增 `wd_crc32.c`（运行时建表禁凭记忆写常量，检查值 0xCBF43926 锁定）、
  重写 `wd_anchor.c`（双槽 ping-pong + CRC 提交点：数据先落 CRC 后落，
  撕写必失配；残留风险 ~2^-32 记账）、重写 `wd_dwregion.c`（提交点语义 =
  锚点；锚点路径双强校验 vs 扫描降级；首启引导）、重写 `wd_vbus.c`
  （seal 唯一写入口；降级只读纪律 + 锁死拒 reclaim）、`wd_types.h` 新增
  `WD_ERR_DEGRADED=9`。新增 `html/x86-emu/fake_media.h`（RAM 假介质：撕写注入
  模拟掉电半落盘、io_fail 模拟介质硬故障）+ 三个测试套件。
  **实现期抓出并修复一个真设计缺陷**：reclaim 原将锚点写成 seq=0，旧槽残留
  高 seq 在 load 单调规则下胜出 → reclaim 返 OK 但重启即 CHAIN_BROKEN
  锁死；修正为「序号全局单调不回退，reclaim 只重置链头 + 锚点写空链权威值」
  （vbus 补重基同口径）。三项反向验证：-DFM_NO_TEAR 禁用撕写 → 锚点撕写
  用例精确红；删 open 连续性强校验 → 洞用例精确红；删 version 拒载 →
  version 用例精确红。见证链侧测试总计 548 断言全过（S1-1 44 + 303 + 128
  + 73），S0 295 回归通过。遗留边界（已写进代码注释）：锚点 ~2^-32 残留
  风险；帧头元数据（seq/ts）未入链；扫描降级的洞盲区（禁写纪律兜底）。
- **2026-10-22**：N3（算力归因字段入记录格式）完工，提交 `6ecec0b`。
  新增 `fw/inc/wd_record.h` + `src/wd_record.c`：56B 定长线格式
  （魔数/版本/时钟可信度三态/判决核快照/算力归因四字段/CRC）+ 变长
  负载，显式序列化偏移写死（同锚点纪律）。**线格式不出现 float**——
  判决核字段一律 ×100 定点（int16/int32 饱和，行为由测试锁定），
  杜绝 float ABI 与精度漂移。时钟三态（TD-3 落地）：
  UNTRUSTED / EXTRAPOLATED / SYNCED——证据链不得把不可信时间戳
  当可信（wd_time.h 调用方策略的格式层落地）。`wd_types.h` 新增
  `WD_ERR_VERSION_MISMATCH=10`（版本不符拒载，不猜旧布局）。
  新增 `html/x86-emu/test_s1_record.c`：60 断言全过（定点饱和/全字段
  round-trip/四类拒载/参数守卫/端到端——记录作为帧 payload 住进
  直写区，reboot 后原样取出解析，即 N2 移交包组成单元的路径）。
  两项反向验证：删记录 CRC 检查 → 失配用例精确红；删 clock_trust
  值域守卫 → 守卫用例精确红。见证链侧测试总计 608 断言全过。
- **2026-10-22**：N1（升级阶梯）完工，提交 `2fba329`。新增
  `fw/inc/wd_escalate.h` + `src/wd_escalate.c`：判据表两级
  逐级收紧（L2 相对 L1：持续帧门限 8<20 触发更快、应答超时
  60<120 升级更急、通道 +电话呼叫更重、报警等级 2>1 要求更高——
  「越严重越不需要等、越没有耐心等」）；evaluate 取满足
  （alarm>=min_alarm && below>=门限）的最高级，与表数组顺序解耦；
  ack_overdue 时间维度升级（恰好等于超时值判超时；时钟回退保守
  判未超时——宁可慢一级不可错一级）。通知日志三问的链上回答：
  通知了谁 → target_hash 全宽 32B（明文身份不入链，隐私纪律）、
  何时 → sent_ts、是否应答 → 应答是 append-only 新记录（flags 位
  WD_NOTIFY_FLAG_ACK，配对键 notify_seq，不改旧记录）。分层决策：
  escalate 只产 44B 定长负载（无自带 CRC，记录 CRC + 帧 CRC 双层
  已覆盖），住链由调用方经 record+dwregion 完成——判据表随临床
  调参演进、链格式冻结，不硬耦合。新增 `html/x86-emu/test_s1_escalate.c`：
  175 断言全过（收紧量化/evaluate 矩阵含乱序表/ack 边界/round-trip/
  拒载/端到端配对/升级路径闭环）。五项反向验证精确命中：L2 帧门限
  8→20（21 处红）、删 notify channel 守卫、删 parse 语义拒载、
  删回退保守、删 method 已知位守卫。见证链侧测试总计 783 断言全过
  （另有 S0 295 回归）。测试自身修过一个 bug：parse 失败路径也会
  清空出参，篡改轮之间需重新填充结构体（第一版 3 处红即此因）。
- **2026-10-22**：N2 前置加固——帧线格式显式序列化，提交 `a05089f`。
  N2 要求移交包「能脱离设备验帧」，暴露链格式的隐式 ABI 依赖：
  append/replay/scan 此前把 `wd_frame_hdr_t` 结构体内存映像直接读写
  介质（当前恰好无填充，但那是运气不是纪律）。现帧线格式偏移/尺寸
  权威定义上移 `wd_types.h`（WD_FRAME_HEAD_SIZE 84 + OFF_*），
  wd_chain.c replay 与 wd_dwregion.c 读写全部改显式 put/get，
  dwregion 加 `_Static_assert` 结构体尺寸哨兵；新增
  `wd_dwregion_read_raw_from`（整帧原样字节导出，与 read_from 同纪律
  先验链后吐帧，供 N2 打包只搬运不重写）。回归六套全过，证明显式化
  与原字节布局逐字节等价（303 断言掉电矩阵即铁证）。
- **2026-10-22**：N2（移交数据包）完工，提交 `675be11`。新增
  `fw/inc/wd_handover.h` + `src/wd_handover.c`：96B 定长头 +
  帧区（read_raw_from 导出的整帧原样字节），**封印双锚**
  first_prev_hash（截取点证明，防凭空拼接）+ last_hash（完整性封印，
  防截尾）——只验末端允许抽中段、只验首端允许截尾，双锚缺一不可。
  verify 全帧区重放：帧 magic/seq 连续/帧尾 CRC/prev_hash 链接/
  self_hash 重算/封印比对/末端对齐。六项数据项不重复造格式：轨迹段
  （8B/点 ts+hr+rr_ms，rr=0=丢峰）住 TELEMETRY 记录；判决核状态住
  ALARM（N3）；通知日志住 NOTIFY（N1）；**激活时间线无新格式**
  （ALARM/NOTIFY/TELEMETRY 按 ts 即时间线，不发明第二种表示）。
  新增 `html/x86-emu/test_s1_handover.c`：134 断言全过。关门用例：
  抽条攻击「删中帧 + 头 frame_count/seq_to/frames_len 三字段同步
  伪造 + 头 CRC 重算」——唯一破绽是下一帧 prev_hash，哈希链现形。
  六项反向验证精确命中（删双锚比对/删帧尾 CRC/删 seq 连续性/删空段
  拒载/删 seq_from=0 拒载/删末端对齐）。实现期修正两处口径：
  ①「永世放不下」先于「这次放不下」判（同 wd_record，防 size_t
  回绕）；② seq 断号归 CHAIN_BROKEN（内容层不一致是完整性事件，
  build/verify 同口径）。RV 过程中发现帧尾 CRC 无独立失败面（删了
  仍有哈希链+双封印兜底），补「全同步差一步」用例（只忘重算帧 CRC）
  锁定其兜底价值后 RV 方精确命中——教训：冗余层的反向验证要构造
  「其他层全部同步、只留该层失配」的攻击，不能只做单步篡改。
  已知边界记账（§5）：全同步重构攻击包内无法分辨，需 S3/N6。
  见证链侧测试总计 917 断言全过（另有 S0 295 回归）。
- **2026-10-23**：S1 集成收口（wd_session + .ino 接线）完工，三个提交：
  `ced63f9`（见证会话）、`5c6c012`（UB 修复 + 构建命令）、`0a2270b`（.ino）。
  新增 `fw/inc/wd_session.h` + `src/wd_session.c`：**设备运行期唯一
  住链路径**，记录组装政策（哪些样本成记录 / ALARM 沿迹去重 / 升级推进 /
  应答配对）全部收进 fw/，x86 可测；`.ino` 退化为介质适配 + 喂数据
  的薄胶水层。政策口径：记录窗口 = 待命窗口（日间不记——设备没在看守，
  不占链上空间）；沿迹去重（等级跃迁才记，含首条基线——**判据级变化即
  跃迁**，即使通知未发）；升级推进（evaluate 取最高满足级、超时不抢跑、
  「不降级已发出的通知」保守面——pending 挂起期间低级判据满足不通知，
  要重新出发必须先归一）；应答配对（配对键 notify_seq = 将住入的链 seq，
  全局单调抗重启，可直接定位帧位）；时钟口径（`wd_session_clock_trust` +
  `wd_time_epoch_est`：不可信 → ts=0 + UNTRUSTED，可信 → 外推纪元 +
  EXTRAPOLATED——样本时刻都是外推值，不借 SYNCED 之名）；掉电重启
  （运行态统计归零、升级态从零开始——重启即异常事件，条件仍满足则重新
  通知，漏通知致命；锚点提交过的记录全量重放验真，未提交 = 未发生）。
  新增 `html/x86-emu/test_s1_session.c`：**841 断言全过**（G0–G7：时钟映射 /
  住链闭环 + reboot 全量重放 / 沿迹去重 / 升级阶梯端到端 / 应答守卫失败
  不留痕 / 降级只读 + reclaim 自愈 / 参数守卫 / 掉电重启集成），普通构建
  与 ASan+UBSan 双绿。五项反向验证精确命中（删 per-record sync / 沿迹
  去重 / 升级推进 / 不降级守卫 / per-level target 守卫）；删会话层
  pending 守卫不变红（下层 `wd_esc_ack_build` 拒 notify_seq==0 掩盖，
  记账为覆盖边界，见 §5）。
  `.ino` 接线：SD_MMC 单文件 [锚点双槽 | 64KB 直写区]，FAT 语义适配
  （erase=0xFF 模式 + 新建预填 + `"r+"` 避 O_APPEND），待命窗口每样本
  喂链，判决耗时入算力归因，通知 3s 本地代表示意，串口 ACK/RECLAIM/
  WITNESS 三命令 + STATUS 链摘要。**未经 bench**（无 ESP32 工具链/
  手环/SD 模组）；另经 g++ -fsyntax-only + Arduino API 存根头全文法
  检查（0 错误 0 警告），抓到并修复一处真实编译错误（NetworkTimeManager
  私有成员 timeState/timeCfg 与新增访问器同名——成员改名 tsState/tsCfg）。
  头注释构建清单经 include + 链接闭包实测核对为 13 个 .c（`ble_hrm_parse`
  声明在头、定义在 `ble_parse.c`，只跟 include 会漏）。
  本轮回归（九套 × 普通 + ASan/UBSan）另抓出并修复：`wd_sha256` update
  零长 NULL `memcpy` UB（UBSan 实锤，修为 take>0 才拷贝）；`test_s1_crc_anchor`
  文档化构建命令自 `6129eda` 起漏列 `wd_chain.c`/`wd_sha256.c`（补齐并
  注明）。顺带清 S0 遗留 sign-compare 警告。见证链侧测试总计
  **917 + 841 = 1758 断言全过**（另有 S0 295 回归）。

## 7. 对齐技术债清单（自 README 迁入，2026-11-19）

> 下表仅为归档时点的未决项留档，收敛路径不再由本仓执行；如需重启，须用户明确解除归档。

> 对齐宪法 v0.9 的记录层规范（specs/aicu_witness_record.h），不是「已对齐」的宣称。差异/未决项如实挂账，每项注明收敛路径——主仓 M2 验收要求「文档层对齐须附技术债清单」即此表。

| # | 技术债 | 现状（诚实记录） | 收敛路径 |
|---|---|---|---|
| TD-1 | genesis 种子化 | 宪法未定义域种子构造；本层用 32B 全零起算（S1-1 定） | 设备/域种子化归 S1-3 锚点层；届时 `wd_chain_replay` 扩展入参传种子 |
| TD-2 | 帧头与 §3.1 固定头映射 | 本仓 `wd_frame_hdr_t`（magic/seq/len/ts/prev_hash/self_hash/crc32，x86 上 84B）与 specs §3.1 `aic_witness_record_t` 字段与宽度未逐项对齐 | S1-2 `wd_dwregion` 落地时出映射表（cane T6 已做同款对照，可参考其 §1.4.1 记法） |
| TD-3 | 时钟可信度三态 | specs §3.1 `clock_trust` 三态（STALE/SYNCED/DRIFTED）；本仓 `wd_time` 仅可信/不可信二态 | S1-2 记录字段落地时扩三态；cane C4 已落地可参照 |
| TD-4 | CRC 校验归属 | 帧格式 crc32 属 S1-2 职责，`wd_chain_replay` 当前只验链不验 CRC | S1-2 `wd_dwregion` 实现帧写路径时定 |
| TD-5 | 哈希算法替换路径 | 宪法占位口径 SHA-256；2026-12-15 起内核为**主仓抄本** `fw/src/sha256.c` + `aicu_seal_chain_hash`（自研 `wd_sha256` 已删），换 SM3 时改主仓 `impl/crypto` 再 `vendor_impl.ps1 sync`，本仓零改动 | 主仓发布 SM3 KAT 后同纪律对拍（当前只有 SHA-256 KAT v1；本仓 `tests/kat/seal-golden.txt` 会在换算法时精确转红，属预期） |
| TD-6 | 算力归因（§3.3） | 本仓零词元本地反射、无升级调用，归因字段暂无处可填 | S1-2 记录字段落地；语义上属「本地反射零词元」分支 |
| TD-7 | 真机链上行为 | x86 测试 44 断言全过 ≠ 真机；DIY 设备未打样（BOM 已定、PCB 未做），bench 未做 | 硬件到货后 bench 验证（断电写坏 / 半帧 / 坏尾在真实 flash 上的表现）；DIY 设备侧按 `doc/🔵-physical/01-硬件规格与协议.md` §7 七项检查单验 |
| TD-8 | `.ino` 未编译验证 | 2026-12-15 加血氧接线后，本机无 Arduino 工具链（`arduino-cli`/`platformio` 均无），只做了括号平衡（203/203）与新符号定义顺序核对 | 装 `arduino-cli` + esp32 core 后编译一次；或按旧纪律用 `g++ -fsyntax-only` + Arduino API 存根头做全文法检查 |
