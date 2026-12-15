// core/mock-bus.js — 协议级模拟器：把「一行文本指令」翻成会话调用，回 JSON
//
// 指令面 1:1 对齐 fw/src/wd_bus_endpoint.c（**不是**总线的五条运营指令）：
//
//   PING                     → {ok, device_ts_ms, read_only, head_seq, sealed, head}
//   STATUS                   → {ok, head_seq, read_only, esc_level, pending_notify_seq,
//                               sealed, telemetry, alarm, notify, ack}
//   ACK <hash-hex64> <method>→ 校验 hex 长度与 method 已知位 → wd_session_ack 语义
//   RECLAIM <upto_seq>       → 降级只读的唯一自愈出口
//
// 拒绝面也照抄固件：
//   · 总线五条（SET_MODE / SET_THRESHOLD / ARM / DISARM）→
//     {"ok":false,"error":"unsupported_in_watchdog_domain"}，返回码 -2
//     ——watchdog 没有「布防」语义，静默接受会让前端以为有人管；
//   · 未知 && 参数畸形 → {"ok":false,"error":"unknown_cmd"} / 返回 -1；
//   · 域执行失败 → {"ok":false,"error":<状态码>}，返回 -2。
//
// 与固件的一处**有意差异**：固件的 head 是 32 字节链哈希的 hex；前端不产哈希，
// 故 head 恒为 null（字段在，值诚实为「不可用」）。前端绝不编一个哈希出来。

'use strict';

// 浏览器里 classic script 共享全局作用域：用 IIFE 把模块内的 const 关起来，
// 否则多个文件都写 const S 会直接 SyntaxError（Identifier 'S' has already been declared）。
(function () {

const S = (typeof require !== 'undefined' && typeof module !== 'undefined') ? require('./schema.js') : window.WdSchema;
const F = (typeof require !== 'undefined' && typeof module !== 'undefined') ? require('./watchdog-fsm.js') : window.WdFsm;

const BUS_CMDS = ['SET_MODE', 'SET_THRESHOLD', 'ARM', 'DISARM', 'PING'];

function parseU32(s) {
  if (typeof s !== 'string' || s.length === 0 || s.length > 10) return null;
  if (!/^[0-9]+$/.test(s)) return null;          // 拒绝 "+1"/"0x1"/空格
  const v = Number(s);
  if (!Number.isSafeInteger(v) || v > 0xffffffff) return null;
  return v >>> 0;
}

class MockBus {
  constructor(session, opts) {
    const o = opts || {};
    this.session = session;
    this.deviceTsMs = 0;
    this.log = [];            // [{line, ret, out}] 供调试台回放
    this.verbose = !!o.verbose;
  }

  tick(ms) { this.deviceTsMs = (this.deviceTsMs + (ms >>> 0)) >>> 0; }

  // 返回 {ret, json}
  handle(line) {
    const body = String(line == null ? '' : line);
    const res = this._handle(body);
    if (this.log.length < 500) this.log.push({ line: body, ret: res.ret, json: res.json });
    return res;
  }

  _handle(body) {
    const toks = body.trim().split(/\s+/).filter((t) => t.length > 0);
    if (toks.length === 0 || toks.length > 4) return this._err(-1, 'unknown_cmd');

    const cmd = toks[0];

    // ① 总线五条运营指令：只认 PING（全等比较，绝不做子串匹配）
    if (BUS_CMDS.indexOf(cmd) >= 0) {
      if (cmd === 'PING' && toks.length === 1) return this._ping();
      return this._err(-2, 'unsupported_in_watchdog_domain');
    }

    // ② watchdog 本地表
    if (cmd === 'STATUS') {
      if (toks.length !== 1) return this._err(-1, 'unknown_cmd');
      return this._status();
    }

    if (cmd === 'ACK') {
      if (toks.length !== 3) return this._err(-1, 'unknown_cmd');
      if (!/^[0-9a-fA-F]{64}$/.test(toks[1])) return this._err(-1, 'unknown_cmd');
      const method = parseU32(toks[2]);
      if (method === null || method > 0xffff) return this._err(-1, 'unknown_cmd');
      const r = this.session.ack({
        ts: Math.floor(this.deviceTsMs / 1000) >>> 0,
        clockTrust: S.CLOCK.UNTRUSTED,   // 设备端没有同步证据就不冒充可信时刻
        ackBy: toks[1],
        method,
      });
      if (!r.ok) return this._err(-2, null, r.err);
      return this._status();
    }

    if (cmd === 'RECLAIM') {
      if (toks.length !== 2) return this._err(-1, 'unknown_cmd');
      const upto = parseU32(toks[1]);
      if (upto === null) return this._err(-1, 'unknown_cmd');
      const r = this.session.reclaim(upto);
      if (!r.ok) return this._err(-2, null, r.err);
      return this._status();
    }

    return this._err(-1, 'unknown_cmd');
  }

  _ping() {
    const i = this.session.info();
    return {
      ret: 0,
      json: {
        ok: true,
        device_ts_ms: this.deviceTsMs,
        read_only: i.read_only,
        head_seq: i.head_seq,
        sealed: i.sealed,
        head: this.session.chain.head,   // 前端不产哈希 → null
      },
    };
  }

  _status() {
    const i = this.session.info();
    return {
      ret: 0,
      json: {
        ok: true,
        head_seq: i.head_seq,
        read_only: i.read_only,
        esc_level: i.esc_level,
        pending_notify_seq: i.pending_notify_seq,
        sealed: i.sealed,
        telemetry: i.telemetry,
        alarm: i.alarm,
        notify: i.notify,
        ack: i.ack,
      },
    };
  }

  _err(ret, errText, errCode) {
    const json = errCode === undefined
      ? { ok: false, error: errText }
      : { ok: false, error: errCode };
    return { ret, json };
  }
}

// 调试台用：把一个样本喂给会话（固件里这一步由 .ino 主循环做，**不走总线**）
function feedSample(session, hr, opts) {
  const o = opts || {};
  const ts = (o.ts >>> 0) || 0;
  const sample = {
    hr,
    ts,
    clockTrust: o.clockTrust === undefined ? S.CLOCK.EXTRAPOLATED : o.clockTrust,
    traj: o.noTraj ? null : [{ ts, hr }],
  };
  return session.update(sample);
}

const api = { MockBus, feedSample, parseU32, BUS_CMDS };

if (typeof module !== 'undefined' && module.exports) module.exports = api;
if (typeof window !== 'undefined') window.WdMockBus = api;
})();
