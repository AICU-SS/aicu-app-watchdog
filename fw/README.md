# fw/ — 固件实现

按 [doc/🟠-decision/01-开发计划.md](../doc/🟠-decision/01-开发计划.md) 推进。
> 🔄 **已解除归档（2026-12-15）**：本仓重新激活，数据源换为自制 DIY 生命体征设备（见 [doc/🔵-physical/01-硬件规格与协议.md](../doc/🔵-physical/01-硬件规格与协议.md)），新增 PLX 血氧解析模块 `ble_spo2`。下表为**当前**状态，不再是归档留档。

**当前状态：S0 已执行；S1-1~S1-4（链式哈希 + CRC-32 + 锚点 + 直写区 + 虚拟总线）
+ N1 升级阶梯 + N2 移交数据包 + N3 见证记录格式 + S1 集成收口（wd_session
见证会话 + .ino 介质适配）已实现**
（含自包含 SHA-256，通过主仓黄金向量 KAT v1 对拍；S2、S3 仍为占位）；2026-12-15 新增 PLX 血氧解析（51 断言）。

## 目录

- `inc/` — 头文件（接口声明）
- `src/` — 实现（S0 与已完工 S1 模块为真实实现；S2/S3 占位一律返回 `WD_ERR_NOT_IMPLEMENTED`）
- `rcc14dog/` — Arduino sketch（ESP32-C6 上板程序，GATT 客户端）

## 模块状态

| 模块 | 头文件 | 实现 | 阶段 | 状态 |
|---|---|---|---|---|
| 公共类型 | `inc/wd_types.h` | — | S1 | ✅ 已定（仅类型/常量） |
| **判决核** | `inc/wd_physic.h` | `src/wd_physic.c` | **S0-1/4** | ✅ **已实现 + 测试**（原 PhysicField 迁入） |
| **HRM 解析** | `inc/ble_heart_data.h` | `src/ble_parse.c` | **S0-2** | ✅ **已实现 + 测试**（BLE 0x2A37 规范解析） |
| **PLX 血氧解析** | `inc/ble_spo2.h` | `src/ble_spo2.c` | **2026-12-15** | ✅ **已实现 + 测试**（BLE 0x2A5E 规范解析：SFLOAT 解码 + `%`/`0.1%` 归一 + 状态位语义，51 断言） |
| **可信时间** | `inc/wd_time.h` | `src/wd_time.c` | **S0-3** | ✅ **已实现 + 测试**（替代假小时） |
| 链式哈希 | `inc/wd_chain.h` | `src/wd_chain.c` | S1-1 | ✅ **已实现 + 测试**（h_n=H(h_{n-1}‖payload_n)；replay 双校验：断链字段 + 封印） |
| 自包含 SHA-256 | `inc/wd_sha256.h` | `src/wd_sha256.c` | S1-1 依赖 | ✅ **已实现 + 测试**（FIPS 180-4；KAT v1 十二向量对拍，禁跨仓抄） |
| 自包含 CRC-32 | `inc/wd_crc32.h` | `src/wd_crc32.c` | S1-2/3 依赖 | ✅ **已实现 + 测试**（IEEE 802.3 反射式；运行时建表禁凭记忆写常量，检查值 0xCBF43926 锁定） |
| 锚点 | `inc/wd_anchor.h` | `src/wd_anchor.c` | S1-3 | ✅ **已实现 + 测试**（双槽 ping-pong + CRC 提交点：数据先落 CRC 后落，撕写必失配回退旧锚点；残留风险 ~2^-32 记账见 TASKS §5） |
| 直写持久化区 | `inc/wd_dwregion.h` | `src/wd_dwregion.c` | S1-2 | ✅ **已实现 + 测试**（日志结构 append-only；提交点=锚点；锚点路径双强校验 vs 扫描降级；303 断言含掉电矩阵） |
| 虚拟总线 | `inc/wd_vbus.h` | `src/wd_vbus.c` | S1-4 | ✅ **已实现 + 测试**（seal 唯一写入口；降级只读纪律：锚点缺失→DEGRADED 禁写、提交区损坏→锁死拒 reclaim；verify 双查含洞型） |
| 见证记录格式 | `inc/wd_record.h` | `src/wd_record.c` | S1-N3 | ✅ **已实现 + 测试**（56B 定长线格式：时钟可信度三态 + 判决核快照定点化 + 算力归因四字段 + 记录 CRC；变长负载；N2 移交包组成单元） |
| 升级阶梯 | `inc/wd_escalate.h` | `src/wd_escalate.c` | S1-N1 | ✅ **已实现 + 测试**（判据表两级逐级收紧：帧门限 8<20 / 超时 60<120 / 通道 +CALL；通知/应答 44B 定长负载，应答是 append-only 新记录配 notify_seq；住链由调用方经 record+dwregion 完成） |
| 移交数据包 | `inc/wd_handover.h` | `src/wd_handover.c` | S1-N2 | ✅ **已实现 + 测试**（96B 定长头 + 帧区原样字节；封印双锚 first_prev/last_hash 防抽条截尾；verify 全帧区重放验真；轨迹段 8B/点（hr+rr）；脱离设备可验） |
| **见证会话** | `inc/wd_session.h` | `src/wd_session.c` | **S1 集成** | ✅ **已实现 + 测试**（设备运行期唯一住链路径：记录组装政策——哪些样本成记录、ALARM 沿迹去重、升级推进、应答配对；x86 可测，.ino 退化为介质适配 + 喂数据的薄胶水层；841 断言含掉电重启集成） |
| 阈值契约 | `inc/wd_contract.h` | `src/wd_contract.c` | S2-1 | ⚪ 占位 |
| 双视图 | `inc/wd_view.h` | `src/wd_view.c` | S2-2 | ⚪ 占位 |
| 取证/年检口 | `inc/wd_svcport.h` | `src/wd_svcport.c` | S3 | ⚪ 占位 |

