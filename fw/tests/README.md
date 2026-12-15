# tests/ — 单元测试

纯 C11，gcc 直接编，零外部依赖。介质由 `../sim/fake_media.h` 提供（RAM 介质 +
撕写 / IO 失败注入）。**构建入口只有 `fw/Makefile`**——每条测试头注释里若出现
手写 gcc 命令，那只是历史留痕；以 `make` 为准。

```bash
cd fw
make testrun        # 全部 15 个程序，任一红即停 → 末行 "ALL GREEN"
make test_s1        # 单个编译
./test_s1           # 单个运行（Windows 为 test_s1.exe）
```

## 清单（2447 断言）

| 程序 | 断言 | 覆盖 |
|---|---|---|
| `test_s0.c` | 295 | 判决核 / HRM 解析 / 可信时间（含夜间窗口） |
| `test_spo2.c` | 51 | PLX 0x2A5E：合法包 / SFLOAT 特殊值与越界 / 截断畸形 / 状态位 / 字段跳过 |
| `test_s1.c` | 44 | SHA-256 **KAT v1 十二向量** + 链语义 + 介质重放（KAT 路径 `tests/kat/sha256-v1.txt`） |
| `test_s1_crc_anchor.c` | 73 | CRC-32 检查值 / 锚点 round-trip / ping-pong / seq 单调 / 双槽皆坏 / 两处撕写回退 |
| `test_s1_dwregion.c` | 303 | 直写区：首启引导 / reboot 连续 / 未提交帧丢弃 / NO_SPACE / from_seq / 四类篡改 / 末帧与 sync 撕写 / reclaim 三类 / 锚点伪造四类 |
| `test_s1_record.c` | 60 | 56B 定长记录：版本拒载 / 定点化 / 时钟三态 / 双层 CRC |
| `test_s1_escalate.c` | 178 | 两级判据表逐级收紧 / 通道位 / 应答配对 / 时钟回退保守 |
| `test_s1_handover.c` | 134 | 96B 头 + 帧区原样字节 / 封印双锚 / 全帧区重放验真 / 抽条与篡改关门用例 |
| `test_s1_vbus.c` | 128 | 唯一写入口 / 锚点被擦降级只读 / 提交区损坏锁死（reclaim 也拒）/ 中段洞现形 |
| `test_s1_session.c` | 964 | 记录组装政策 G1–G7 + 五项反向验证 / 应答配对 / 掉电重启集成 |
| `main_test.c` | — | 轨迹演示（打印判决核逐帧状态，不参与 `testrun`） |
| `test_seal_equivalent.c` | 35 | **哈希内核字节等价**（见下） |
| `test_anchor_backend.c` | 54 | 锚点 → `aicu_seal_backend_t` 适配：创世 / 零漂移 / 超界拒绝 |
| `test_bus_endpoint.c` | 50 | bridge 层：首启可写 / 擦锚点降级如实上报 / 运营指令拒绝 / 畸形指令 / RECLAIM 自愈 |
| `test_notify_port.c` | 78 | 通知投递端口：参数拒载 / 首试成功 / 退避 ×2 / 全败记 FAILED / 终态幂等 / **状态枚举无应答态** |

反向验证（删守卫必须精确转红）在各自的提交说明与 `TASKS.md` §6 记账。

## `test_seal_equivalent.c` — 哈希内核换源的证据

治理轮把自研 `wd_sha256` 删掉，换成主仓 `impl/crypto/sha256` + `aicu_seal_chain_hash`。
铁律是**不得改变已封印链的字节流**，所以做了三段证据：

1. 换之前：旧实现 vs 主仓 sha256，19 组边界/填充输入 + 链级 4 步全等；
2. 换之前：用旧实现 `--emit` 产出 `kat/seal-golden.txt` 并入库；
3. 换之后：golden 一字不变（`digest` / `record` / `chain` 三类行）。

现在这个程序每轮构建都跑第 3 段，另外还验「流式分块 vs 一次性」同结果
（`wd_chain_replay` 走流式，`aicu_seal_chain_hash` 走一次性）。

```bash
./seal_equiv             # 验证（golden 缺失即红）
./seal_equiv --emit      # 重新生成 golden —— 只在再次换内核时用，并须人工复核 diff
```

`kat/seal-golden.txt` 是**跨时间的证据**：即使将来两份实现同时改错，它也会红。
**不要为了让它变绿去重新 emit** —— 那等于把「历史封印变了」这件事擦掉。

## `algorithm_verification.md`

判决核逐帧状态与规范依据的验证报告（S0 期产出）。数学流程见
[`doc/🟠-decision/02-数学模型.md`](../../doc/🟠-decision/02-数学模型.md)。
