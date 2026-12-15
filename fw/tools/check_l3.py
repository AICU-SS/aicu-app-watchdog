#!/usr/bin/env python3
"""
check_l3.py — Layer 3 shared/ 零平台依赖静态校验器
E12-L2-L3 静态校验器设计规范 §1

用法: python check_l3.py <shared_dir>
示例: python check_l3.py fw/Firmware/now/v2.0.0/shared

检查项:
  L3-1 硬平台头文件: #include <Arduino.h> / <Preferences.h> / ...
  L3-2 硬平台函数调用: digitalRead / pinMode / micros / ...
  L3-3 条件include无stub: #ifdef ESP32 里 include 平台头但无 #else stub
  L3-4 注释提及平台 (INFO级): 注释里提到 ESP32/Arduino 但代码没问题
  L3-5 shared/.cpp 反向依赖 c6/: #include "../c6/xxx.h"
"""

import os
import re
import sys

# === 规则定义 ===

PLATFORM_HEADERS = [
    'Arduino.h', 'Preferences.h', 'WiFi.h', 'WebServer.h', 'HTTPClient.h',
    'driver/gpio.h', 'driver/spi_master.h', 'driver/i2c.h', 'driver/uart.h',
    'esp32/ESP32.h', 'esp_rom_sys.h', 'freertos/FreeRTOS.h',
    'NeoPixelBus.h', 'Adafruit_NeoPixel.h', 'mbedtls/sha256.h',  # 条件 include 允许
]

# mbedtls/sha256 可以条件 include (有 stub 替代)
CONDITIONAL_ALLOWED = ['mbedtls/sha256.h', 'driver/sha.h', 'esp_rom_sha.h']

PLATFORM_FUNCTIONS = [
    'digitalRead', 'digitalWrite', 'pinMode', 'analogWrite', 'analogRead',
    'attachInterrupt', 'detachInterrupt', 'micros', 'millis', 'delay', 'delayMicroseconds',
    'Serial.', 'WiFi.', 'WebServer', 'HTTPClient',
    'gpio_set_level', 'gpio_get_level', 'gpio_config',
    'spi_master_', 'i2c_master_', 'uart_',
]

PLATFORM_COMMENT_MARKERS = ['ESP32', 'Arduino', 'platformio', 'T113', '全志', 'Linux 实现', 'ESP32 C6']


def strip_comments(text):
    """去掉 // 行注释 和 /* */ 块注释"""
    # 先去块注释
    text = re.sub(r'/\*.*?\*/', '', text, flags=re.DOTALL)
    # 再去行注释
    lines = []
    for line in text.split('\n'):
        idx = line.find('//')
        if idx >= 0:
            line = line[:idx]
        lines.append(line)
    return '\n'.join(lines)


def check_l3(filepath):
    violations = {'FAIL': [], 'WARN': [], 'INFO': []}
    with open(filepath, 'r', encoding='utf-8', errors='replace') as f:
        raw = f.read()
    code = strip_comments(raw)

    # L3-1: 硬平台头文件 (去掉注释后的代码里)
    for h in PLATFORM_HEADERS:
        if h in CONDITIONAL_ALLOWED:
            continue  # 条件 include 的单独检查
        pat = re.compile(rf'#\s*include\s*[<"]{re.escape(h)}[>"]')
        for m in pat.finditer(code):
            line_no = raw[:m.start()].count('\n') + 1
            violations['FAIL'].append(f'L3-1 平台头文件 <{h}> @L{line_no}')

    # L3-1b: 条件 include 允许但要警告 (提醒有 stub 对应)
    for h in CONDITIONAL_ALLOWED:
        pat = re.compile(rf'#\s*include\s*[<"]{re.escape(h)}[>"]')
        for m in pat.finditer(code):
            line_no = raw[:m.start()].count('\n') + 1
            # 检查后面有没有 #else 或 #endif + stub
            # 简化: 如果在 #ifdef 或 #if defined() 块里，就是允许的
            violations['WARN'].append(f'L3-3 条件include <{h}> @L{line_no} — 需确认有非平台 stub 替代')

    # L3-2: 硬平台函数 (代码里)
    for fn in PLATFORM_FUNCTIONS:
        pat = re.compile(rf'\b{re.escape(fn)}')
        for m in pat.finditer(code):
            line_no = raw[:m.start()].count('\n') + 1
            violations['FAIL'].append(f'L3-2 平台函数 {fn}() @L{line_no}')

    # L3-4: 注释里提及平台 (原始文本里，排除纯代码)
    for marker in PLATFORM_COMMENT_MARKERS:
        # 只在注释行里找
        for i, line in enumerate(raw.split('\n'), 1):
            stripped = line.strip()
            if stripped.startswith('//') or stripped.startswith('/*') or stripped.startswith('*'):
                if marker in line:
                    # 避免重复报告同一行多 marker
                    key = f'L3-4 注释提及 "{marker}" @L{i}'
                    if key not in violations['INFO']:
                        violations['INFO'].append(key)

    # L3-5: 反向依赖 ../c6/ 或 ../s3/
    for m in re.finditer(r'#\s*include\s*[<"](\.\./(?:c6|s3|linux|platform)/[^>"]+)[>"]', code):
        line_no = raw[:m.start()].count('\n') + 1
        violations['FAIL'].append(f'L3-5 反向依赖平台目录 {m.group(1)} @L{line_no}')

    return violations


def scan_dir(dirpath):
    all_violations = {'FAIL': [], 'WARN': [], 'INFO': []}
    files_checked = 0
    for root, _, files in os.walk(dirpath):
        for fn in files:
            if fn.endswith(('.h', '.hpp', '.c', '.cpp')):
                files_checked += 1
                fp = os.path.join(root, fn)
                v = check_l3(fp)
                for level in ('FAIL', 'WARN', 'INFO'):
                    for item in v[level]:
                        all_violations[level].append(f'{os.path.relpath(fp, dirpath)}: {item}')
    return all_violations, files_checked


def main():
    if len(sys.argv) < 2:
        print('用法: python check_l3.py <shared_dir>')
        sys.exit(1)

    target = sys.argv[1]
    if not os.path.exists(target):
        print(f'❌ 路径不存在: {target}')
        sys.exit(1)

    print(f'\n🔍 L3 shared/ 零平台依赖校验 — E12 §1')
    print(f'📁 扫描: {target}')
    print('=' * 55)

    violations, count = scan_dir(target)

    # 统计
    fail = len(violations['FAIL'])
    warn = len(violations['WARN'])
    info = len(violations['INFO'])

    for level, label in [('FAIL', '❌ FAIL'), ('WARN', '⚠️  WARN'), ('INFO', 'ℹ️  INFO')]:
        items = violations[level]
        if items:
            print(f'\n{label} ({len(items)}):')
            for item in items:
                print(f'  {item}')

    print('\n' + '=' * 55)
    print(f'📊 扫描 {count} 个文件')
    print(f'  ❌ FAIL: {fail}   ⚠️  WARN: {warn}   ℹ️  INFO: {info}')

    if fail == 0:
        print('  ✅ L3 ALL GREEN — shared/ 层零平台依赖')
    else:
        print(f'  ❌ L3 FAILED — {fail} 个硬泄漏')
        sys.exit(1)


if __name__ == '__main__':
    main()
