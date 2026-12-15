// core/watchdog-fsm.js — 见证会话状态机（对齐 fw/src/wd_session.c）
//
// 这是前端「硬编码真实状态机」的核心：不是 mock 随机数，而是把固件里
// wd_session_update 的三段政策原样搬到浏览器，让调试台能看见「哪一帧让
// 链上多了一条 ALARM / 哪一刻发出了 L2 通知 / 应答后为什么不再重发」。
//
// 政策（与 fw 测试锁定的那套一致）：
//   ① TELEMETRY：每个进入判决核的新鲜样本一条（判决核全字段快照 + 轨迹点）；
//   ② ALARM 沿迹：**只发等级跃迁**（含首条基线）——链上沿迹是跃迁序列，
//      逐样本状态在 TELEMETRY 里；重复等级直接跳过（不刷屏）；
//   ③ 升级阶梯：evaluate 命中 → 发 NOTIFY；有待应答时**超时只是计时门**，
//      必须「更严重 + 本级已超时」才升级（不抢跑、不降级已发出的通知）；
//   ④ 应答：append-only 新记录（flags=ACK），配对 pending 的 notify_seq，
//      成功后才清 pending——没住链等于没发生；
//   ⑤ 任何 seal/sync 失败 → 对应运行态**不推进**，错误原样抛给调用方。
//
// notify_seq 口径：取「本条 NOTIFY 记录将要住入的链 seq」——全局单调、
// 抗重启，配对键可直接定位帧位（fw 头注释「编号政策」）。

'use strict';

