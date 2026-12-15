# fw/Makefile - aicu-app-watchdog 固件（判决核 + 见证链）构建与测试
#
# 结构（2026-12-15 治理轮起）：
#   src/   扁平源码（含头文件；inc/ 已废弃）
#   specs/ 主仓 specs/ 的 verbatim 抄本（vendor_impl.ps1 管理，勿手改）
#   sim/   零硬件依赖的桩（假介质 / harness）
#   tests/ 单元测试（纯 C99/C11，gcc 直接编，node 不参与）
#   .vendor/impl.lock  抄本 sha256 锁（vendor_impl.ps1 生成）
#
# 用法：
#   make testall        编译全部测试
#   make testrun        编译并顺序运行全部测试（任一红即停）
#   make seal_equiv     单跑「哈希内核字节等价」自证
#   make endpoint       单跑 wd_bus_endpoint 域桥接测试
#   make clean
#
# Windows：WinLibs 的 mingw32-make 可直接用（本仓在 Windows 上以
#   `mingw32-make testrun` 验证；EXE 后缀与清理命令按平台自动切换）。
# Linux/CI：`make testrun`。

# make 内建 CC=cc 会抢先于 ?= 生效，故按 origin 判断后再定（跨平台）
ifeq ($(origin CC),default)
CC := gcc
endif
CFLAGS  ?= -std=c11 -Wall -Wextra -O2 -Isrc -Ispecs -Isim
LDFLAGS ?=

ifeq ($(OS),Windows_NT)
EXE := .exe
else
EXE :=
endif

# ---- 模块对象（按依赖闭包分组，测试只链接自己需要的）----------------------
CRYPTO   := src/sha256.o
SEALIMPL := src/aicu_seal.o src/aicu_seal_file.o
BUSIMPL  := src/aicu_bus_handler.o
CHAIN    := src/wd_chain.o $(SEALIMPL) $(CRYPTO)
ANCHOR   := src/wd_anchor.o src/wd_crc32.o
REGION   := src/wd_dwregion.o
VBUS     := src/wd_vbus.o
RECORD   := src/wd_record.o
ESC      := src/wd_escalate.o
HANDOVER := src/wd_handover.o
PHYSIC   := src/wd_physic.o
TIME     := src/wd_time.o
BLE      := src/ble_parse.o
SPO2     := src/ble_spo2.o
SESSION  := src/wd_session.o
ENDPOINT := src/wd_bus_endpoint.o
ADAPTER  := src/wd_anchor_backend.o

.PHONY: all testall testrun check clean seal_equiv endpoint help

all: testall

# ---- 静态校验（E12 规范）---------------------------------------------------
# L3 shared/ 零平台依赖 + L2 pinout 规则
# 要求本地有 python3；CI 环境 apt install python3 即可
check:
	@echo "🔍 L3 shared/ 零平台依赖校验 (E12 §1)..."
	@python3 tools/check_l3.py src/ || (echo "❌ L3 FAIL" && exit 1)
	@echo "✅ L3 ALL GREEN"
	@echo "🔍 L2 pinout 规则校验 (E12 §2)..."
	@python3 tools/check_l2.py ../doc/🔵-physical/pinout-C6.json || (echo "❌ L2 FAIL" && exit 1)
	@echo "✅ L2 ALL GREEN"
	@echo "✅ E12 静态校验全绿"

# ---- 单测目标 --------------------------------------------------------------
test_s0: tests/test_s0.o $(PHYSIC) $(BLE) $(TIME)
	$(CC) $(CFLAGS) -o $@$(EXE) $^

test_s1: tests/test_s1.o $(CHAIN) $(CRYPTO)
	$(CC) $(CFLAGS) -o $@$(EXE) $^

test_s1_crc_anchor: tests/test_s1_crc_anchor.o $(ANCHOR) $(CHAIN) $(CRYPTO)
	$(CC) $(CFLAGS) -o $@$(EXE) $^

test_s1_dwregion: tests/test_s1_dwregion.o $(ANCHOR) $(REGION) $(CHAIN) $(CRYPTO)
	$(CC) $(CFLAGS) -o $@$(EXE) $^

test_s1_record: tests/test_s1_record.o $(RECORD) $(ANCHOR) $(REGION) $(CHAIN) $(CRYPTO)
	$(CC) $(CFLAGS) -o $@$(EXE) $^

test_s1_escalate: tests/test_s1_escalate.o $(ESC) $(RECORD) $(ANCHOR) $(REGION) $(CHAIN) $(CRYPTO)
	$(CC) $(CFLAGS) -o $@$(EXE) $^

test_s1_handover: tests/test_s1_handover.o $(HANDOVER) $(RECORD) $(ESC) $(ANCHOR) $(REGION) $(CHAIN) $(CRYPTO)
	$(CC) $(CFLAGS) -o $@$(EXE) $^

test_s1_vbus: tests/test_s1_vbus.o $(ANCHOR) $(REGION) $(CHAIN) $(CRYPTO) $(VBUS)
	$(CC) $(CFLAGS) -o $@$(EXE) $^

