// tests/test_bus_client.js — 传输层二选一：MockBusClient 进程内直连 / HttpBusClient 走 HTTP
//
// 这一层是「可以自选传输」的那一层（四层分离 ①）：它不解析指令内容，
// 只负责把一行指令交下去、把 {ret, json} 带回来。本套件锁死：
//   · MockBusClient.cmd/sample 与底层 bus/session 一一委托，不吞返回码
//   · HttpBusClient 剥尾部斜杠、POST /api/cmd 与 /api/sample、响应归一化
//     （包内无 ret 字段时 ret 落回 HTTP status；无 json 字段时 json 取整包）
//   · 传输可换，上层接口形状不变（cmd(line) → {ret, json}）

'use strict';

const H = require('./harness.js');
const S = require('../core/schema.js');
const F = require('../core/watchdog-fsm.js');
const M = require('../core/mock-bus.js');
const C = require('../core/witness-chain.js');
const CLI = require('../core/bus-client.js');

// 与 test_mock_bus.js 同口径：below_frames=0 把判决等级一维当通知触发器，
// 本套件只验传输委托，不验判据表可达性（那由 test_fsm.js F5 与固件侧锁定）。
const T = [
  { level: 1, minAlarm: 1, belowFrames: 0, channelMask: S.ESC.CHANNEL_APP | S.ESC.CHANNEL_SMS, ackTimeoutS: 120 },
  { level: 2, minAlarm: 2, belowFrames: 0, channelMask: S.ESC.CHANNEL_APP | S.ESC.CHANNEL_SMS | S.ESC.CHANNEL_CALL, ackTimeoutS: 60 },
];

function mkMock() {
  const chain = C.createChain();
  const session = new F.Session({
    baseThreshold: 60,
    chain,
    escTable: T,
    targets: { 1: 'a1'.repeat(32), 2: 'b2'.repeat(32) },
  });
  const bus = new M.MockBus(session);
  return { session, bus, chain };
}

// 假 fetch：记录请求，按队列回罐头响应 [status, body]
function mkFetch() {
  const calls = [];
  const respond = [];
  const fetch = async (url, opts) => {
    calls.push({ url: String(url), method: opts.method, body: opts.body });
    const pair = respond.shift() || [200, {}];
    return { status: pair[0], json: async () => pair[1] };
  };
  return { fetch, calls, respond };
}