## 测试（x86）

PLX 血氧解析（51 项断言，5 组：合法包 / SFLOAT 特殊值与越界 / 截断畸形 / 状态位语义 / 字段跳过）：

```bash
cd ../html/x86-emu
gcc -std=c11 -Wall -Wextra -Wpedantic -I../../fw/inc \
    test_spo2.c ../../fw/src/ble_spo2.c -o test_spo2
./test_spo2       # → 51 checks, 0 failures
```

S0 三个模块的全部逻辑由断言覆盖（295 项）：

```bash
cd ../html/x86-emu
gcc -std=c11 -Wall -Wextra -Wpedantic -I../../fw/inc \
    test_s0.c ../../fw/src/wd_physic.c ../../fw/src/ble_parse.c \
    ../../fw/src/wd_time.c -o test_s0
./test_s0        # → 295 checks, 0 failures
```

轨迹演示（判决核逐帧状态）：

```bash
cd ../html/x86-emu
gcc -std=c11 -Wall -Wextra -Wpedantic -I../../fw/inc \
    main_test.c ../../fw/src/wd_physic.c -o main_test && ./main_test
```

验证报告（函数行号、规范依据、真实轨迹表）：`../html/x86-emu/algorithm_verification.md`。

S1-1 链式哈希（SHA-256 KAT 对拍 + 链语义 + 介质重放，44 项断言）：

```bash
cd ../html/x86-emu
gcc -std=c11 -Wall -Wextra -Wpedantic -I../../fw/inc \
    test_s1.c ../../fw/src/wd_sha256.c ../../fw/src/wd_chain.c \
    -o test_s1
./test_s1        # → 44 checks, 0 failures
```

KAT 对拍纪律（TASKS §4 第 8 条）：`html/x86-emu/kat/sha256-v1.txt` 复制自主仓
`aicu-ss/specs/kat/sha256-v1.txt`，**运行时逐条比对、非抄录常量**；
子仓 README 须声明「已通过 SHA-256 KAT v1」——即本行所在声明。

S1-2/3 基础件（CRC-32 + 锚点双槽，73 项断言；假介质故障注入见
`html/x86-emu/fake_media.h`——撕写模拟掉电半落盘、io_fail 模拟介质硬故障）：

```bash
cd ../html/x86-emu
gcc -std=c11 -Wall -Wextra -Wpedantic -I../../fw/inc \
    test_s1_crc_anchor.c ../../fw/src/wd_crc32.c \
    ../../fw/src/wd_anchor.c ../../fw/src/wd_chain.c \
    ../../fw/src/wd_sha256.c -o test_s1_crc_anchor
./test_s1_crc_anchor   # → 73 checks, 0 failures
```

