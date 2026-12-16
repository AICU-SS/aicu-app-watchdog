# html/ — 调试台（真状态机，不是 mock 随机）

```bash
cd html
node web/serve.js            # 默认 3000；或 node web/serve.js 3912
# 浏览器打开 http://127.0.0.1:3000/
node tests/run_all.js        # 652 断言，末行「全绿」
```

## 这是什么

`core/` 里跑的是**固件那套政策的 JS 版**：判决核（`wd_physic`）、升级阶梯
（`wd_escalate`）、见证会话发射政策（`wd_session`）、指令面（`wd_bus_endpoint`）。
调试台让这些政策在浏览器里**可观察、可回放**——哪一帧让链上多出一条 ALARM、
哪一刻发出 L2 通知、应答后为什么不再重发。

**前端不产哈希**。`witness-chain.js` 里的 `head` 恒为 `null`，界面上显示为「—」。
字节等价的证据在固件侧（`fw/tests/kat/seal-golden.txt` + 35 断言对拍），不在这里。
前端若也实现一份 SHA-256，调试台就会变成第三份「真理」，两份实现各自漂移。

## 目录

```
html/
├── core/
│   ├── schema.js              枚举/常量：逐字抄 fw 头文件，PROVENANCE 标来源
│   ├── watchdog-physic.js     判决核：差分 + 积分 + 自适应阈值 + 分级 + 两条解除路径
│   ├── watchdog-escalate.js   判据表求值（与表顺序解耦）+ 超时判定（保守口径）
│   ├── witness-chain.js       记录发射顺序模拟（seq 单调；hash=null）
│   ├── watchdog-fsm.js        会话状态机：TELEMETRY/ALARM/NOTIFY/ACK 发射政策
│   ├── mock-bus.js            协议级模拟器：PING/STATUS/ACK/RECLAIM（含拒绝面）
│   ├── bus-client.js          传输层二选一（进程内 / HTTP）
│   └── notify-sender.js       通知投递器：重试/退避（与 fw wd_notify_port 同政策，**不入链、不产生 ACK**）
│   └── write-arbiter.js       写权仲裁（W2 租约）：优先级/抢占/token 换代/过期幂等，**不写链**
├── web/
│   ├── serve.js               零依赖 node 服务器：静态 + 四个会话 API + 四个通知投递 API
│   ├── index.html             调试台（状态面板 / 判决场 / 采样注入 / 指令面板 / 事件流 / 记录表）
│   ├── app.js                 外壳：把 core 接到界面（不自己算任何判决）
│   └── style.css
└── tests/
    ├── harness.js             极简断言器（输出 `# pass N / M`）
    ├── test_schema.js         schema 与 fw 头文件**逐值对拍**（真解析头文件）
    ├── test_escalate.js       求值矩阵 / 乱序表 / 超时四刻面 / 应答方式守卫
    ├── test_physic.js         手算序列 + 拒载不改状态 + 两条解除 + 定点化
    ├── test_fsm.js            发射政策 + 降级只读 + 锁死态 + 默认表可达性回归
    ├── test_witness_chain.js  记录链模拟：seal/sync/reclaim/counts 直接面（拒写/单调/提交点/自愈）
    ├── test_mock_bus.js       指令面 1:1（含「畸形参数不猜」）
    ├── test_bus_client.js     传输层二选一：进程内委托 / HTTP 端点与响应归一化
    ├── test_notify_sender.js  投递器（校验拒发 / 重试退避 / 全败 / 送达≠应答）
    ├── test_write_arbiter.js  写权仲裁（同持有者续租 / 同级不回抢 / 抢占换代 / 过期幂等 / 旧 token 拒写）
    ├── test_page.js           接线静态校验（id 拼错 / 脚本漏引 / 顺序错）
    ├── e2e_http_test.js       真 HTTP：静态 + 会话 API + 投递→回执→ACK 三段闭环
    └── run_all.js             汇总