(async function main() {
  // ---- MockBusClient：cmd 委托 bus.handle，返回码/字段不吞 ----
  {
    const { session, bus } = mkMock();
    const client = new CLI.MockBusClient(bus);

    const ping = await client.cmd('PING');
    H.eq(ping.ret, 0, 'Mock PING ret=0');
    H.eq(ping.json.ok, true, 'Mock PING json.ok=true');
    H.eq(ping.json.head_seq, 0, 'Mock PING head_seq=0');

    const arm = await client.cmd('ARM 1');
    H.eq(arm.ret, -2, 'Mock ARM 1 ret=-2（拒绝面透传）');
    H.eq(arm.json.error, 'unsupported_in_watchdog_domain', 'Mock 拒绝面错误文案透传');

    const empty = await client.cmd('');
    H.eq(empty.ret, -1, 'Mock 空行 ret=-1');

    // 底层 bus 就是被委托的那一个实例（log 留痕可回放）
    H.eq(bus.log.length, 3, 'Mock cmd 三次都落进 bus.log');
    H.ok(session.info().head_seq === 0, 'Mock 指令面不写样本链');
  }

  // ---- MockBusClient：sample 委托 feedSample，喂会话推进状态 ----
  {
    const { session, bus } = mkMock();
    const client = new CLI.MockBusClient(bus);
    const before = session.info().telemetry;
    await client.sample(90, { ts: 1 });
    H.eq(session.info().telemetry, before + 1, 'Mock sample 喂入后 telemetry +1');
    H.ok(session.info().head_seq > 0, 'Mock sample 后链上有记录');
  }

  // ---- HttpBusClient：剥尾部斜杠 + cmd 端点 + 请求体带 line ----
  {
    const fx = mkFetch();
    const origFetch = global.fetch;
    global.fetch = fx.fetch;
    try {
      const client = new CLI.HttpBusClient('http://127.0.0.1:3000/');
      fx.respond.push([200, { ret: 0, json: { ok: true, head_seq: 0 } }]);
      const r = await client.cmd('PING');
      H.eq(fx.calls[0].url, 'http://127.0.0.1:3000/api/cmd', 'Http cmd 端点 + 剥尾部斜杠');
      H.eq(fx.calls[0].method, 'POST', 'Http cmd 用 POST');
      H.eq(JSON.parse(fx.calls[0].body).line, 'PING', 'Http cmd 请求体带 line');
      H.eq(r.ret, 0, 'Http cmd ret=0（包内 ret）');
      H.eq(r.json.ok, true, 'Http cmd json 解包');
      H.eq(r.json.head_seq, 0, 'Http cmd json 字段透传');
    } finally {
      global.fetch = origFetch;
    }
  }

  // ---- HttpBusClient：归一化——裸包无 ret/json 时，ret 落回 status、json 取整包 ----
  {
    const fx = mkFetch();
    const origFetch = global.fetch;
    global.fetch = fx.fetch;
    try {
      const client = new CLI.HttpBusClient('http://127.0.0.1:3000');
      fx.respond.push([400, { ok: false, error: 'unknown_cmd' }]);
      const r = await client.cmd('what');
      H.eq(r.ret, 400, '无 ret 字段时 ret 落回 HTTP status');
      H.eq(r.json.error, 'unknown_cmd', '无 json 字段时 json 取整包');
    } finally {
      global.fetch = origFetch;
    }
  }

  // ---- HttpBusClient：空 base → 相对路径 ----
  {
    const fx = mkFetch();
    const origFetch = global.fetch;
    global.fetch = fx.fetch;
    try {
      const client = new CLI.HttpBusClient('');
      fx.respond.push([200, { ret: 0, json: {} }]);
      await client.cmd('PING');
      H.eq(fx.calls[0].url, '/api/cmd', '空 base → 相对路径 /api/cmd');
    } finally {
      global.fetch = origFetch;
    }
  }

  // ---- HttpBusClient：sample 端点 + 合并 opts ----
  {
    const fx = mkFetch();
    const origFetch = global.fetch;
    global.fetch = fx.fetch;
    try {
      const client = new CLI.HttpBusClient('http://h:3000/');
      fx.respond.push([200, { out: { err: 0 }, info: { head_seq: 1 } }]);
      const r = await client.sample(90, { ts: 1 });
      H.eq(fx.calls[0].url, 'http://h:3000/api/sample', 'Http sample 端点');
      const body = JSON.parse(fx.calls[0].body);
      H.eq(body.hr, 90, 'sample 体带 hr');
      H.eq(body.ts, 1, 'sample 体合并 opts.ts');
      H.eq(r.out.err, 0, 'sample 回包原样返回');
    } finally {
      global.fetch = origFetch;
    }
  }

  // ---- HttpBusClient：sample 无 opts → 请求体仅 hr ----
  {
    const fx = mkFetch();
    const origFetch = global.fetch;
    global.fetch = fx.fetch;
    try {
      const client = new CLI.HttpBusClient('http://h:3000');
      fx.respond.push([200, {}]);
      await client.sample(70);
      const body = JSON.parse(fx.calls[0].body);
      H.eq(JSON.stringify(body), JSON.stringify({ hr: 70 }), 'sample 无 opts 体仅 hr');
    } finally {
      global.fetch = origFetch;
    }
  }

  // ---- 模块双出口：node 侧 module.exports 两个客户端类 ----
  H.eq(typeof CLI.MockBusClient, 'function', 'module.exports 含 MockBusClient');
  H.eq(typeof CLI.HttpBusClient, 'function', 'module.exports 含 HttpBusClient');

  H.done();
})().catch((e) => {
  console.log('bus-client 套件异常: ' + (e && e.stack ? e.stack : e));
  process.exit(1);
});