test_s1_session: tests/test_s1_session.o $(SESSION) $(RECORD) $(ESC) $(HANDOVER) $(PHYSIC) \
                 $(VBUS) $(REGION) $(ANCHOR) $(CHAIN) $(CRYPTO) $(TIME)
	$(CC) $(CFLAGS) -o $@$(EXE) $^

test_spo2: tests/test_spo2.o $(SPO2)
	$(CC) $(CFLAGS) -o $@$(EXE) $^

# 通知投递端口：只有重试状态机，零平台依赖（真 HTTP/BLE 由 send 回调注入）
test_notify_port: tests/test_notify_port.o src/wd_notify_port.o
	$(CC) $(CFLAGS) -o $@$(EXE) $^

main_test: tests/main_test.o $(PHYSIC)
	$(CC) $(CFLAGS) -o $@$(EXE) $^

# 2026-12-15 Phase 4：渠道→量纲匹配（match_source + ambient 组合升级）
test_s1_physic_source: tests/test_s1_physic_source.o $(PHYSIC)
	$(CC) $(CFLAGS) -o $@$(EXE) $^

# 哈希内核字节等价：golden（旧自含内核产出）↔ 主仓 sha256 + aicu_seal_chain_hash，
# 对 KAT 全向量 + 记录形状输入 + 真实封印链逐字节对拍（见 tests/README）
seal_equiv: tests/test_seal_equivalent.o $(CHAIN) $(CRYPTO) $(ANCHOR) $(REGION) $(VBUS) $(SEALIMPL)
	$(CC) $(CFLAGS) -o $@$(EXE) $^

# watchdog 域总线桥接（四层分离的 bridge 层）：
#   endpoint 只经 wd_session 下探，wd_vbus 仍是唯一写入口（不替换）
endpoint: tests/test_bus_endpoint.o $(ENDPOINT) $(BUSIMPL) $(ANCHOR) $(REGION) \
          $(CHAIN) $(CRYPTO) $(VBUS) $(SESSION) $(RECORD) $(ESC) $(HANDOVER) $(PHYSIC) $(TIME)
	$(CC) $(CFLAGS) -o $@$(EXE) $^

# FRAM 双槽锚点 → 主仓 aicu_seal_backend_t 适配层（语义不变，只加契约入口）
anchor_backend: tests/test_anchor_backend.o $(ADAPTER) $(ANCHOR) $(CRYPTO) $(SEALIMPL)
	$(CC) $(CFLAGS) -o $@$(EXE) $^

TESTALL := test_s0 test_s1 test_s1_crc_anchor test_s1_dwregion test_s1_record \
           test_s1_escalate test_s1_handover test_s1_vbus test_s1_session test_spo2 \
           test_notify_port main_test seal_equiv endpoint anchor_backend \
           test_s1_physic_source

testall: $(TESTALL)

# 顺序运行（任一红即停）。每条独立 shell 行，避免依赖平台 shell 特性。
testrun: testall
	@echo "=== test_s0 ==="
	@./test_s0$(EXE)
	@echo "=== test_s1 ==="
	@./test_s1$(EXE)
	@echo "=== test_s1_crc_anchor ==="
	@./test_s1_crc_anchor$(EXE)
	@echo "=== test_s1_dwregion ==="
	@./test_s1_dwregion$(EXE)
	@echo "=== test_s1_record ==="
	@./test_s1_record$(EXE)
	@echo "=== test_s1_escalate ==="
	@./test_s1_escalate$(EXE)
	@echo "=== test_s1_handover ==="
	@./test_s1_handover$(EXE)
	@echo "=== test_s1_vbus ==="
	@./test_s1_vbus$(EXE)
	@echo "=== test_s1_session ==="
	@./test_s1_session$(EXE)
	@echo "=== test_spo2 ==="
	@./test_spo2$(EXE)
	@echo "=== test_notify_port（通知投递重试）==="
	@./test_notify_port$(EXE)
	@echo "=== seal_equiv（哈希内核字节等价）==="
	@./seal_equiv$(EXE)
	@echo "=== anchor_backend（锚点契约适配）==="
	@./anchor_backend$(EXE)
	@echo "=== endpoint（域总线桥接）==="
	@./endpoint$(EXE)
	@echo "=== test_s1_physic_source（渠道→量纲匹配）==="
	@./test_s1_physic_source$(EXE)
	@echo "=== ALL GREEN ==="

# Windows 上没有 make 能直接 CreateProcess 的 rm；交给 cmd 内建 del，
# 前置 '-' 表示缺失文件不算失败（首轮构建后才有产物）
ifeq ($(OS),Windows_NT)
clean:
	-cmd /c "del /q /f *.exe 2>nul"
	-cmd /c "del /q /f src\*.o 2>nul"
	-cmd /c "del /q /f tests\*.o 2>nul"
	-cmd /c "del /q /f sim\*.o 2>nul"
else
clean:
	rm -f $(TESTALL) main_test seal_equiv endpoint \
	      src/*.o tests/*.o sim/*.o
endif

help:
	@echo "make testall | testrun | seal_equiv | endpoint | clean"