覆盖：CRC 检查值/空串/位翻转敏感；锚点 round-trip、ping-pong 轮换与
seq 单调选取（防回退）、双槽皆坏、magic/version 拒载（重算 CRC 精确
区分拒载原因）、store 重算 CRC 不信任调用方、数据区与 CRC 区两种
撕写均回退旧锚点。反向验证：删 version 拒载 → version 用例精确转红。

S1-2 直写持久化区（303 项断言，掉电恢复矩阵）：

```bash
cd ../html/x86-emu
gcc -std=c11 -Wall -Wextra -Wpedantic -I../../fw/inc \
    test_s1_dwregion.c ../../fw/src/wd_crc32.c \
    ../../fw/src/wd_anchor.c ../../fw/src/wd_dwregion.c \
    ../../fw/src/wd_chain.c ../../fw/src/wd_sha256.c \
    -o test_s1_dwregion
./test_s1_dwregion   # → 303 checks, 0 failures
```

覆盖：首启引导（FRAM 未编程+空区=清白之身）、快乐路径+reboot 连续、
未提交帧丢弃、NO_SPACE、from_seq 过滤、四类篡改（payload/self_hash/
prev_hash/中段洞）、末帧撕写、sync 中锚点撕写、reclaim 三类（整区/
部分拒绝/非块对齐）、锚点伪造四类、锚点滞后可覆写、参数守卫、
append/sync 的 IO 失败。**本套件抓出并修复一个真设计缺陷**：reclaim
原将锚点写成 seq=0，旧槽残留高 seq 在 load 单调规则下胜出 → 重启即
CHAIN_BROKEN 锁死；修正为「序号全局单调不回退，reclaim 只重置链头」。
反向验证：禁用撕写注入 → 锚点撕写用例精确红；删 open 连续性强校验 →
洞用例精确红。

S1-4 虚拟总线（128 项断言，降级只读纪律）：

```bash
cd ../html/x86-emu
gcc -std=c11 -Wall -Wextra -Wpedantic -I../../fw/inc \
    test_s1_vbus.c ../../fw/src/wd_crc32.c \
    ../../fw/src/wd_anchor.c ../../fw/src/wd_dwregion.c \
    ../../fw/src/wd_chain.c ../../fw/src/wd_sha256.c \
    ../../fw/src/wd_vbus.c -o test_s1_vbus
./test_s1_vbus      # → 128 checks, 0 failures
```

覆盖：快乐路径；锚点被擦+有帧→降级只读（seal/sync 返 DEGRADED、
read 可用、reclaim 自愈后可写）；提交区篡改→init 锁死（所有入口
返 CHAIN_BROKEN，**reclaim 也拒绝——断链是取证对象不是垃圾**）；
活总线下中段洞→verify CHAIN_BROKEN + broken_seq=0（replay 的
「坏 magic=写前沿」语义放过的洞由 read_from 连续性强校验现形，
「擦中段 magic 静默截链」攻击的关门测试）；活总线哈希篡改→
broken_seq 精确定位；正常态 reclaim 两类。

见证链侧测试总计：**S1-1 44 + S1-2 303 + S1-4 128 + crc/anchor 73
= 548 断言全过**（另有 S0 295 回归）。

N3 见证记录格式（60 项断言；记录 = 帧 payload 的应用层结构，
N1 通知日志 / N2 移交数据包的组成单元）：

```bash
cd ../html/x86-emu
gcc -std=c11 -Wall -Wextra -Wpedantic -I../../fw/inc \
    test_s1_record.c ../../fw/src/wd_record.c \
    ../../fw/src/wd_crc32.c ../../fw/src/wd_dwregion.c \
    ../../fw/src/wd_anchor.c ../../fw/src/wd_chain.c \
    ../../fw/src/wd_sha256.c -o test_s1_record
./test_s1_record    # → 60 checks, 0 failures
```

