// core/witness-chain.js — 记录发射顺序模拟（hash = null：前端不测封印）
//
// 前端**不重算 SHA-256**，也**不假装**自己有链上哈希：`head` 恒为 null，
// 由固件侧（fw/src/wd_chain.c + aicu_seal_chain_hash）产出真实哈希。
// 这一层只回答一个问题：**什么时刻、按什么顺序、发出哪一类记录**——
// 也就是 wd_session 的发射政策在浏览器里可观察、可回放。
//
// 为什么不在前端做哈希：一旦前端也实现一份，两个实现会各自漂移，调试台
// 显示的「链」就成了第三份真理。字节等价的证据在 fw/tests（golden 对拍），
// 不在这里。

'use strict';

// 浏览器里 classic script 共享全局作用域：用 IIFE 把模块内的 const 关起来，
// 否则多个文件都写 const S 会直接 SyntaxError（Identifier 'S' has already been declared）。
(function () {

const S = (typeof require !== 'undefined' && typeof module !== 'undefined')
  ? require('./schema.js')
  : window.WdSchema;

function createChain(opts) {
  const o = opts || {};
  return {
    // 已封印的最大 seq（下一条 = seq + 1），对齐 vbus.reg.chain.seq
    seq: 0,
    // 前端不持有真实链头；恒 null，展示层显示 "（由固件产出）"
    head: null,
    records: [],
    readOnly: !!o.readOnly,
    initError: o.initError || S.STATUS.OK,
    persistedThroughSeq: 0, // 锚点提交点（sync 成功才算数）
  };
}

// 封印一条记录。read_only / 锁死态下拒写（对应 vbus 的 DEGRADED / init_error）
function seal(chain, rec) {
  if (chain.initError !== S.STATUS.OK) {
    return { ok: false, err: chain.initError };
  }
  if (chain.readOnly) {
    return { ok: false, err: S.STATUS.ERR_DEGRADED };
  }
  const seq = (chain.seq + 1) >>> 0;
  const r = Object.assign({ seq, hash: null, prevHash: null }, rec);
  chain.records.push(r);
  chain.seq = seq;
  return { ok: true, seq, record: r };
}

// 锚点提交（wd_vbus_sync）：只有走到这里才算「已持久化」
function sync(chain) {
  if (chain.initError !== S.STATUS.OK) return { ok: false, err: chain.initError };
  if (chain.readOnly) return { ok: false, err: S.STATUS.ERR_DEGRADED };
  chain.persistedThroughSeq = chain.seq;
  return { ok: true, seq: chain.seq };
}

// 运维回收：整区擦除后链头归零，**序号不回退**（对齐 wd_vbus_reclaim 的
// 「序号全局单调」口径——reclaim 只重置链内容，不重置号段）
function reclaim(chain, uptoSeq) {
  if (chain.initError !== S.STATUS.OK) return { ok: false, err: chain.initError };
  if ((uptoSeq >>> 0) < chain.seq) return { ok: false, err: S.STATUS.ERR_INVALID_ARG };
  chain.records = [];
  chain.persistedThroughSeq = chain.seq;
  chain.readOnly = false;      // 降级只读的唯一自愈出口
  return { ok: true, seq: chain.seq };
}

function counts(chain) {
  const n = { total: chain.records.length, telemetry: 0, alarm: 0, notify: 0, ack: 0 };
  for (const r of chain.records) {
    if (r.type === S.RECORD.TYPE_TELEMETRY) n.telemetry++;
    else if (r.type === S.RECORD.TYPE_ALARM) n.alarm++;
    else if (r.type === S.RECORD.TYPE_NOTIFY) {
      if (r.flags & S.ESC.NOTIFY_FLAG_ACK) n.ack++;
      else n.notify++;
    }
  }
  return n;
}

const api = { createChain, seal, sync, reclaim, counts };

if (typeof module !== 'undefined' && module.exports) module.exports = api;
if (typeof window !== 'undefined') window.WdChain = api;
})();
