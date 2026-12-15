# fw/ — 固件实现（判决核 + 见证链）

按 [doc/🟠-decision/01-开发计划.md](../doc/🟠-decision/01-开发计划.md) 推进。

**当前状态**：S0 已执行；S1-1~S1-4（链式哈希 / CRC-32 / 锚点 / 直写区 / 虚拟总线）+ N1 升级阶梯
+ N2 移交数据包 + N3 见证记录格式 + S1 集成收口（`wd_session`）已实现；2026-12-15 新增
PLX 血氧解析（`ble_spo2`）与治理轮结构对齐（哈希内核换源、主仓 vendoring、Makefile + tests/）；
2026-12-15 **Phase 4 渠道→量纲匹配**（`wd_physic.h` 新增 `wd_metric_t` 枚举 + `wd_physic_match_source()` 查表 + `wd_physic_set_ambient()` 环境参照辅助判决——WiFi 温度不能进体温判决，WARN + 极寒 → DANGER 组合升级）。
S2 / S3 仍为占位（统一返回 `WD_ERR_NOT_IMPLEMENTED`）。

**测试总量：2478 项断言全绿**（16 个测试程序，见 [tests/README.md](tests/README.md)；新增 test_s1_physic_source 31 断言）。

## 目录（2026-12-15 治理轮起重构）

| 目录 | 内容 | 纪律 |
|---|---|---|
| `src/` | **扁平源码 + 头文件**（原 `inc/` 已合并进来） | 见 [src/README.md](src/README.md) 的分层依赖表 |
| `specs/` | 主仓 `aicu-ss/specs/*.h` 的 **verbatim 抄本** | 只读；由 `scripts/vendor_impl.ps1` 管理，**禁手改** |
| `sim/` | 零硬件依赖的桩（`fake_media.h`：RAM 介质 + 撕写/IO 故障注入） | 只给测试用，不进固件 |
| `tests/` | 单元测试（纯 C11，gcc 直接编） | 见 [tests/README.md](tests/README.md) |
| `.vendor/impl.lock` | 抄本的 SHA-256 锁（含主仓母版路径） | 自动生成；`vendor_impl.ps1 verify` 校验 |
| `_archive/rcc14dog-legacy/` | 旧 ESP32-C6 上板 sketch（旧硬件，待新硬件重写） | 留档，不进构建 |

**为什么去掉 `inc/`**：本仓头文件只有 app 自己的（没有对外的稳定 ABI 承诺），
`inc`/`src` 分离只是多一层跳转；cane/tomato 的 `fw/` 也是扁平的。仓间依赖一律不共享头文件——
要用主仓的东西，用 vendor 抄本。

## 模块状态