格式要点：56B 定长（魔数/版本/时钟可信度三态/判决核快照/算力归因
四字段/CRC）+ 变长负载；**线格式不出现 float**——判决核字段一律
×100 定点（int16/int32 饱和），杜绝 float ABI 与精度漂移；记录
CRC 与帧 CRC 分层（记录被搬进移交包后仍可独立验真）。时钟三态
（TD-3 落地）：UNTRUSTED/EXTRAPOLATED/SYNCED。版本不符拒载
（WD_ERR_VERSION_MISMATCH，不猜旧布局）。

N1 升级阶梯（175 项断言；「通知 / 呼叫执行器 + 逐级收紧的判据表 +
通知日志格式」——每级动作必须入链）：

```bash
cd ../html/x86-emu
gcc -std=c11 -Wall -Wextra -Wpedantic -I../../fw/inc \
    test_s1_escalate.c ../../fw/src/wd_escalate.c \
    ../../fw/src/wd_record.c ../../fw/src/wd_crc32.c \
    ../../fw/src/wd_dwregion.c ../../fw/src/wd_anchor.c \
    ../../fw/src/wd_chain.c ../../fw/src/wd_sha256.c \
    -o test_s1_escalate
./test_s1_escalate  # → 175 checks, 0 failures
```

设计要点：**逐级收紧**的量化口径（L2 相对 L1）= 持续帧门限更低
（8<20，越严重触发越快）+ 应答超时更短（60<120，升级越急）+
通道更重（+电话呼叫）+ 报警等级要求更高（2>1）；evaluate 取满足
条件（alarm>=min_alarm && below>=门限）的最高级，与表数组顺序解耦。
**通知日志三问的链上回答**：通知了谁 → target_hash 全宽 32B
（明文身份不入链——隐私纪律，链上只有可关联不可反推的标识）；
何时 → sent_ts；是否应答 → 应答是 append-only **新记录**（记录
flags 置 `WD_NOTIFY_FLAG_ACK`，配对键 notify_seq），不改旧记录。
分层：escalate 只产 44B 定长负载（无自带 CRC——记录 CRC + 帧 CRC
双层已覆盖），住链由调用方经 `wd_record` + `wd_dwregion` 完成：
判据表随临床调参演进、链格式冻结，生命周期不同不硬耦合。
ack_overdue 时钟回退保守判未超时（宁可慢一级，不可错一级）。
反向验证五项精确命中：L2 帧门限 8→20、删 channel 守卫、删 parse
语义拒载、删回退保守、删 method 已知位守卫。

N2 移交数据包（134 项断言；「心率轨迹 + RR + 判决核内部状态 +
激活时间线 + 通知日志 + 哈希」——团体标准 15 秒四方推送）：

```bash
cd ../html/x86-emu
gcc -std=c11 -Wall -Wextra -Wpedantic -I../../fw/inc \
    test_s1_handover.c ../../fw/src/wd_handover.c \
    ../../fw/src/wd_record.c ../../fw/src/wd_escalate.c \
    ../../fw/src/wd_crc32.c ../../fw/src/wd_dwregion.c \
    ../../fw/src/wd_anchor.c ../../fw/src/wd_chain.c \
    ../../fw/src/wd_sha256.c -o test_s1_handover
./test_s1_handover  # → 134 checks, 0 failures
```

设计要点：包 = 96B 定长头 + **帧区原样字节**（`wd_dwregion_read_raw_from`
导出，不重新序列化——「包里看到的 = 链上写的」逐字节一致）。**封印
双锚**：first_prev_hash（帧区首帧 prev_hash，证明从链上真实位置截起，
防凭空拼接）+ last_hash（重放末帧 self_hash，证明到此完整，防截尾）——
只验末端 = 允许抽中段，只验首端 = 允许截尾，双锚缺一不可。verify
全帧区重放：帧 magic / seq 连续 / 帧尾 CRC / prev_hash 链接 /
self_hash 重算 / 封印比对 / 末端对齐，抽条（含「删中帧 + 头三字段
同步伪造 + 头 CRC 重算」的关门用例）与各类篡改全现形。六项数据项
不重复造格式：轨迹段（8B/点：ts+hr+rr_ms，rr=0=丢峰）住 TELEMETRY
记录、判决核状态住 ALARM 记录（N3）、通知日志住 NOTIFY 记录（N1）、
**激活时间线无新格式**（ALARM/NOTIFY/TELEMETRY 按 ts 即时间线——
两种表示必然漂移）。已知边界（记账）：对连帧 CRC 也同步的全同步
重构攻击，包内验证无法分辨——「包自洽」≠「与链上位一致」，需锚点
对拍/签名（S3/N6）。反向验证六项精确命中（删双锚/删帧 CRC/删 seq
检查/删空段拒载/删 seq_from=0 拒载/删末端对齐）。