```

core/ 模块写成「node 用 `module.exports`、浏览器挂 `window.Wd*`」双出口，同一份
文件两边都用；**不引入打包器**——调试台看到的状态机就是测试里跑的那一份。
（浏览器 classic script 共享全局作用域，故每个模块外面套了 IIFE；不套会直接
`Identifier 'S' has already been declared`，这是踩过的坑。）

## 指令面：跟随 watchdog 本地表，不硬套总线五条

| 指令 | 行为 |
|---|---|
| `PING` | 摘要（device_ts_ms / read_only / head_seq / sealed / head） |
| `STATUS` | 会话统计（esc_level / pending_notify_seq / 四类记录数） |
| `ACK <hex64> <method>` | 应答待应答通知（method 只认 1/2/4） |
| `RECLAIM <upto_seq>` | 运维回收，降级只读的唯一自愈出口 |
| `SET_MODE` / `SET_THRESHOLD` / `ARM` / `DISARM` | **明确拒绝** `unsupported_in_watchdog_domain` |

理由：总线协议那五条是 cane/tomato 的运营语义，watchdog 没有「布防」，有的是
「看护会话」。静默接受 = 前端以为有人管，实际没人管。

采样注入**不走总线**（固件里样本由 `.ino` 主循环喂），单独走 `/api/sample`；
这是分层事实，不是省事。

## 一个必须说清的口径：判据表帧门限的物理上界

2026-12-15 治理轮曾实测出一个跨层缺陷：原默认表 **L1 要 `below_frames ≥ 20`**，
但判决核在 `below_frames` 到 `release_frames(10)` 就确定性解除并把计数清零；
**L2 要 `alarm=2`（积分 > 25）且 `below ≥ 8`**，而低于阈值期间积分每帧 ×0.9，
从 50 衰减到 25 只需约 7 帧。两条门限与判决核的实际行为互斥 → **默认表一帧都
发不出 NOTIFY**（`tests/test_fsm.js` F5 那段波形当时锁定为 0 条）。

拍板后已按 `release_frames` 口径重定（`fw/src/wd_escalate.c` 与 `schema.js` 逐值对拍）：

| 级 | min_alarm | below_frames | 通道 | 应答超时 |
|---|---|---|---|---|
| L1 | 1 | **6** | APP\|SMS | 120s |
| L2 | 2 | **3** | APP\|SMS\|CALL | 60s |

上界推导（写进 `wd_escalate.c` 头注释，别处不必再猜）：
① 硬上界 = `release_frames - 1`，即 `below_frames` 只能观测到 0..9，`≥10` 永不可达；
② L2 额外上界 = `⌊log(danger_thr/integral_max)/log(integral_decay)⌋ = 6`，
因阈下积分每帧 ×0.9，超过 6 帧就掉出 `danger_thr`。
两端锁死：固件 `fw/tests/test_s1_session.c` **G3e** 用真实判决核动力学跑波形，
断言 L1/L2 都能真触发；前端 `tests/test_fsm.js` **F5** 同构回归 +
`tests/test_schema.js` 直接对 fw 源码算这两个上界。页面因此**不再需要**
「可观察判据表」开关（已移除），打开就是固件默认表。

## 通知投递：发送 → 回执 → ACK 入链（三段，别揉成一段）

通道＝**本机/局域网 webhook**（用户拍板）。四个端点：

| 端点 | 语义 |
|---|---|
| `POST /api/webhook` | 收件端（模拟家属网关）收下通知 → `200 {ok, notify_seq, received_ts}`；`sinkMode=fail` 时回 500 |
| `POST /api/sink-mode` | 切换收件端 `ok` / `fail`（演示失败路径） |
| `GET /api/deliveries` | 收件台账（最近 50 条，含被拒的那些） |
| `POST /api/inbox/ack` | **家属在网关端点确认** → 真的 ACK 写入链（配对 `notify_seq`） |

三件必须钉住的事：

1. **200 只等于「网关收下了」**。`notify-sender.js` 的结果里没有应答态，`notify_seq`
   的 pending 在收件端 200 之后**依然挂着**——送达不是责任事实。
2. **投递不入链**。`head_seq` 在投递前后不变（e2e `E2` 断言）。链是见证记录，投递是传输事实。
3. **收件端状态独立于会话**。`sink.mode` 提为 serve.js 模块级：**实测踩过**——它原在
   `newStack()` 里，点「重置会话」会把「收件端故障」悄悄改回「可用」，失败路径演示不出来
   （e2e `E8` 已锁）。网关是与会话无关的实体，会话重置不该动它。

页面侧另有一处架构修正：`app.js` 改为**薄客户端**（不再自建 Session/chain），
状态机、链、收件端全在 node 侧同一份 stack 里——否则页面链与 node 链各算 seq，
「发通知 → 投递 → 确认」三段对不上号。

## 写权：谁有权改阈值（本域是安全属性，不是可用性属性）

冲突最坏结果不是"灯变错色"，而是**"阈值被另一方悄悄改宽，该报没报"**，事后无法解释
（规约见 `doc/🔵-physical/03-资源占用与共享-规约.md` §3/§4/§5.1）。

`core/write-arbiter.js` 的口径：

| 项 | 取值 | 理由 |
|---|---|---|
| 持有者 | `NONE < REMOTE < LOCAL < SAFETY` | 手机 < 本机动作 < 安全通道；SAFETY 可抢不可被抢 |
| 租约 | 默认 30s | 断链察觉是 10–30s 级；秒级租约只会把人踢烦 |
| 同级 | `BUSY` 拒绝，**状态零改动** | BLE 只有一个槽位，两台手机不许同时写 |
| 抢占/过期 | `TAKEOVER` / `EXPIRE`，**token +1** | 旧 token 写入一律 `STALE_TOKEN`（覆盖 ≠ 成功） |
| 交还 | `HANDBACK`，token +1 | 过期/被顶替的 token 不能替下一个人交权 |

两点必须说清：

1. **仲裁不在固件**。固件只"按当前生效参数判决 + 记下参数变更"，不判"谁有权改"——
   让判决核兼任仲裁者，等于把改策略变成重烧固件（规约 §4）。
2. **写权事件暂不入链**。现有记录类型只有 ALARM/NOTIFY/TELEMETRY（`wd_record.h`），
   写权事件要入链得固件先加记录类型——那是链格式变更，前端**不擅自假装已经有了**。
   现在事件只走 `onEvent` 回调进调试台事件流，链上不出现。

调试台面板可直接演示：手机A 取得 → 手机B 申请被拒 → 本机抢占 → 用手机A 的旧 token
「试写阈值」当场红。**这一条要能亲眼看到，而不是相信文档。**

## 验收（本级自证）

- `node tests/run_all.js` → **652 断言 / 11 套件全绿**（103/30/40/96/57/63/26/51/48/86/52）
- `schema.js` 每个常量都由 `test_schema.js` 解析 `fw/src/*.h|c` 对拍（头文件改而前端没跟即红）
- 真浏览器实跑（2026-12-15 重定默认表后复验）：跑一段波形 → `head_seq=24`、
  `TELEMETRY 20 / ALARM 3 / NOTIFY 1 / ACK 0`（旧 20/8 表下同样波形是 `NOTIFY 0`），
  ALARM 只在 lv 0→1→2 跃迁处出现，`STATUS` 给出 `esc_level=2`、
  `pending_notify_seq=22`（L2 通知挂在 seq 22）；`ACK <hex64> 1` → `ret=0`、`head_seq=25`；
  `ARM 1` → `ret=-2 unsupported_in_watchdog_domain`。
- 真浏览器实跑（2026-12-15 通知投递）：同一波形 → `NOTIFY L2 seq=22` →
  `投递送达（试 1 次，收件端 2xx）`，`/api/deliveries` 记 `收下 200 seq=22 L2 ch=7`，
  `pending_notify_seq` **仍为 22**（200 ≠ 应答）；点「家属确认」→ ACK 入链 `seq=25`、
  `ack#22` 配对、pending 归零、`ACK 1`。收件端设为故障后同一波形 →
  `投递失败（试 3 次，最后错误 500）`，三次 500 全留痕、pending 保持 22、链上**没有** ACK。