// 浏览器里 classic script 共享全局作用域：用 IIFE 把模块内的 const 关起来，
// 否则多个文件都写 const S 会直接 SyntaxError（Identifier 'S' has already been declared）。
(function () {

const S = (typeof require !== 'undefined' && typeof module !== 'undefined') ? require('./schema.js') : window.WdSchema;
const P = (typeof require !== 'undefined' && typeof module !== 'undefined') ? require('./watchdog-physic.js') : window.WdPhysic;
const E = (typeof require !== 'undefined' && typeof module !== 'undefined') ? require('./watchdog-escalate.js') : window.WdEscalate;
const C = (typeof require !== 'undefined' && typeof module !== 'undefined') ? require('./witness-chain.js') : window.WdChain;

const ST = S.STATUS;

function hexIsZero(hex) {
  return !hex || /^0*$/.test(hex);
}

function pad64(hex) {
  const h = (hex || '').toLowerCase().replace(/[^0-9a-f]/g, '');
  return h.length >= 64 ? h.slice(0, 64) : h + '0'.repeat(64 - h.length);
}

class Session {
  // opts: { baseThreshold, chain, escTable, targets:{[level]:hex} }
  constructor(opts) {
    const o = opts || {};
    this.chain = o.chain || C.createChain();
    this.table = o.escTable ? o.escTable.map(E.normalizeStep) : S.DEFAULT_ESC_TABLE.map(E.normalizeStep);
    this.targets = {};
    if (o.targets) {
      for (const k of Object.keys(o.targets)) this.targets[k | 0] = pad64(o.targets[k]);
    }

    const init = P.init(o.baseThreshold === undefined ? 60 : o.baseThreshold);
    if (!init.ok) throw new Error('baseThreshold 非法');
    this.field = init.field;
    this.params = o.params || init.params;

    // 升级运行态（**不跨重启**：重启从零开始，条件仍满足则重新通知）
    this.escLevel = 0;
    this.pendingSeq = 0;
    this.pendingSentTs = 0;
    this.pendingTimeoutS = 0;

    // ALARM 沿迹
    this.lastAlarmLevel = 0;
    this.hasAlarmBaseline = false;

    this.attribBasis = S.ATTRIB.BASIS_PPG;
    this.attribTimeMs = 0;
    this.attribTokens = 0;

    this.lastError = ST.OK;
  }

  setTarget(level, hex) {
    const lv = level | 0;
    if (lv < 1 || lv > S.SESSION.MAX_LEVEL) return { ok: false, err: ST.ERR_INVALID_ARG };
    this.targets[lv] = pad64(hex);
    return { ok: true };
  }

  setEscTable(table) {
    if (table !== null && (!Array.isArray(table) || table.length === 0)) {
      return { ok: false, err: ST.ERR_INVALID_ARG };
    }
    this.table = (table || S.DEFAULT_ESC_TABLE).map(E.normalizeStep);
    return { ok: true };
  }

  // 单样本：喂判决核 → 三类记录政策
  update(sample) {
    const s = sample || {};
    const ts = (s.ts >>> 0) || 0;
    const clockTrust = s.clockTrust === undefined ? S.CLOCK.UNTRUSTED : s.clockTrust | 0;
    const out = { telemetrySealed: false, alarmSealed: false, notifyLevel: 0, notifyChannels: 0, err: ST.OK };

    if (clockTrust > S.CLOCK.SYNCED) { out.err = ST.ERR_INVALID_ARG; this.lastError = out.err; return out; }
    if (this.chain.initError !== ST.OK) { out.err = this.chain.initError; this.lastError = out.err; return out; }

    const hr = s.hr;
    if (!P.update(this.field, hr, this.params)) {
      out.err = ST.ERR_INVALID_ARG;  // 越界样本：场状态未变
      this.lastError = out.err;
      return out;
    }
    P.judge(this.field, this.params);

    const basis = s.basis === undefined ? this.attribBasis : s.basis >>> 0;
    const timeMs = s.timeMs === undefined ? this.attribTimeMs : s.timeMs >>> 0;
    const tokens = s.tokens === undefined ? this.attribTokens : s.tokens >>> 0;

    // ① TELEMETRY：**有轨迹点才发**（对齐 wd_session_update：traj 非空才进这一段；
    // 上板 .ino 每样本都带 1 个轨迹点，故实际节律是「每样本一条」）
    if (s.traj) {
      const tele = this._seal({
        type: S.RECORD.TYPE_TELEMETRY,
        flags: 0,
        ts, clockTrust,
        snap: this._snapshot(),
        attrib: { basis, time_ms: timeMs, tokens, result: this.field.alarm_level },
        payload: { traj: s.traj },
      });
      if (!tele.ok) { out.err = tele.err; this.lastError = out.err; return out; }
      out.telemetrySealed = true;
    }

    // ② ALARM 沿迹（跃迁才发，含首条基线）
    if (!(this.hasAlarmBaseline && this.field.alarm_level === this.lastAlarmLevel)) {
      const al = this._seal({
        type: S.RECORD.TYPE_ALARM,
        flags: 0,
        ts, clockTrust,
        snap: this._snapshot(),
        attrib: { basis, time_ms: timeMs, tokens, result: this.field.alarm_level },
        payload: null,
      });
      if (!al.ok) { out.err = al.err; this.lastError = out.err; return out; }
      this.lastAlarmLevel = this.field.alarm_level;
      this.hasAlarmBaseline = true;
      out.alarmSealed = true;
    }

    // ③ 升级阶梯推进
    const step = E.evaluate(this.table, this.field.alarm_level, this.field.below_frames);

    if (step.level === 0) {
      // 不升级 = 解除：清运行态（沿迹的解除已由 ALARM 表达，不造第二种表示）
      this.escLevel = 0;
      this.pendingSeq = 0;
      return out;
    }

    if (this.pendingSeq !== 0) {
      // 有待应答：更严重 + 本级已超时 → 升级；否则等它的应答
      if (step.level > this.escLevel &&
          E.ackOverdue(this.pendingSentTs, this.pendingTimeoutS, ts)) {
        const r = this._emitNotify(step, ts, clockTrust, basis, timeMs, tokens);
        if (!r.ok) { out.err = r.err; this.lastError = out.err; return out; }
        out.notifyLevel = step.level;
        out.notifyChannels = step.channelMask;
      }
      return out;
    }

    if (step.level > this.escLevel) {
      const r = this._emitNotify(step, ts, clockTrust, basis, timeMs, tokens);
      if (!r.ok) { out.err = r.err; this.lastError = out.err; return out; }
      out.notifyLevel = step.level;
      out.notifyChannels = step.channelMask;
    }
    return out;
  }

  // 应答（append-only 新记录）
  ack(opts) {
    const o = opts || {};
    const ts = (o.ts >>> 0) || 0;
    const clockTrust = o.clockTrust === undefined ? S.CLOCK.UNTRUSTED : o.clockTrust | 0;
    const byHex = pad64(o.ackBy);
    const method = (o.method >>> 0) & 0xffff;

    if (clockTrust > S.CLOCK.SYNCED) return { ok: false, err: ST.ERR_INVALID_ARG };
    if (this.pendingSeq === 0) {
      // 无依无据的应答 = 伪造的责任事实，拒
      return { ok: false, err: ST.ERR_INVALID_ARG };
    }
    if (!E.validAckMethod(method)) return { ok: false, err: ST.ERR_INVALID_ARG };
    if (hexIsZero(byHex)) return { ok: false, err: ST.ERR_INVALID_ARG };
    if (this.chain.initError !== ST.OK) return { ok: false, err: this.chain.initError };

    const r = this._seal({
      type: S.RECORD.TYPE_NOTIFY,
      flags: S.ESC.NOTIFY_FLAG_ACK,
      ts, clockTrust,
      snap: o.field ? this._snapshot() : null,
      attrib: { basis: 0, time_ms: 0, tokens: 0, result: 0 }, // 应答不是一次计算
      payload: { notify_seq: this.pendingSeq, acked_ts: ts, ack_by_hash: byHex, method },
    });
    if (!r.ok) return { ok: false, err: r.err };

    this.pendingSeq = 0;   // 已应答；escLevel 留在案（更严重才再通知）
    return { ok: true, seq: r.seq };
  }

  reclaim(uptoSeq) {
    const r = C.reclaim(this.chain, uptoSeq);
    if (r.ok) { this.lastError = ST.OK; }
    return r;
  }

  info() {
    const n = C.counts(this.chain);
    return {
      head_seq: this.chain.seq,
      read_only: !!this.chain.readOnly,
      esc_level: this.escLevel,
      pending_notify_seq: this.pendingSeq,
      sealed: n.total,
      telemetry: n.telemetry,
      alarm: n.alarm,
      notify: n.notify,
      ack: n.ack,
      last_error: this.lastError,
    };
  }

  // ---- 内部 ----

  _snapshot() {
    const f = this.field;
    return {
      hr: Math.trunc(f.phi),
      alarm_level: f.alarm_level,
      below_frames: f.below_frames,
      dot1_x100: P.fixed16(f.dot1),
      dot2_x100: P.fixed16(f.dot2),
      threshold_x100: P.fixed16(f.threshold),
      integral_x100: P.fixed32(f.integral),
    };
  }

  _seal(rec) {
    const r = C.seal(this.chain, rec);
    if (!r.ok) return { ok: false, err: r.err };
    const sy = C.sync(this.chain);
    if (!sy.ok) return { ok: false, err: sy.err }; // 帧落了但未提交 = 未发生
    return { ok: true, seq: r.seq };
  }

  _emitNotify(step, ts, clockTrust, basis, timeMs, tokens) {
    const lv = step.level;
    if (lv === 0 || lv > S.SESSION.MAX_LEVEL) return { ok: false, err: ST.ERR_INVALID_ARG };
    const target = this.targets[lv];
    if (hexIsZero(target)) {
      // 「通知了谁」必须可回答——没设目标的级不许触发通知
      return { ok: false, err: ST.ERR_INVALID_ARG };
    }
    const notifySeq = (this.chain.seq + 1) >>> 0; // 将住入的链 seq

    const r = this._seal({
      type: S.RECORD.TYPE_NOTIFY,
      flags: 0,
      ts, clockTrust,
      snap: this._snapshot(),
      attrib: { basis, time_ms: timeMs, tokens, result: this.field.alarm_level },
      payload: {
        notify_seq: notifySeq,
        level: lv,
        channel_mask: step.channelMask,
        target_hash: target,
        sent_ts: ts,
      },
    });
    if (!r.ok) return r;

    this.escLevel = lv;
    this.pendingSeq = notifySeq;
    this.pendingSentTs = ts;
    this.pendingTimeoutS = step.ackTimeoutS;
    return { ok: true, seq: r.seq, notifySeq };
  }
}

const api = { Session, pad64, hexIsZero };

if (typeof module !== 'undefined' && module.exports) module.exports = api;
if (typeof window !== 'undefined') window.WdFsm = api;
})();
