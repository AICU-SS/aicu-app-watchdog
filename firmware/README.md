# firmware/ — 固件实现

按 [docs/开发计划-AI具身见证链.md](../docs/开发计划-AI具身见证链.md) 推进。
**当前状态：占位阶段**（接口已定，实现未填）。

## 目录

- `inc/` — 头文件（接口声明）
- `src/` — 实现（当前为存根，一律返回 `WD_ERR_NOT_IMPLEMENTED`）

## 模块状态

| 模块 | 头文件 | 实现 | 阶段 | 状态 |
|---|---|---|---|---|
| 公共类型 | `inc/wd_types.h` | — | S1 | ✅ 已定（仅类型/常量） |
| 链式哈希 | `inc/wd_chain.h` | `src/wd_chain.c` | S1-1 | ⚪ 占位 |
| 直写持久化区 | `inc/wd_dwregion.h` | `src/wd_dwregion.c` | S1-2 | ⚪ 占位 |
| 锚点 | `inc/wd_anchor.h` | `src/wd_anchor.c` | S1-3 | ⚪ 占位 |
| 虚拟总线 | `inc/wd_vbus.h` | `src/wd_vbus.c` | S1-4 | ⚪ 占位 |
| 阈值契约 | `inc/wd_contract.h` | `src/wd_contract.c` | S2-1 | ⚪ 占位 |
| 双视图 | `inc/wd_view.h` | `src/wd_view.c` | S2-2 | ⚪ 占位 |
| 取证/年检口 | `inc/wd_svcport.h` | `src/wd_svcport.c` | S3 | ⚪ 占位 |

## 语法检查

占位代码必须能编译。已验证：

```bash
export PATH="/c/msys64/ucrt64/bin:$PATH"
cd firmware
gcc -fsyntax-only -std=c11 -Wall -Wextra -Wpedantic -Iinc \
    src/wd_chain.c src/wd_dwregion.c src/wd_anchor.c src/wd_vbus.c \
    src/wd_contract.c src/wd_view.c src/wd_svcport.c
```

当前结果：**通过，零警告**。

## 历史遗留占位（未填充，S0 统一处理）

`inc/` 与 `src/` 下另有一批历史占位文件**仍为 0 字节**：

- `inc/`: `baseline_gradient_fit.h`、`ble_heart_data.h`、`dynamic_damping_ctrl.h`、`math_derivatrive_calc.h`、`threahold_integral_alarm.h`
- `src/`: `alarm_trigger_logic.c`、`ble_parse.c`、`discrete_derivative.c`、`impedance_adjust.c`、`main.c`、`time_integral_accum.c`

这些文件**暂不填充**——S0 阶段要决定是否重命名（其中 `math_derivatrive_calc.h`、`threahold_integral_alarm.h` 含拼写错误），重命名须同步更新引用，属 S0-1 范围。现在填充会造成返工。

## 约束提醒

实现时不得违反开发计划「§4 关键设计约束」的 8 条，尤其：

- 写入必须 **append-only**
- 必须有**锚点**（否则 TF 卡掉电断链）
- 不得叫"模拟内存"，叫「直写持久化区 / B 区」
- **base 必须 OS 不可达**（否则双视图失效）
