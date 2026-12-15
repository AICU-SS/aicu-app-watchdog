// web/app.js — 调试台外壳：把 core/ 的真状态机接到界面上
//
// 三条纪律：
//   ① 界面**不自己算**任何判决——全部经 session / bus，与测试跑的是同一份代码；
//   ② 样本注入与指令面分开（固件里样本来自 .ino 主循环，总线只有 4 条命令）；
//   ③ 404/异常都显示在事件流里，不静默吞（静默失败是调试台最坏的品格）。

'use strict';

(function () {
  const S = window.WdSchema;
  const C = window.WdChain;
  const F = window.WdFsm;
  const B = window.WdMockBus;
  const CLI = window.WdBusClient;

  const $ = (id) => document.getElementById(id);

  // 可观察判据表：与固件默认表同结构，只把 below_frames 门限置 0。
  // 理由写在页面上（默认表 L1 要 20 帧，但判决核 10 帧就解除清零 —— 见 test_fsm F5）。
  const OBS_TABLE = [
    { level: 1, minAlarm: 1, belowFrames: 0, channelMask: S.ESC.CHANNEL_APP | S.ESC.CHANNEL_SMS, ackTimeoutS: 120 },
    { level: 2, minAlarm: 2, belowFrames: 0, channelMask: S.ESC.CHANNEL_APP | S.ESC.CHANNEL_SMS | S.ESC.CHANNEL_CALL, ackTimeoutS: 60 },
  ];

  const state = {
    client: null,
    info: null,
  };

  function boot() {
    const chain = C.createChain();
    const session = new F.Session({
      baseThreshold: Number($('base').value) || 60,
      chain,
      escTable: $('tbl').checked ? OBS_TABLE : null,   // null = 用固件默认表
      targets: { 1: 'a1'.repeat(32), 2: 'b2'.repeat(32) },
    });
    const bus = new B.MockBus(session);
    state.client = new CLI.MockBusClient(bus);
    state.bus = bus;
    state.session = session;
    state.chain = chain;
    state.ts = 0;
    logEvent('sys', '会话已建立（base θ=' + (Number($('base').value) || 60) +
      '，判据表=' + ($('tbl').checked ? '可观察（below_frames=0）' : '固件默认') + '，目标 L1/L2 已设）');
    refresh();
  }

  function logEvent(kind, text) {
    const line = document.createElement('div');
    line.className = 'ev ev-' + kind;
    const t = new Date().toLocaleTimeString('zh-CN', { hour12: false });
    line.textContent = '[' + t + '] ' + text;
    const box = $('events');
    box.appendChild(line);
    box.scrollTop = box.scrollHeight;
  }

  function refresh() {
    const i = state.session.info();
    state.info = i;
    $('s-seq').textContent = i.head_seq;
    $('s-sealed').textContent = i.sealed;
    $('s-esc').textContent = i.esc_level;
    $('s-pending').textContent = i.pending_notify_seq || '—';
    $('s-ro').textContent = i.read_only ? '只读（降级）' : '可写';
    $('s-ro').className = i.read_only ? 'v bad' : 'v ok';
    $('s-counts').textContent =
      'TELEMETRY ' + i.telemetry + ' / ALARM ' + i.alarm + ' / NOTIFY ' + i.notify + ' / ACK ' + i.ack;

    const f = state.session.field;
    $('f-hr').textContent = Math.round(f.phi) || '—';
    $('f-dot1').textContent = f.dot1.toFixed(2);
    $('f-dot2').textContent = f.dot2.toFixed(2);
    $('f-int').textContent = f.integral.toFixed(2);
    $('f-thr').textContent = f.threshold.toFixed(2);
    $('f-below').textContent = f.below_frames;
    $('f-alarm').textContent = S.ALARM_TEXT[f.alarm_level];
    $('f-alarm').className = 'v lv' + f.alarm_level;

    renderRecords();
  }

  function renderRecords() {
    const rows = state.chain.records.slice(-24).reverse();
    const html = rows.map((r) => {
      const type = r.type === S.RECORD.TYPE_NOTIFY
        ? (r.flags & S.ESC.NOTIFY_FLAG_ACK ? 'ACK' : 'NOTIFY')
        : S.REC_TYPE_TEXT[r.type];
      let extra = '';
      if (r.snap) extra = 'hr=' + r.snap.hr + ' lv=' + r.snap.alarm_level + ' I=' + (r.snap.integral_x100 / 100).toFixed(2);
      if (r.payload && r.payload.level) extra += ' L' + r.payload.level + ' → ' + r.payload.channel_mask;
      if (r.payload && r.payload.notify_seq && r.flags & S.ESC.NOTIFY_FLAG_ACK) extra += ' ack#' + r.payload.notify_seq;
      return '<tr><td class="mono">' + r.seq + '</td><td class="mono t' + r.type + '">' + type +
        '</td><td class="mono">' + (r.ts || '—') + '</td><td>' + extra + '</td></tr>';
    }).join('');
    $('records').innerHTML = html || '<tr><td colspan="4" class="dim">（空）</td></tr>';
  }

  async function submitSample(hr) {
    const ts = (state.ts += 1);
    const out = state.session.update({
      hr,
      ts,
      clockTrust: S.CLOCK.EXTRAPOLATED,
      traj: [{ ts, hr }],
    });
    if (out.err) {
      logEvent('bad', '样本 ' + hr + ' 被拒（err=' + S.STATUS_TEXT[out.err] + '）——判决场未变');
    } else {
      let msg = '样本 ' + hr + '：TELEMETRY';
      if (out.alarmSealed) msg += ' + ALARM（等级跃迁）';
      if (out.notifyLevel) msg += ' + NOTIFY L' + out.notifyLevel + ' [' + E_names(out.notifyChannels) + ']';
      logEvent(out.notifyLevel ? 'warn' : 'ok', msg);
    }
    refresh();
  }

  function E_names(mask) {
    const out = [];
    if (mask & S.ESC.CHANNEL_APP) out.push('APP');
    if (mask & S.ESC.CHANNEL_SMS) out.push('SMS');
    if (mask & S.ESC.CHANNEL_CALL) out.push('CALL');
    return out.join('+');
  }

  async function runCmd(line) {
    const r = await state.client.cmd(line);
    logEvent(r.ret === 0 ? 'ok' : 'bad',
      '$ ' + line + '  → ret=' + r.ret + ' ' + JSON.stringify(r.json));
    refresh();
    return r;
  }

  function wire() {
    $('btn-sample').onclick = () => submitSample(Number($('hr').value));
    $('btn-ramp').onclick = async () => {
      // 一段「静息 → 抬升 → 回落」的确定性波形，用来观察 ALARM 沿迹与升级阶梯
      const script = [62, 62, 63, 64, 66, 70, 78, 88, 96, 99, 99, 98, 92, 84, 76, 70, 66, 63, 62, 61];
      for (const hr of script) {
        await submitSample(hr);
        await new Promise((r) => setTimeout(r, 60));
      }
    };
    $('btn-reset').onclick = () => { $('events').innerHTML = ''; boot(); };
    $('tbl').onchange = () => {
      const r = state.session.setEscTable($('tbl').checked ? OBS_TABLE : null);
      logEvent(r.ok ? 'sys' : 'bad',
        '判据表切换为 ' + ($('tbl').checked ? '可观察（below_frames=0）' : '固件默认') +
        (r.ok ? '' : '，失败 err=' + S.STATUS_TEXT[r.err]));
      refresh();
    };

    $('btn-cmd').onclick = () => runCmd($('cmd').value);
    $('cmd').addEventListener('keydown', (e) => { if (e.key === 'Enter') runCmd($('cmd').value); });

    document.querySelectorAll('[data-cmd]').forEach((b) => {
      b.onclick = () => runCmd(b.getAttribute('data-cmd'));
    });
    document.querySelectorAll('[data-degrade]').forEach((b) => {
      b.onclick = () => {
        // 模拟「锚点被擦」：链内容还在，但提交点没了 → 降级只读
        state.chain.readOnly = true;
        logEvent('warn', '已注入降级：锚点被擦（有帧无提交点）→ 之后所有写入返 DEGRADED');
        refresh();
      };
    });

    $('btn-ack').onclick = () => runCmd('ACK ' + 'a1'.repeat(32) + ' 1');
  }

  window.addEventListener('DOMContentLoaded', () => { boot(); wire(); });
})();