| 模块 | 源文件 | 阶段 | 状态 |
|---|---|---|---|
| 公共类型 | `src/wd_types.h` | S1 | ✅ 已定（类型/常量 + 帧线格式偏移权威） |
| **判决核** | `src/wd_physic.{h,c}` | **S0-1/4 + Phase 4** | ✅ 已实现 + 测试；**Phase 4 渠道→量纲匹配**（match_source 查表 + ambient 组合升级）——新增 31 断言（test_s1_physic_source） |
| **HRM 解析** | `src/ble_heart_data.h` / `src/ble_parse.c` | **S0-2** | ✅ 已实现 + 测试（BLE 0x2A37） |
| **PLX 血氧解析** | `src/ble_spo2.{h,c}` | 2026-12-15 | ✅ 已实现 + 测试（0x2A5E：SFLOAT 解码 + `%`/`0.1%` 归一 + 状态位） |
| **可信时间** | `src/wd_time.{h,c}` | **S0-3** | ✅ 已实现 + 测试 |
| 链式哈希 | `src/wd_chain.{h,c}` | S1-1 | ✅ 已实现 + 测试（`h_n=H(h_{n-1}‖payload_n)`；replay 双校验） |
| **哈希内核** | `src/sha256.{h,c}`（**vendor**） | S1-1 依赖 | ✅ 主仓 `impl/crypto/sha256` 抄本；KAT v1 十二向量对拍；**自研 `wd_sha256` 已删** |
| **链式内核** | `src/aicu_seal.{h,c}`（**vendor**） | 治理轮 | ✅ 主仓 `impl/seal` 抄本；`aicu_seal_chain_hash` 是唯一链式哈希入口 |
| 自包含 CRC-32 | `src/wd_crc32.{h,c}` | S1-2/3 依赖 | ✅ 已实现 + 测试（IEEE 802.3 反射式，运行时建表；检查值 0xCBF43926） |
| 锚点 | `src/wd_anchor.{h,c}` | S1-3 | ✅ 已实现 + 测试（双槽 ping-pong + CRC 提交点；撕写回退旧锚点；残留 ~2^-32 记账 TASKS §5） |
| **锚点契约适配** | `src/wd_anchor_backend.{h,c}` | 治理轮 | ✅ 新增（实现主仓 `aicu_seal_backend_t`；**双槽语义不变**，另见下方「为什么不是替换」） |
| 直写持久化区 | `src/wd_dwregion.{h,c}` | S1-2 | ✅ 已实现 + 测试（日志结构 append-only；提交点 = 锚点；303 断言含掉电矩阵） |
| 虚拟总线 | `src/wd_vbus.{h,c}` | S1-4 | ✅ 已实现 + 测试（**唯一写入口** `wd_vbus_seal`；降级只读纪律；verify 双查含洞型） |
| 见证记录格式 | `src/wd_record.{h,c}` | S1-N3 | ✅ 已实现 + 测试（56B 定长 + 变长负载；线格式无 float，一律 ×100 定点） |
| 升级阶梯 | `src/wd_escalate.{h,c}` | S1-N1 | ✅ 已实现 + 测试（逐级收紧判据表；通知/应答 44B 定长；应答是 append-only 新记录） |
| 移交数据包 | `src/wd_handover.{h,c}` | S1-N2 | ✅ 已实现 + 测试（96B 头 + 帧区原样字节；封印双锚防抽条截尾） |
| **见证会话** | `src/wd_session.{h,c}` | **S1 集成** | ✅ 已实现 + 测试（设备运行期唯一住链路径；841 断言含掉电重启） |
| **域总线桥接** | `src/wd_bus_endpoint.{h,c}` | 治理轮（S3 前置） | ✅ 新增（bridge 层：`PING`/`STATUS`/`ACK`/`RECLAIM`；四层分离见头注释） |
| **通知投递端口** | `src/wd_notify_port.{h,c}` | S1 补口（送达≠应答） | ✅ 新增（重试状态机：3 次 / 退避 ×2；**不入链、不产生 ACK**；零平台依赖，真 HTTP/BLE 由 `wd_notify_send_fn` 回调注入） |
| 总线协议纯函数 | `src/aicu_bus_handler.{h,c}`（**vendor**） | 治理轮 | ✅ 主仓 `impl/bus` 抄本（hex / 精确 cmd token / 事件→JSON） |
| 传输抽象 | `src/aicu_port.h`（**vendor**，接口） | 治理轮 | ⚪ 接口就位（真机走 BLE GATT，`port_mem` 未引入） |
| 阈值契约 | `src/wd_contract.{h,c}` | S2-1 | ⚪ 占位 |
| 双视图 | `src/wd_view.{h,c}` | S2-2 | ⚪ 占位 |
| 取证/年检口 | `src/wd_svcport.{h,c}` | S3 | ⚪ 占位 |

### 为什么 `wd_vbus` / `wd_anchor` 没有被"统一"掉（治理轮分类铁律）

| 模块 | 真实职责 | 不能替换的理由 |
|---|---|---|
| `wd_vbus` | **存储语义总线**：唯一写入口 + 降级只读 + 两阶段验证（链式 replay + 连续性查洞） | 主仓 `aicu_bus_handler` 是 **HTTP/JSON 纯函数层**，零存储语义。两者不同层；替换等于掏空唯一写入口 |
| `wd_anchor` | **掉电保护锚点**：双槽 ping-pong + CRC 提交点 + seq 单调防回退 | 主仓 `aicu_seal_file` 是**单槽 48B 裸落盘**，主仓刻意不做掉电保护。替换等于把 303 断言的掉电矩阵保障降级 |

处置：**语义完全保留**，只把哈希内核换成主仓母版（`aicu_seal_chain_hash`），
并给锚点加一层 `aicu_seal_backend_t` 适配（`wd_anchor_backend`），让主仓封印代码能读它。

## 构建与测试

工具链：任意 C11 编译器。Windows 用 WinLibs 的 `mingw32-make` + gcc（已实测）；
Linux/CI 用 `make`。

