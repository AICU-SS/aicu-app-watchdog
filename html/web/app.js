// web/app.js — 调试台前端：**薄客户端**
//
// 重要架构事实（改之前先读这段）：
//   以前页面自建了一份 Session/chain，serve.js 里又有一份 → 两份会话、两条链，
//   链 seq 各算各的，「发通知→投递→确认」三段根本对不上号。
//   现在页面不建会话：状态机、链、投递收件端全在 node 侧同一份 stack 里，
//   页面只负责（a）喂样本（b）发指令（c）投递通知（d）把状态画出来。
//   于是 seq / pending_notify_seq / ACK 配对只有一套口径，「真理在固件」这句话
//   在调试台上也成立：浏览器看到的每一条记录都是真写入的那一条。
//
// 投递语义（此处只有一处可以出错，写死）：
//   通知入链后由本页 POST 到 /api/webhook；收件端 2xx = 送达 ≠ 应答。
//   ACK 只能由「家属在网关端点确认」（POST /api/inbox/ack）产生。

'use strict';

(function () {
  const S = window.WdSchema;
  const C = window.WdWitnessChain;
  const F = window.WdFsm;
  const CLI = window.WdBusClient;
  const NS = window.WdNotifySender;
  const WA = window.WdWriteArbiter;

  const $ = (id) => document.getElementById(id);

  const HTTP = (typeof location !== 'undefined' && location.protocol === 'http:');
  const BASE = HTTP ? location.origin : '';
  const SINK_URL = HTTP ? BASE + '/api/webhook' : '';

  // 与 serve.js newStack() 内的演示目标哈希一致（明文身份不入链，入链的是哈希）
  const TARGETS = { 1: 'a1'.repeat(32), 2: 'b2'.repeat(32) };

  const state = { client: null, sender: null, records: [] };

  // ---- 写权（W2 租约）----
  // 仲裁器活在浏览器里只为了「政策可观察」：真机上这一层在手机端/网关侧，
  // 固件不判「谁有权改」（doc/🔵-physical/03 §4）。token 记在页面上，被抢走
  // 之后旧 token 再写必然失败——这条要能在界面上亲眼看到，而不是相信我们说的。
  const arb = WA.createArbiter({
    onEvent: (e) => logEvent(e.cause === 1 ? 'warn' : 'sys',
      '写权 ' + WA.HOLDER_NAME[e.holder_before] + ' → ' + WA.HOLDER_NAME[e.holder_after] +
      '（' + e.cause_name + '，token=' + arb.token + '）'),
  });
  const wToken = { A: null, B: null, LOCAL: null, SAFETY: null };
  let wLast = null; // {holder, client, token} 最近一次成功的申请

  async function api(path, body) {
    const res = await fetch(BASE + path, body === undefined ? undefined : {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify(body),
    });
    return await res.json();
  }

  async function boot() {
    state.client = new CLI.HttpBusClient(BASE);
    state.sender = new NS.NotifySender({
      transport: SINK_URL ? new NS.HttpWebhookTransport(SINK_URL) : null,
    });
    $('sink-url').textContent = SINK_URL || '不可用（请用 node web/serve.js 打开）';
    const st = await api('/api/state');
    logEvent('sys', '已连上 node 侧会话（同一份链：state=' + st.info.head_seq + ' seq，唯一真源）');
    render(st);
    loadDeliveries();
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

  function render(st) {
    const i = st.info;
    state.records = st.records || [];
    $('s-seq').textContent = i.head_seq;
    $('s-sealed').textContent = i.sealed;
    $('s-esc').textContent = i.esc_level;
    $('s-pending').textContent = i.pending_notify_seq || '—';
    $('s-ro').textContent = i.read_only ? '只读（降级）' : '可写';
    $('s-ro').className = i.read_only ? 'v bad' : 'v ok';
    $('s-counts').textContent =
      'TELEMETRY ' + i.telemetry + ' / ALARM ' + i.alarm + ' / NOTIFY ' + i.notify + ' / ACK ' + i.ack;

    const f = st.field || {};
    $('f-hr').textContent = Math.round(f.phi) || '—';
    $('f-dot1').textContent = (f.dot1 || 0).toFixed(2);
    $('f-dot2').textContent = (f.dot2 || 0).toFixed(2);
    $('f-int').textContent = (f.integral || 0).toFixed(2);
    $('f-thr').textContent = (f.threshold || 0).toFixed(2);
    $('f-below').textContent = f.below_frames || 0;
    $('f-alarm').textContent = S.ALARM_TEXT[f.alarm_level || 0];
    $('f-alarm').className = 'v lv' + (f.alarm_level || 0);

    renderRecords();
  }

  async function refresh() {
    render(await api('/api/state'));
  }

  function renderRecords() {
    const rows = state.records.slice(-24).reverse();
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
    const res = await state.client.sample(hr);
    if (!res || !res.out) { logEvent('bad', '样本 ' + hr + ' 提交失败（无应答）'); return; }
    const out = res.out;
    if (out.err) {
      logEvent('bad', '样本 ' + hr + ' 被拒（err=' + S.STATUS_TEXT[out.err] + '）——判决场未变');
    } else {
      let msg = '样本 ' + hr + '：TELEMETRY';
      if (out.alarmSealed) msg += ' + ALARM（等级跃迁）';
      if (out.notifyLevel) msg += ' + NOTIFY L' + out.notifyLevel + ' [' + E_names(out.notifyChannels) + ']';
      logEvent(out.notifyLevel ? 'warn' : 'ok', msg);
      if (out.notifyLevel) {
        await deliverNotify(out.notifyLevel, out.notifyChannels, res.info);
      }
    }
    // 投递可能已经改了状态，统一以 node 侧为准重画（只有一份链，不会各说各话）
    const st = await api('/api/state');
    render({ info: res.info, records: st.records, field: st.field });
  }

  // 投递一条已入链的通知（transport 层，不入链、不产生 ACK）
  async function deliverNotify(level, channels, info) {
    const seq = (info && info.pending_notify_seq) || 0;
    if (!seq) {
      logEvent('bad', '不投递：拿不到 notify_seq（这条通知没入链？）——无配对键的投递无法回溯');
      return;
    }
    const r = await state.sender.deliver({
      notify_seq: seq, level, channel_mask: channels,
      sent_ts: Math.floor(Date.now() / 1000), target_hash: TARGETS[level],
    });
    if (r.delivered) {
      logEvent('ok', '投递送达：L' + level + ' seq=' + seq + '（试 ' + r.attempts +
        ' 次，收件端 2xx）——送达≠应答，链上仍等 ACK');
    } else {
      logEvent('bad', '投递失败：L' + level + ' seq=' + seq + '（试 ' + r.attempts +
        ' 次，最后错误 ' + r.lastError + '）——失败是事实，不吞');
    }
    loadDeliveries();
  }

  async function loadDeliveries() {
    if (!SINK_URL) { $('deliveries').innerHTML = '<div class="ev ev-bad">无收件端（file:// 打开）</div>'; return; }
    try {
      const j = await api('/api/deliveries');
      $('sink-mode').textContent = j.mode === 'fail' ? '故障（模拟不可用）' : '可用';
      $('sink-mode').className = j.mode === 'fail' ? 'bad' : 'ok';
      $('deliveries').innerHTML = (j.deliveries || []).slice().reverse().map((d) => {
        const b = d.body || {};
        return '<div class="ev ' + (d.rejected ? 'ev-bad' : 'ev-ok') + '">' +
          '[' + d.received_ts + '] ' + (d.rejected ? '拒收 5xx' : '收下 200') +
          ' seq=' + b.notify_seq + ' L' + b.level + ' ch=' + b.channel_mask + '</div>';
      }).join('') || '<div class="ev ev-sys">（尚无投递）</div>';
    } catch (e) {
      $('deliveries').innerHTML = '<div class="ev ev-bad">读收件记录失败：' + e.message + '</div>';
    }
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
    await refresh();
    return r;
  }

  // ---- 写权面板 ----
  function wNow() { return Date.now() >>> 0; }

  function renderWrite() {
    const p = WA.peek(arb, wNow());
    $('w-holder').textContent = p.holder_name;
    $('w-holder').className = 'v ' + (p.holder === WA.HOLDER.NONE ? '' : (p.holder === WA.HOLDER.SAFETY ? 'bad' : 'ok'));
    $('w-client').textContent = p.holder === WA.HOLDER.NONE ? '—' :
      ({ 1: 'REMOTE#' + p.client, 2: 'LOCAL', 3: 'SAFETY' })[p.holder];
    $('w-token').textContent = p.token;
    $('w-left').textContent = p.holder === WA.HOLDER.NONE ? '—' :
      (p.expired ? '已过期（下次动作时释放）' : ((p.expiresAt - wNow()) / 1000).toFixed(1) + 's');
  }

  function askWrite(label, holder, client) {
    const r = WA.request(arb, holder, wNow(), client);
    if (r.ok) {
      wToken[label] = r.token;
      wLast = { holder, client, token: r.token, label };
      logEvent('ok', label + ' 取得写权：token=' + r.token + (r.renewed ? '（续租，token 未变）' : ''));
    } else {
      // 被拒绝时**不更新** token：旧 token 留在页面上，正好用来演示"它已经不管用了"
      logEvent('bad', label + ' 申请写权被拒：' + r.reason +
        '（' + S.STATUS_TEXT[r.err] + '）——状态未变，别把被拒当成功');
    }
    renderWrite();
  }

  function tryWrite() {
    if (!wLast) { logEvent('bad', '试写前没有任何一次成功申请'); return; }
    const r = WA.canWrite(arb, wLast.token, wNow());
    if (r.ok) {
      logEvent('ok', '试写阈值 通过：持权 ' + WA.HOLDER_NAME[r.holder] + ' token=' + wLast.token +
        '（业务上这才轮到 fw 侧受理，写权的意义就是"轮到谁"）');
    } else {
      logEvent('bad', '试写阈值 被拦：' + r.reason + '（token=' + wLast.token +
        '）——覆盖 ≠ 成功，旧代际一律拒');
    }
    renderWrite();
  }

  async function setSinkMode(mode) {
    if (!SINK_URL) { logEvent('bad', '无收件端可配置'); return; }
    const j = await api('/api/sink-mode', { mode });
    logEvent(j.ok ? 'sys' : 'bad', '收件端设为 ' + (j.mode === 'fail' ? '故障' : '可用'));
    loadDeliveries();
  }

  // 家属在网关端点确认 → 真 ACK 入链（唯一产生责任事实的路径）
  async function inboxAck() {
    if (!SINK_URL) { logEvent('bad', '无收件端，无法确认'); return; }
    const j = await api('/api/inbox/ack', { method: S.ESC.ACK_METHOD_APP });
    if (j.ok) {
      logEvent('ok', '家属确认：ACK 入链 seq=' + j.seq + '（head_seq=' + j.head_seq + '，ack 计数 ' + j.ack + '）');
    } else {
      logEvent('bad', '家属确认被拒：' + j.error + '（没有待应答通知时不该有 ACK）');
    }
    await refresh();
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
    $('btn-reset').onclick = async () => {
      $('events').innerHTML = '';
      await api('/api/reset', {});
      await boot();
    };

    $('btn-cmd').onclick = () => runCmd($('cmd').value);
    $('cmd').addEventListener('keydown', (e) => { if (e.key === 'Enter') runCmd($('cmd').value); });

    document.querySelectorAll('[data-cmd]').forEach((b) => {
      b.onclick = () => runCmd(b.getAttribute('data-cmd'));
    });
    document.querySelectorAll('[data-degrade]').forEach((b) => {
      b.onclick = async () => {
        // 模拟「锚点被擦」：链内容还在，但提交点没了 → 降级只读（改的是 node 侧那份链）
        await api('/api/degrade', {});
        logEvent('warn', '已注入降级：锚点被擦（有帧无提交点）→ 之后所有写入返 DEGRADED');
        await refresh();
      };
    });

    $('btn-ack').onclick = () => runCmd('ACK ' + 'a1'.repeat(32) + ' 1');

    // ---- 投递面板 ----
    $('btn-sink-ok').onclick = () => setSinkMode('ok');
    $('btn-sink-fail').onclick = () => setSinkMode('fail');
    $('btn-inbox-ack').onclick = () => inboxAck();

    // ---- 写权面板 ----
    $('btn-w-remote-a').onclick = () => askWrite('手机A', WA.HOLDER.REMOTE, 1);
    $('btn-w-remote-b').onclick = () => askWrite('手机B', WA.HOLDER.REMOTE, 2);
    $('btn-w-local').onclick = () => askWrite('本机', WA.HOLDER.LOCAL, 0);
    $('btn-w-safety').onclick = () => askWrite('安全通道', WA.HOLDER.SAFETY, 0);
    $('btn-w-renew').onclick = () => {
      if (!wLast) { logEvent('bad', '还没有可续租的写权'); return; }
      const r = WA.renew(arb, wLast.token, wNow());
      logEvent(r.ok ? 'ok' : 'bad', '续租 ' + wLast.label + '：' +
        (r.ok ? '顺延至 ' + ((r.expiresAt - wNow()) / 1000).toFixed(1) + 's' : r.reason));
      renderWrite();
    };
    $('btn-w-release').onclick = () => {
      if (!wLast) { logEvent('bad', '还没有可交还的写权'); return; }
      const r = WA.release(arb, wLast.token, wNow());
      logEvent(r.ok ? 'sys' : 'bad', '交还 ' + wLast.label + '：' + (r.ok ? '已回到无人持有' : r.reason));
      renderWrite();
    };
    $('btn-w-write').onclick = () => tryWrite();
    renderWrite();
  }

  window.addEventListener('DOMContentLoaded', () => { wire(); boot(); });
})();