帧线格式显式化（N2 前置加固，提交 `a05089f`）：此前 append/replay
把 `wd_frame_hdr_t` 结构体内存映像直接读写介质（当前恰好无填充，
但那是运气不是纪律）。现读写一律经显式 put/get（偏移权威在
`wd_types.h`），`wd_dwregion.c` 加结构体尺寸哨兵断言；移交包验帧
同此偏移——链格式不挂编译器 ABI。

S1 集成收口（841 项断言；「样本 → 链上记录」的组装政策收进固件，
x86 可测——设备运行期唯一住链路径）：

```bash
cd ../html/x86-emu
gcc -std=c11 -Wall -Wextra -Wpedantic -I../../fw/inc \
    test_s1_session.c ../../fw/src/wd_session.c \
    ../../fw/src/wd_record.c ../../fw/src/wd_escalate.c \
    ../../fw/src/wd_handover.c ../../fw/src/wd_physic.c \
    ../../fw/src/wd_vbus.c ../../fw/src/wd_dwregion.c \
    ../../fw/src/wd_anchor.c ../../fw/src/wd_chain.c \
    ../../fw/src/wd_crc32.c ../../fw/src/wd_sha256.c \
    ../../fw/src/wd_time.c -o test_s1_session
./test_s1_session   # → 841 checks, 0 failures
```

政策要点（全部经 G1–G7 + 五项反向验证锁定）：
**记录窗口 = 待命窗口**（日间设备没在看守，不占链上空间）；
**沿迹去重**（ALARM 只在等级跃迁时记，含首条基线——判据级变化即
跃迁，即使通知未发）；**升级推进**（evaluate 取最高满足级，超时
升级不抢跑；「不降级已发出的通知」保守面——pending 挂起期间低级
判据满足不通知，要重新出发必须先归一）；**应答配对**（配对键
notify_seq = 将住入的链 seq，全局单调抗重启，可直接定位帧位）；
**时钟口径**（`wd_session_clock_trust` + `wd_time_epoch_est`：
不可信 → ts=0 + UNTRUSTED，可信 → 外推纪元 + EXTRAPOLATED——
样本时刻都是外推值，不借 SYNCED 之名）；**掉电重启**（运行态
统计归零、升级态从零开始——重启即异常事件，条件仍满足则重新
通知，漏通知致命；锚点提交过的记录全量重放验真，未提交=未发生）。
反向验证：删 per-record sync（G5/G7 锚点路径抓）、删沿迹去重、
删升级推进、删不降级守卫、删 per-level target 守卫——均精确转红；
删会话层 pending 守卫不变红（`wd_esc_ack_build` 拒 notify_seq==0
在下层掩盖，两层守卫在当前线格式下不可区分——记账为覆盖边界，
见 TASKS §6）。

.ino 侧（`fw/rcc14dog/rcc14dog.ino`）只做介质适配 + 喂数据：
SD_MMC 单文件布局 [锚点双槽 | 直写区 64KB]，串口 ACK/RECLAIM/
WITNESS 三命令，STATUS 增链摘要。**该 sketch 与 SD 路径未经 bench**
（无 ESP32 工具链 / DIY 设备实物 / SD 模组）——纯逻辑由本套件覆盖；另经
g++ -fsyntax-only + Arduino API 存根头做全文法检查（0 错误 0 警告），
并借此抓到一处真实编译错误（NetworkTimeManager 成员与新增访问器
同名）后修复。

见证链侧测试总计：**917 + 841 = 1758 断言全过**（另有 S0 295 回归）。

## 语法检查（占位代码必须能编译）

```bash
export PATH="/c/msys64/ucrt64/bin:$PATH"
cd fw
gcc -fsyntax-only -std=c11 -Wall -Wextra -Wpedantic -Iinc src/wd_*.c
```

当前结果：**通过，零警告**。

## S0 对既有文件的重组决定（2026-10-18）

