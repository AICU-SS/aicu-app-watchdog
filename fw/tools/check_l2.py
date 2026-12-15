#!/usr/bin/env python3
"""
check_l2.py — Layer 2 pinout.json 静态校验器
E12-L2-L3 静态校验器设计规范 §2

用法: python check_l2.py <pinout.json>
示例: python check_l2.py doc/🔵-physical/pinout-C6.json

检查项:
  L2-1 Strapping 冲突: Level N ∩ strapping 非空 → FAIL
  L2-2 Flash 冲突: Level N ∩ flash 非空 → FAIL
  L2-3 USB/JTAG 冲突: Level N ∩ (usb ∪ jtag) 非空 → WARN
  L2-4 Level 间重叠: Li ∩ Lj (i≠j) 非空 → FAIL
  L2-5 控制器数超限: chip.controllers.spi < 需求独立总线 → WARN
  L2-6 GPIO 越界: 任何 pin > chip.total_gpio → FAIL
"""

import json
import sys
from itertools import combinations


def flatten_gpios(level_mapping):
    """把 level_mapping 里所有 list/object 的 GPIO 拉平成一个 dict: {level: [gpio, ...]}"""
    result = {}
    for level, value in level_mapping.items():
        pins = set()
        if isinstance(value, list):
            pins = set(value)
        elif isinstance(value, dict):
            pins = set(v for v in value.values() if isinstance(v, int))
        elif isinstance(value, int):
            pins = {value}
        if pins:
            result[level] = pins
    return result


def run_checks(data):
    chip = data['chip']
    reserved = chip['reserved']
    controllers = chip['controllers']
    level_map = flatten_gpios(data['level_mapping'])

    fail = []
    warn = []

    # L2-1: Strapping 冲突
    strapping = set(reserved.get('strapping', []))
    for level, pins in level_map.items():
        bad = pins & strapping
        if bad:
            fail.append(f'L2-1 Strapping 冲突: {level} ∩ strapping = {bad}')

    # L2-2: Flash 冲突
    flash = set(reserved.get('flash', []))
    for level, pins in level_map.items():
        bad = pins & flash
        if bad:
            fail.append(f'L2-2 Flash 冲突: {level} ∩ flash = {bad}')

    # L2-3: USB/JTAG 冲突
    usb = set(reserved.get('usb', []))
    jtag = set(reserved.get('jtag', []))
    for level, pins in level_map.items():
        bad = pins & (usb | jtag)
        if bad:
            warn.append(f'L2-3 USB/JTAG 冲突: {level} ∩ (usb∪jtag) = {bad} (可回收，WARN)')

    # L2-4: Level 间重叠
    for (la, pa), (lb, pb) in combinations(level_map.items(), 2):
        overlap = pa & pb
        if overlap:
            fail.append(f'L2-4 Level 重叠: {la} ∩ {lb} = {overlap}')

    # L2-5: 控制器数超限 (粗略: 统计带 _bus 后缀的 level 数量)
    spi_bus_count = sum(1 for k in level_map if 'spi_bus' in k.lower())
    i2c_bus_count = sum(1 for k in level_map if 'i2c_bus' in k.lower())
    uart_bus_count = sum(1 for k in level_map if 'uart_bus' in k.lower())

    if spi_bus_count > controllers.get('spi', 99):
        warn.append(f'L2-5 控制器超限: spi 需求 {spi_bus_count} > chip.controllers.spi={controllers.get("spi")} — 需要多 CS 扩展')
    if i2c_bus_count > controllers.get('i2c', 99):
        warn.append(f'L2-5 控制器超限: i2c 需求 {i2c_bus_count} > chip.controllers.i2c={controllers.get("i2c")}')
    if uart_bus_count > controllers.get('uart', 99):
        warn.append(f'L2-5 控制器超限: uart 需求 {uart_bus_count} > chip.controllers.uart={controllers.get("uart")}')

    # L2-6: GPIO 越界
    for level, pins in level_map.items():
        bad = [p for p in pins if p > chip['total_gpio']]
        if bad:
            fail.append(f'L2-6 GPIO 越界: {level} 里 {bad} > total_gpio={chip["total_gpio"]}')

    return fail, warn


def main():
    if len(sys.argv) < 2:
        print('用法: python check_l2.py <pinout.json>')
        sys.exit(1)

    fp = sys.argv[1]
    try:
        with open(fp, 'r', encoding='utf-8') as f:
            data = json.load(f)
    except FileNotFoundError:
        print(f'❌ 文件不存在: {fp}')
        sys.exit(1)
    except json.JSONDecodeError as e:
        print(f'❌ JSON 解析错误: {e}')
        sys.exit(1)

    chip_name = data.get('chip', {}).get('name', 'unknown')
    total_gpio = data.get('chip', {}).get('total_gpio', '?')

    print(f'\n🔍 L2 pinout 静态校验 — E12 §2')
    print(f'📄 pinout: {fp}')
    print(f'💾 芯片: {chip_name} (total_gpio={total_gpio})')
    print('=' * 55)

    # 打印 level_mapping 概览
    print('📋 Level 分配:')
    for level, value in data.get('level_mapping', {}).items():
        if isinstance(value, list):
            print(f'  {level}: {value}')
        elif isinstance(value, dict):
            print(f'  {level}: {value}')

    print('=' * 55)

    fail, warn = run_checks(data)

    # 对比 violations_expected 字段
    expected = data.get('violations_expected', {})
    expected_fails = set(expected.get('fail', []))
    expected_warns = set(expected.get('warn', []))

    actual_fails_set = set(fail)
    actual_warns_set = set(warn)

    # 意外违规 = 实际有但预期没
    unexpected_fails = actual_fails_set - expected_fails
    unexpected_warns = actual_warns_set - expected_warns

    # 已覆盖的预期违规（INFO 显示）
    covered_fails = actual_fails_set & expected_fails
    covered_warns = actual_warns_set & expected_warns

    if covered_fails:
        print('\nℹ️  预期 FAIL (已标注在 violations_expected):')
        for item in sorted(covered_fails):
            print(f'  {item}')

    if covered_warns:
        print('\nℹ️  预期 WARN (已标注在 violations_expected):')
        for item in sorted(covered_warns):
            print(f'  {item}')

    if unexpected_fails:
        print('\n❌ UNEXPECTED FAIL:')
        for item in sorted(unexpected_fails):
            print(f'  {item}')

    if unexpected_warns:
        print('\n⚠️  UNEXPECTED WARN:')
        for item in sorted(unexpected_warns):
            print(f'  {item}')

    if not unexpected_fails and not unexpected_warns:
        print('\n✅ L2 ALL GREEN — 无意外违规')

    print(f'\n📊 结果: ❌ {len(unexpected_fails)} 意外FAIL   ⚠️  {len(unexpected_warns)} 意外WARN'
          f'   (ℹ️ {len(covered_fails) + len(covered_warns)} 已标注预期)')

    sys.exit(1 if unexpected_fails else 0)


if __name__ == '__main__':
    main()
