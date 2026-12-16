// core/write-arbiter.js — 写权仲裁器（W1/W2）：谁有权改这台设备的参数
//
// 由来：`doc/🔵-physical/03-资源占用与共享-规约.md` §3/§4/§5。
// 那份规约的判断是：本仓的写冲突不是"灯变错色"，而是 **"阈值被另一方悄悄改宽，
// 该报没报"**，而且事后无法解释。所以写在本仓是**安全属性**，不是可用性属性。
//
// 三条铁律（读实现前先读这三条）：
//   ① **写权不是"能连上就算有"**。BLE 外设只有一个连接槽位，槽位被 C6 占着；
//      前端的写请求一律经本模块裁决，**没有 token 的写不算写成功**。
//   ② **仲裁放在唯一能看见全部写请求的那一层**（规约 §4）——就是这里（中间层）。
//      固件不判"谁有权改"，它只按当前生效参数判决、并把参数变更记下来；
//      让判决核兼任仲裁者，就等于把"改策略"变成"重烧固件"。
//   ③ **token 是代际号，不是身份**。写权一旦被抢走/过期，旧 token 永久失效
//      （`canWrite` 直接拒）。这就是"覆盖 ≠ 成功"：拿旧 token 写进去的值，
//      看起来写成功了，实际上是覆盖了别人的生效值——这种"成功"必须变成失败。
//
// 优先级（数字大者胜）：REMOTE(1) < LOCAL(2) < SAFETY(3)。
//   - REMOTE：手机/网页前端（BLE 连接方）。
//   - LOCAL：本机按键、自动校准等设备侧动作。
//   - SAFETY：升级/降档通道。**可抢任何人，且不可被任何人抢**——它要写的时候
//     说明已经在处理危险，这时候任何参数变更都必须让路。
//
// ⚠️ 本模块**不写链**。写权事件通过 `onEvent` 交给调用方，由调用方送进
// `witness-chain`。原因见 `witness-chain.js` 头注：前端不产出可信链，只演示
// 顺序。另外现有链记录类型只有 ALARM/NOTIFY/TELEMETRY 三种（`wd_record.h`），
// 写权事件要入链需要固件先加一个记录类型——**那是格式变更，本模块不擅自假装
// 已经有了**（见 TASKS 遗留项）。

'use strict';

