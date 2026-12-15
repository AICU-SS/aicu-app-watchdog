// core/bus-client.js — 传输层三选一（同一接口，换传输不改上层）
//
//   MockBusClient   进程内直连 mock-bus（浏览器调试台默认，零网络）
//   HttpBusClient   与 web/serve.js 的 POST /api/cmd 说话（E2E 用，含真 HTTP）
//
// 接口：await client.cmd(line) → {ret, json}
//
// 传输层是**可以自选**的那一层（四层分离的 ①）：BLE GATT / USB CDC / HTTP 都行。
// 它不解析指令内容——切 token、比命令、拼 JSON 都是 ③ bridge 层的事。

'use strict';

// 浏览器里 classic script 共享全局作用域：用 IIFE 把模块内的 const 关起来，
// 否则多个文件都写 const S 会直接 SyntaxError（Identifier 'S' has already been declared）。
(function () {

class MockBusClient {
  constructor(bus) { this.bus = bus; }
  async cmd(line) { return this.bus.handle(line); }
  async sample(hr, opts) {
    const api = (typeof require !== 'undefined' && typeof module !== 'undefined')
      ? require('./mock-bus.js') : window.WdMockBus;
    return api.feedSample(this.bus.session, hr, opts);
  }
}

class HttpBusClient {
  constructor(baseUrl) { this.base = (baseUrl || '').replace(/\/$/, ''); }
  async cmd(line) {
    const res = await fetch(this.base + '/api/cmd', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ line }),
    });
    const json = await res.json();
    return { ret: json.ret === undefined ? res.status : json.ret, json: json.json === undefined ? json : json.json };
  }
  async sample(hr, opts) {
    const res = await fetch(this.base + '/api/sample', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify(Object.assign({ hr }, opts || {})),
    });
    return await res.json();
  }
}

if (typeof module !== 'undefined' && module.exports) module.exports = { MockBusClient, HttpBusClient };
if (typeof window !== 'undefined') window.WdBusClient = { MockBusClient, HttpBusClient };
})();
