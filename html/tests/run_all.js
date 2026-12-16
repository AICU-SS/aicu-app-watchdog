// tests/run_all.js — 全部套件汇总（零依赖，node 直接跑）
//
// 用法：node tests/run_all.js
// 套件：
//   test_schema.js      schema.js 与 fw 头文件**逐值对拍**（解析头文件，非肉眼）
//   test_escalate.js    判据表求值 / 与表顺序解耦 / 超时四刻面 / method 守卫
//   test_physic.js      判决核：手算序列 + 拒载不改状态 + 两条解除路径 + 定点化
//   test_fsm.js         会话状态机：TELEMETRY 节律 / ALARM 沿迹去重 / 升级计时门 /
//                       应答配对 / 降级只读 / 默认表不可达的实测记账
//   test_witness_chain.js 记录发射顺序模拟：seal/sync/reclaim/counts 直接面
//   test_mock_bus.js    指令面 1:1（含拒绝面与畸形参数不猜）
//   test_bus_client.js  传输层二选一：进程内委托 / HTTP 端点与响应归一化
//   test_notify_sender.js 通知投递器（重试/退避/失败不静默/送达≠应答）
//   test_write_arbiter.js 写权仲裁器（优先级/租约/token 换代/过期幂等/同级不回抢）
//   test_page.js        调试台接线静态校验（id 拼错 / 脚本漏引 / 顺序错）
//   e2e_http_test.js    真 HTTP：静态 + 四个 API + webhook 送达 → 家属确认入链

'use strict';

const path = require('path');
const { execFileSync } = require('child_process');

const node = process.execPath;
const suites = [
  'test_schema.js',
  'test_escalate.js',
  'test_physic.js',
  'test_fsm.js',
  'test_witness_chain.js',
  'test_mock_bus.js',
  'test_bus_client.js',
  'test_notify_sender.js',
  'test_write_arbiter.js',
  'test_page.js',
  'e2e_http_test.js',
];

let totalPass = 0;
let totalFail = 0;
const failed = [];

for (const s of suites) {
  const file = path.join(__dirname, s);
  let out = '';
  let code = 0;
  try {
    out = execFileSync(node, [file], { encoding: 'utf8' });
  } catch (e) {
    out = (e.stdout || '') + (e.stderr || '');
    code = e.status || 1;
  }
  const m = out.match(/# pass (\d+) \/ (\d+)/);
  const p = m ? parseInt(m[1], 10) : 0;
  const n = m ? parseInt(m[2], 10) : 0;
  totalPass += p;
  totalFail += n - p;
  console.log('== ' + s + ': ' + p + '/' + n + ' ' + (code === 0 ? 'ok' : 'FAIL'));
  if (code !== 0) {
    failed.push(s);
    const lines = out.split('\n').filter((l) => l.indexOf('not ok') === 0 || l.indexOf('  实际') === 0 || l.indexOf('  期望') === 0);
    if (lines.length) console.log(lines.map((l) => '  ' + l).join('\n'));
    else console.log(out.split('\n').slice(-12).map((l) => '  ' + l).join('\n'));
  }
}

console.log('\n# 总计 pass ' + totalPass + ' / ' + (totalPass + totalFail));
if (failed.length > 0) {
  console.log('# 失败套件: ' + failed.join(', '));
  process.exit(1);
}
console.log('# 全绿');