(function () {

const S = (typeof require !== 'undefined' && typeof module !== 'undefined')
  ? require('./schema.js')
  : window.WdSchema;

// 持有者。0 = 无人持有（≠ "谁都能写"，恰恰相反）。
const HOLDER = {
  NONE: 0,
  REMOTE: 1,
  LOCAL: 2,
  SAFETY: 3,
};

const HOLDER_NAME = { 0: 'NONE', 1: 'REMOTE', 2: 'LOCAL', 3: 'SAFETY' };

// 变更原因（入链时用来区分"交还"和"被抢"——两者处置完全不同）
const CAUSE = {
  TAKEOVER: 1, // 被更高优先级抢走，或过期后由他人接走
  HANDBACK: 2, // 持有者主动交还
  EXPIRE: 3,   // 租约到期，无人续租
};

const CAUSE_NAME = { 1: 'TAKEOVER', 2: 'HANDBACK', 3: 'EXPIRE' };

const LEASE_MIN_MS = 1000;
const LEASE_MAX_MS = 600000;
// 默认 30s：BLE 链路断开的典型察觉时间是 10–30s；改阈值又是"人坐下来想一下"
// 级别的动作，秒级租约只会让人不断被踢。宁可长一点，由 release 主动交还。
const LEASE_DEFAULT_MS = 30000;

function prio(h) {
  return h; // 优先级数值恰好等于枚举值，保留函数以便将来加权重时不改调用点
}

function createArbiter(opts) {
  const o = opts || {};
  const leaseMs = (o.leaseMs === undefined) ? LEASE_DEFAULT_MS : o.leaseMs;
  if (!(leaseMs >= LEASE_MIN_MS && leaseMs <= LEASE_MAX_MS)) {
    return { err: S.STATUS.ERR_INVALID_ARG };
  }
  return {
    leaseMs,
    holder: HOLDER.NONE,
    client: 0,       // 持有者内部的客户端号（区分两台手机）
    token: 0,        // 代际号：每次持有者变化 +1，旧 token 自动作废
    claims: 0,       // 成功取得次数（非事件数）
    expiresAt: 0,
    events: [],      // {at, holder_before, holder_after, cause}
    onEvent: (typeof o.onEvent === 'function') ? o.onEvent : null,
  };
}

function emit(a, at, before, after, cause) {
  const ev = {
    at,
    holder_before: before,
    holder_after: after,
    cause,
    cause_name: CAUSE_NAME[cause],
  };
  a.events.push(ev);
  if (a.onEvent) a.onEvent(ev);
  return ev;
}

// 惰性过期：所有动作入口先过一遍。幂等——过期一次只发一次 EXPIRE。
function expireIfNeeded(a, now) {
  if (a.holder === HOLDER.NONE) return false;
  if (now < a.expiresAt) return false;
  const before = a.holder;
  a.holder = HOLDER.NONE;
  a.token = (a.token + 1) >>> 0;
  a.expiresAt = 0;
  emit(a, now, before, HOLDER.NONE, CAUSE.EXPIRE);
  return true;
}

// 申请写权。返回 {ok, token} 或 {ok:false, err, reason}
//   client: 同一持有者内部的"第几个客户端"（如两台手机都是 REMOTE）。
//           缺省 0。**必须区分**——否则第二台手机会被当成同一台在续租，
//           等于"两个人都以为自己在写"，正是本模块要防的那种安静事故。
//   reason: 'BUSY'（同级/低优先级在等）| 'SAFETY_HELD'（安全通道在写）
function request(a, holder, now, client) {
  if (!(holder === HOLDER.REMOTE || holder === HOLDER.LOCAL || holder === HOLDER.SAFETY)) {
    return { ok: false, err: S.STATUS.ERR_INVALID_ARG, reason: 'BAD_HOLDER' };
  }
  const cid = (client === undefined || client === null) ? 0 : (client >>> 0);
  expireIfNeeded(a, now);

  // 同一持有者 + 同一客户端 重复申请 = 续租（幂等，不产生事件、不换 token）
  if (a.holder === holder && a.client === cid) {
    a.expiresAt = now + a.leaseMs;
    return { ok: true, token: a.token, renewed: true };
  }

  if (a.holder !== HOLDER.NONE) {
    if (a.holder === HOLDER.SAFETY) {
      return { ok: false, err: S.STATUS.ERR_PERMISSION, reason: 'SAFETY_HELD' };
    }
    if (prio(holder) <= prio(a.holder)) {
      // 同级也不许并存：BLE 只有一个槽位，两个手机同时写阈值就是事故现场。
      return { ok: false, err: S.STATUS.ERR_PERMISSION, reason: 'BUSY' };
    }
    // 更高优先级抢占
    const before = a.holder;
    a.holder = holder;
    a.client = cid;
    a.token = (a.token + 1) >>> 0;
    a.expiresAt = now + a.leaseMs;
    a.claims++;
    emit(a, now, before, holder, CAUSE.TAKEOVER);
    return { ok: true, token: a.token, preempted: before };
  }

  a.holder = holder;
  a.client = cid;
  a.token = (a.token + 1) >>> 0;
  a.expiresAt = now + a.leaseMs;
  a.claims++;
  emit(a, now, HOLDER.NONE, holder, CAUSE.TAKEOVER);
  return { ok: true, token: a.token };
}

// 续租。只有当前持有者的当前 token 能续。
function renew(a, token, now) {
  expireIfNeeded(a, now);
  if (a.holder === HOLDER.NONE) {
    return { ok: false, err: S.STATUS.ERR_PERMISSION, reason: 'NO_HOLDER' };
  }
  if (token !== a.token) {
    return { ok: false, err: S.STATUS.ERR_PERMISSION, reason: 'STALE_TOKEN' };
  }
  a.expiresAt = now + a.leaseMs;
  return { ok: true, token: a.token, expiresAt: a.expiresAt };
}

// 交还。只有当前持有者的当前 token 能交还——过期的 token 交还等于替下一个人
// 交权，那是越权。
function release(a, token, now) {
  expireIfNeeded(a, now);
  if (a.holder === HOLDER.NONE) {
    return { ok: false, err: S.STATUS.ERR_PERMISSION, reason: 'NO_HOLDER' };
  }
  if (token !== a.token) {
    return { ok: false, err: S.STATUS.ERR_PERMISSION, reason: 'STALE_TOKEN' };
  }
  const before = a.holder;
  a.holder = HOLDER.NONE;
  a.token = (a.token + 1) >>> 0;
  a.expiresAt = 0;
  emit(a, now, before, HOLDER.NONE, CAUSE.HANDBACK);
  return { ok: true };
}

// 写门。**改参数之前必须过这一关**；不过关就一次都别写。
// 只读，不改任何状态（过期判定仍会触发，因为"过期了还能写"是错的）。
function canWrite(a, token, now) {
  expireIfNeeded(a, now);
  if (a.holder === HOLDER.NONE) {
    return { ok: false, err: S.STATUS.ERR_PERMISSION, reason: 'NO_HOLDER' };
  }
  if (token !== a.token) {
    return { ok: false, err: S.STATUS.ERR_PERMISSION, reason: 'STALE_TOKEN' };
  }
  return { ok: true, holder: a.holder };
}

// 只读观察（调试台/测试断言用）。不改状态。
function peek(a, now) {
  return {
    holder: a.holder,
    holder_name: HOLDER_NAME[a.holder],
    client: a.client,
    token: a.token,
    claims: a.claims,
    leaseMs: a.leaseMs,
    expiresAt: a.expiresAt,
    expired: a.holder !== HOLDER.NONE && now >= a.expiresAt,
  };
}

const api = {
  HOLDER, HOLDER_NAME,
  CAUSE, CAUSE_NAME,
  LEASE_DEFAULT_MS, LEASE_MIN_MS, LEASE_MAX_MS,
  createArbiter, request, renew, release, canWrite, peek,
};

if (typeof module !== 'undefined' && module.exports) module.exports = api;
if (typeof window !== 'undefined') window.WdWriteArbiter = api;
})();