```bash
cd fw

make testall        # 编译全部 13 个测试程序
make testrun        # 编译并顺序运行，任一红即停 → 期望末行 "ALL GREEN"
make seal_equiv     # 只编译「哈希内核字节等价自证」
./seal_equiv        # → 35 checks（golden 对拍 + 流式/一次性 + 链级 A/B）
make anchor_backend # 锚点契约适配 → 54 checks
make endpoint       # 域总线桥接 → 50 checks
make clean
```

Windows 上 `.exe` 后缀与清理命令按 `$(OS)` 自动切换；`make testrun` 的每条运行
独立成行，不依赖平台 shell 特性。

**语法检查（占位代码必须能编译）**：

```bash
gcc -fsyntax-only -std=c11 -Wall -Wextra -I src -I specs src/wd_*.c
```

当前结果：**通过，零警告**（`-Wall -Wextra`）。

## 主仓 vendoring 纪律

本仓**不跨仓 include**（CONSTRAINTS §一.1）。需要主仓的实现时，用 vendor 抄本：

```powershell
# 在容器主仓目录（aicu-ss）下：
powershell -File scripts/vendor_impl.ps1 -Command sync   -OnlyRepos aicu-app-watchdog/fw
powershell -File scripts/vendor_impl.ps1 -Command verify -OnlyRepos aicu-app-watchdog/fw
# → "VERIFY OK (1 repo(s), 29 file mapping(s))"
```

- `impl/MANIFEST.txt` 的 `[targets]` 段登记「主仓路径 | 子仓 | 落地路径」；
  watchdog 的 29 条映射与理由写在该段注释里（含上面两条「不替换」的分类决定）。
- `.vendor/impl.lock` 锁每个抄本的 SHA-256。**改抄本 = 改主仓母版**；
  在子仓内改抄本会让 `verify` 红，这是设计意图，不是噪音。
- 字节等价铁律：哈希/SHA 相关替换必须先用 `seal_equiv --emit` 生成 golden、
  再做替换、再验 golden 一字不变。当前 golden 见 `tests/kat/seal-golden.txt`。

## 上板构建注意（待新硬件）

旧 sketch 已归档到 `_archive/rcc14dog-legacy/rcc14dog.ino`（含旧 SD_MMC 介质适配与
串口 `ACK` / `RECLAIM` / `WITNESS` 命令；与新 `wd_bus_endpoint` 的指令面有重叠，
新硬件就位时以 `wd_bus_endpoint` 为准重写）。归档前的实测结论见该文件头注释与
`TASKS.md` §6。

新 sketch 须把下列 `.c` 一并加入编译（include 闭包 + 链接闭包实测得出；
Arduino IDE 不会自动编译 sketch 目录外的 `.c`）：

```
sha256.c  aicu_seal.c  aicu_seal_file.c  aicu_bus_handler.c
wd_physic.c  ble_parse.c  ble_spo2.c  wd_time.c  wd_crc32.c
wd_chain.c  wd_anchor.c  wd_anchor_backend.c  wd_dwregion.c  wd_vbus.c
wd_record.c  wd_escalate.c  wd_handover.c  wd_session.c  wd_bus_endpoint.c
```

⚠️ 注意 `ble_hrm_parse` 声明在 `ble_heart_data.h`、定义在 `ble_parse.c`——只跟 include 会漏。

## 技术债：SD_MMC/FAT 介质路径（S1 集成收口记账，随旧 sketch 归档）

- **erase = 写 0xFF 模式**：FAT 无块擦除原语，扫描恢复把 0xFF 当写前沿；
  新建文件全 0 会被判「坏 magic 写到一半」，故首次创建后必须预填 0xFF。
- **随机 offset 写必须 `"r+"` 打开**：ESP32 FS 的 `FILE_WRITE` 带 `O_APPEND`，会破坏帧区顺序写。
- **掉电半落盘窗口比裸分区大**：产品级应换 raw 分区或掉电安全 FS。
- **容量**：64KB 直写区 ≈ 430 样本 @1Hz（每帧约 152B）；`NO_SPACE` 后只读，
  `RECLAIM` 回收（序号全局单调不回退）。
- **未经 bench**：整条 SD 路径未上硬件验证。

## 约束提醒

实现时不得违反开发计划「§4 关键设计约束」，尤其：

- 写入必须 **append-only**
- 必须有**锚点**（否则 TF 卡掉电断链）
- 不得叫"模拟内存"，叫「直写持久化区 / B 区」
- **base 必须 OS 不可达**（否则双视图失效）
- 未实现函数一律返回 `WD_ERR_NOT_IMPLEMENTED`，**禁止**返回 `WD_OK`（占位规范）
