// core/notify-sender.js — 通知投递（transport 层，**不属于见证链**）
//
// 与固件 fw/src/wd_notify_port.{h,c} 同一套政策（重试次数 / 退避 / 超时），
// 一个在 C 里跑主循环，一个在浏览器里跑 fetch；两边测试断言同构。
//
// 三条铁律（写在这里因为最容易破）：
//   ① **送达 ≠ 应答**。delivered 只表示「通道收下了」，网关回 2xx 就是这个意思。
//      应答（ACK）表示有人看到并承担处理，是责任事实，只能由人/其代理产生，
//      走 session.ack 入链。本模块没有 session 引用，**结构上不可能**产生 ACK。
//   ② **投递结果不入链**。链是见证记录，投递是传输事实；混进去就毁了记录格式
//      的冻结语义（WD_RECORD_VERSION）。投递结果只走事件流与 /api/deliveries。
//   ③ **失败不许静默**。用尽尝试返回 delivered:false + 每次的错误码，调用方必须
//      显示/处置；「发出去就当地收到了」是本项目最不能犯的错。
//
// 两个传输实现：HttpWebhookTransport（真 fetch，带超时）/ FakeTransport（测试脚本）。

'use strict';

(function () {
  const S = (typeof require !== 'undefined' && typeof module !== 'undefined')
    ? require('./schema.js') : window.WdSchema;

  const DEFAULT_POLICY = { maxAttempts: 3, backoffMs: 200, timeoutMs: 5000 };

  // ---- 传输层 ----
  class HttpWebhookTransport {
    constructor(url, timeoutMs) {
      this.url = url;
      this.timeoutMs = timeoutMs || DEFAULT_POLICY.timeoutMs;
    }
    async send(msg) {
      const signal = (typeof AbortSignal !== 'undefined' && AbortSignal.timeout)
        ? AbortSignal.timeout(this.timeoutMs) : undefined;
      try {
        const res = await fetch(this.url, {
          method: 'POST',
          headers: { 'Content-Type': 'application/json' },
          body: JSON.stringify(msg),
          signal,
        });
        let body = null;
        try { body = await res.json(); } catch (e) { body = null; }
        return { ok: res.ok, status: res.status, body };
      } catch (e) {
        // 网络错/超时：如实上报，不吞
        return { ok: false, status: 0, error: String((e && e.name) || e) };
      }
    }
  }

  // 测试用：按脚本回结果，并记录每次投递的 attempt 与消息
  class FakeTransport {
    constructor(plan) {
      this.plan = plan || [];
      this.calls = [];
    }
    async send(msg, attempt) {
      this.calls.push({ attempt, msg });
      const step = this.plan[this.calls.length - 1];
      if (step === undefined) return { ok: true, status: 200, body: { ok: true } };
      if (step instanceof Error) throw step;
      return step;
    }
  }

  // ---- 投递器 ----
  class NotifySender {
    constructor(opts) {
      const o = opts || {};
      this.transport = o.transport;
      this.policy = Object.assign({}, DEFAULT_POLICY, o.policy || {});
      // 注入 sleep 便于测试不真的等 200ms
      this.sleep = o.sleep || ((ms) => new Promise((r) => setTimeout(r, ms)));
      this.last = null;
    }

    // 校验与固件同口径：seq 非 0、level ∈ [1, MAX]、通道非 0 且只含已知位
    static validate(msg) {
      const m = msg || {};
      if (!m.notify_seq) return 'NOTIFY_SEQ_REQUIRED';
      if (!(m.level >= 1 && m.level <= S.SESSION.MAX_LEVEL)) return 'LEVEL_OUT_OF_RANGE';
      const known = S.ESC.CHANNEL_APP | S.ESC.CHANNEL_SMS | S.ESC.CHANNEL_CALL;
      if (!m.channel_mask || (m.channel_mask & ~known) !== 0) return 'CHANNEL_INVALID';
      return null;
    }

    async deliver(msg) {
      const bad = NotifySender.validate(msg);
      if (bad) {
        // 不合法就不发：宁可报错，也不要「发出去一半」
        const r = { delivered: false, attempts: 0, lastError: bad, events: [] };
        this.last = r;
        return r;
      }
      if (!this.transport || typeof this.transport.send !== 'function') {
        const r = { delivered: false, attempts: 0, lastError: 'NO_TRANSPORT', events: [] };
        this.last = r;
        return r;
      }

      const events = [];
      let lastError = 0;

      for (let attempt = 1; attempt <= this.policy.maxAttempts; attempt++) {
        let res;
        try {
          res = await this.transport.send(msg, attempt);
        } catch (e) {
          res = { ok: false, status: 0, error: String((e && e.message) || e) };
        }
        const ok = !!(res && res.ok);
        events.push({ attempt, ok, status: (res && res.status) || 0, error: (res && res.error) || null });
        if (ok) {
          const r = { delivered: true, attempts: attempt, lastError: 0, events };
          this.last = r;
          return r;
        }
        lastError = (res && res.error) || (res && res.status) || -1;
        if (attempt < this.policy.maxAttempts) {
          // 退避 ×2：200 / 400 / 800…（与固件 backoff × 2^(attempt-1) 同序）
          await this.sleep(this.policy.backoffMs * Math.pow(2, attempt - 1));
        }
      }

      const r = { delivered: false, attempts: this.policy.maxAttempts, lastError, events };
      this.last = r;
      return r;
    }
  }

  const api = { NotifySender, HttpWebhookTransport, FakeTransport, DEFAULT_POLICY };
  if (typeof module !== 'undefined' && module.exports) module.exports = api;
  if (typeof window !== 'undefined') window.WdNotifySender = api;
})();
