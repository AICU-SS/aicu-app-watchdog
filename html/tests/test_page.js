// tests/test_page.js — 调试台接线静态校验（不开浏览器也能抓住「id 拼错/脚本漏引」）
//
// 浏览器里最容易犯、又最难在 CI 里发现的错：app.js 里 $('xxx') 的 id 在 index.html
// 里不存在 → 点按钮没反应，控制台一条 null 报错。这里把两侧解析出来对拍。
// （真浏览器另有一层：e2e_http_test.js 走真 HTTP；两者互补，不互相替代。）

'use strict';

const fs = require('fs');
const path = require('path');
const H = require('./harness.js');

const WEB = path.resolve(__dirname, '..', 'web');
const CORE = path.resolve(__dirname, '..', 'core');

const html = fs.readFileSync(path.join(WEB, 'index.html'), 'utf8');
const app = fs.readFileSync(path.join(WEB, 'app.js'), 'utf8');

// ---- 1. index.html 里的 id 集合 ----
const htmlIds = new Set();
let m;
const idRe = /\sid="([^"]+)"/g;
while ((m = idRe.exec(html)) !== null) htmlIds.add(m[1]);
H.ok(htmlIds.size >= 10, 'index.html 至少有 10 个带 id 的节点（实际 ' + htmlIds.size + '）');

// ---- 2. app.js 用到的 id 必须都存在 ----
const used = new Set();
const useRe = /\$\(\s*'([^']+)'\s*\)/g;
while ((m = useRe.exec(app)) !== null) used.add(m[1]);
H.ok(used.size >= 8, 'app.js 至少引用 8 个 id（实际 ' + used.size + '）');
for (const id of used) {
  H.ok(htmlIds.has(id), 'app.js 引用的 #' + id + ' 在 index.html 中存在');
}

// ---- 3. 脚本引用完整且顺序正确（依赖在前）----
const scriptRe = /<script src="([^"]+)"><\/script>/g;
const scripts = [];
while ((m = scriptRe.exec(html)) !== null) scripts.push(m[1]);
const needOrder = [
  '/core/schema.js',
  '/core/watchdog-physic.js',
  '/core/watchdog-escalate.js',
  '/core/witness-chain.js',
  '/core/watchdog-fsm.js',
  '/core/mock-bus.js',
  '/core/bus-client.js',
  '/web/app.js',
];
for (const s of needOrder) {
  H.ok(scripts.indexOf(s) >= 0, 'index.html 引用了 ' + s);
}
for (let i = 1; i < needOrder.length; i++) {
  H.ok(scripts.indexOf(needOrder[i - 1]) < scripts.indexOf(needOrder[i]),
    '脚本顺序：' + needOrder[i - 1] + ' 在 ' + needOrder[i] + ' 之前（依赖先加载）');
}
H.eq(scripts[scripts.length - 1], '/web/app.js', 'app.js 是最后一个脚本（先有模块再有外壳）');

// ---- 4. 被引用的文件都真实存在 ----
for (const s of scripts) {
  const f = path.resolve(__dirname, '..', s.replace(/^\//, ''));
  H.ok(fs.existsSync(f), '脚本文件存在: ' + s);
}

// ---- 5. core 目录里的模块都被页面引用（不留死文件，也不漏引）----
const coreFiles = fs.readdirSync(CORE).filter((f) => f.endsWith('.js'));
H.ok(coreFiles.length >= 6, 'core/ 至少 6 个模块（实际 ' + coreFiles.length + '）');
for (const f of coreFiles) {
  H.ok(scripts.indexOf('/core/' + f) >= 0, 'core/' + f + ' 被 index.html 引用');
}

// ---- 6. 调试按钮都在（少一个就等于少一条验收路径）----
for (const btn of ['btn-sample', 'btn-ramp', 'btn-cmd', 'btn-ack', 'btn-reset']) {
  H.ok(htmlIds.has(btn), '调试按钮 #' + btn + ' 存在');
}
H.ok(/data-cmd="ARM 1"/.test(html), '页面提供「ARM 应被拒」的演示按钮');
H.ok(/data-degrade="1"/.test(html), '页面提供「注入降级」按钮（降级/自愈可视）');

// ---- 7. 页面不得暗示自己持有链上证据 ----
H.ok(/由固件产出/.test(html), '页面明示「哈希由固件产出」（不冒充证据）');
H.ok(!/sha256|SHA-256/.test(app), 'app.js 里不出现哈希实现（前端不重算封印）');

H.done();
