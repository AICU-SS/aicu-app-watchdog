// tests/harness.js — 极简断言器（零依赖，node 直接跑）
//
// 输出格式固定 `# pass N / M`，供 run_all.js 汇总（与 tomato 的 run_all 同口径）。

'use strict';

let pass = 0;
let fail = 0;
const failures = [];

function ok(cond, name) {
  if (cond) { pass++; return true; }
  fail++;
  failures.push(name);
  console.log('not ok - ' + name);
  return false;
}

function eq(actual, expected, name) {
  const good = Object.is(actual, expected) || JSON.stringify(actual) === JSON.stringify(expected);
  if (!good) {
    console.log('  实际: ' + JSON.stringify(actual));
    console.log('  期望: ' + JSON.stringify(expected));
  }
  return ok(good, name);
}

function near(actual, expected, tol, name) {
  const good = Math.abs(actual - expected) <= tol;
  if (!good) console.log('  实际: ' + actual + '  期望: ' + expected + ' ±' + tol);
  return ok(good, name);
}

function done() {
  console.log('# pass ' + pass + ' / ' + (pass + fail));
  if (fail > 0) {
    console.log('# 失败项: ' + failures.join(' | '));
    process.exit(1);
  }
}

module.exports = { ok, eq, near, done };