- **迁入**：`algorithm/physical_algorithm.{h,c}` → `inc/wd_physic.h` + `src/wd_physic.c`
  （判决核；函数改名为 `wd_physic_*`，结构体改名为 `wd_physic_field_t`，
  即原 `PhysicField`，θ(t)=a+b·w(t)+c·u(t) 的原型）。
- **删除（功能被 wd_physic 取代，历史冗余占位）**：`inc/math_derivatrive_calc.h`、
  `inc/threahold_integral_alarm.h`（含拼写错误）、`src/discrete_derivative.c`、
  `src/time_integral_accum.c`、`src/alarm_trigger_logic.c`——微分/积分/判决
  已统一由判决核承担，再留三个空文件就是"假成功"表面。
- **填充**：`inc/ble_heart_data.h` + `src/ble_parse.c`（原 0 字节占位，S0-2 实现）。
- **删除（重复/镜像）**：`algorithm/main_test.c`（与 `html/x86-emu/main_test.c` 重复）、
  `html/x86-emu/test_algorithm.py`（算法第三份副本，必然漂移；C 测试套件为唯一权威）。
- **保留的 0 字节占位（有意留白，属后续阶段）**：`inc/baseline_gradient_fit.h`、
  `inc/dynamic_damping_ctrl.h`、`src/impedance_adjust.c`、`src/main.c`。
  → **2026-12-15 已全部删除**：0 字节文件不传递任何信息，留着只会让目录树骗人；
  需要时按阶段新建即可。

## 上板构建注意

`fw/rcc14dog/rcc14dog.ino` 用相对 include `../inc/` 引用本目录头文件（sketch 在 `fw/rcc14dog/`，比 inc/ 深一层）。
Arduino IDE **不会**自动编译 sketch 目录之外的 `.c` 文件——上板构建时须把
以下 14 个文件一并加入编译（PlatformIO 用 `src_filter`，或复制进 sketch
目录）。该清单由 sketch include 闭包 + `.c` 链接闭包实测得出（2026-10-23
S1 集成收口时逐文件核对：`ble_hrm_parse` 声明在 `ble_heart_data.h` 但
定义在 `ble_parse.c`，只跟 include 会漏；2026-12-15 追加 `ble_spo2.c`）：

```
wd_physic.c  ble_parse.c  ble_spo2.c  wd_time.c  wd_crc32.c  wd_sha256.c
wd_chain.c   wd_anchor.c  wd_dwregion.c  wd_vbus.c
wd_record.c  wd_escalate.c  wd_handover.c  wd_session.c
```

## 技术债：SD_MMC/FAT 介质路径（S1 集成收口记账）

`.ino` 的见证链存储走 SD_MMC 单文件（`/wit.bin`，布局 = 锚点双槽 +
64KB 直写区）。与裸分区/NAND 语义的差异及风险，逐条记账：

- **erase = 写 0xFF 模式**：FAT 无块擦除原语，而扫描恢复把 0xFF 当
  写前沿。新建 FAT 文件全 0 会被 scan 误判为「坏 magic 写到一半」，
  因此 `.ino` 首次创建文件后必须预填 0xFF（`witnessPrefill`）。
- **随机 offset 写必须用 `"r+"` 打开**：ESP32 FS 的 `FILE_WRITE` 带
  `O_APPEND`，所有 seek 都会被赶到文件尾，破坏帧区顺序写语义。
- **掉电半落盘窗口比裸分区大**：FAT 不保证掉电时半落盘可检测。
  锚点双槽 + 扫描恢复兜底「可检测污染」，但 perceived-written-but-not
  窗口更大。产品级应换 raw 分区或掉电安全 FS。
- **容量**：64KB 直写区 ≈ 430 样本 @1Hz（每帧约 152B）；NO_SPACE 后
  只读不写，`RECLAIM` 命令回收（序号全局单调不回退）。
- **未经 bench**：SD 路径整体未上硬件验证（见 .ino 头注释 ⚠️）。

## 约束提醒

实现时不得违反开发计划「§4 关键设计约束」的 8 条，尤其：

- 写入必须 **append-only**
- 必须有**锚点**（否则 TF 卡掉电断链）
- 不得叫"模拟内存"，叫「直写持久化区 / B 区」
- **base 必须 OS 不可达**（否则双视图失效）
