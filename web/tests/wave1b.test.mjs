import test from 'node:test';
import assert from 'node:assert/strict';
import { readFile } from 'node:fs/promises';
import { validName } from '../src/config.js';
import { changeList } from '../src/history.js';
import { errorReason, readWithBusyRetry, isBusyError, connectionLost } from '../src/workflows.js';
import { timeoutError, isReadOp } from '../src/connection/client.js';
import { baseBubble, disconnectedBubble, recoveryAction, connectionStateText, pollOutcome, pickPort, expectedDropActive, ACTIONS, EXPECTED_DROP_MS } from '../src/bubble.js';
import { sensorWarning, sensorStates, SensorWatch, statusDiagnostics, motionDiagnostics, hallDataText, motionSummaryText, calibrationView, calibrationStateText, phaseName } from '../src/diagnostics.js';

const live = { hasDevice: true, alive: true, ready: true, revisionMatch: true, changes: 0, canReconnect: true };

test('模板名拒绝 emoji 等 4 字节字符，中文 BMP 字符仍可用', () => {
  assert.throws(() => validName('😀'), /不支持/);
  assert.throws(() => validName('模板😀'), /不支持/);
  validName('模板一');
});

test('旋钮输出轴：首页下拉写草稿并记修改，改动清单写明 X → Y', async () => {
  const knob = (axis) => ({ enabled: true, axis, invert: false, gain: 1 });
  const base = { config: {}, motion: { knobs: [knob(0), knob(1)] } }, draft = structuredClone(base);
  draft.motion.knobs[0].axis = 1;
  const list = changeList(base, draft);
  assert.equal(list.length, 1); assert.match(list[0].text, /输出轴：X → Y/);
  // DOM 编排层：knob-axis 下拉的 change 必须写入当前旋钮草稿并 mark()，否则修改不会进入“应用并保存”。
  const app = await readFile(new URL('../src/app.js', import.meta.url), 'utf8');
  assert.match(app, /selectField\('knob-axis'[^\n]*onchange: event => \{ if \(!knob\) return; knob\.axis = Number\(event\.target\.value\); mark\(\); \}/);
});

test('错误原因带错误码，不重复前缀；DOMException 用 name', () => {
  assert.equal(errorReason(Object.assign(new Error('串口已断开。'), { code: 'DISCONNECTED' })), 'DISCONNECTED：串口已断开');
  assert.equal(errorReason(Object.assign(new Error('BUSY 设备忙'), { code: 'BUSY' })), 'BUSY 设备忙');
  const dom = new Error('No port selected by the user.'); dom.name = 'NotFoundError'; dom.code = 8;
  assert.equal(errorReason(dom), 'NotFoundError：No port selected by the user');
  assert.equal(errorReason(null), '未知错误');
  assert(connectionLost({ client: { alive: false } }, new Error('x')));
  assert(!connectionLost({ client: { alive: true } }, Object.assign(new Error('x'), { code: 'BUSY' })));
});

test('只读请求超时说明设置未改变；写请求超时提示结果未知', () => {
  assert(isReadOp('get_status')); assert(!isReadOp('save_config'));
  const read = timeoutError('get_motion'), write = timeoutError('save_config');
  assert.equal(read.code, 'TIMEOUT'); assert.equal(read.write, false); assert.match(read.message, /设置未因此改变/);
  assert.equal(write.write, true); assert.match(write.message, /结果未知/);
});

test('断连气泡：写明原因并附“重新连接”；不能重连时不给按钮', () => {
  const error = Object.assign(new Error('串口已断开，请重新连接并读回'), { code: 'DISCONNECTED' });
  const b = baseBubble({ ...live, alive: false, drop: { error } });
  assert.equal(b.kind, 'err'); assert.equal(b.title, '连接已断开'); assert.match(b.body, /^DISCONNECTED：串口已断开/);
  assert.deepEqual(b.action, ACTIONS.reconnect); assert.equal(b.action.label, '重新连接');
  assert.equal(disconnectedBubble({ error }, false).action, undefined);
  const manual = baseBubble({ ...live, alive: false, drop: null });
  assert.equal(manual.kind, 'info'); assert.equal(manual.title, '已断开连接'); assert.equal(manual.action.id, 'reconnect');
  assert.equal(baseBubble({ hasDevice: false }).title, '尚未连接设备');
  assert.equal(baseBubble({ connecting: true, hasDevice: true }).title, '正在连接…');
});

test('预期断开（确认重启 / 进入UF2）用普通提示，不是红色出错', () => {
  const reboot = baseBubble({ ...live, alive: false, drop: { expected: 'reboot_to_saved_mode' } });
  assert.equal(reboot.kind, 'info'); assert.equal(reboot.title, '设备正在重启'); assert.equal(reboot.action.id, 'reconnect');
  const boot = baseBubble({ ...live, alive: false, drop: { expected: 'enter_bootloader' } });
  assert.equal(boot.kind, 'info'); assert.match(boot.title, /UF2 下载模式/); assert.match(boot.body, /RPI-RP2/);
  const t0 = 1000, drop = { op: 'reboot_to_saved_mode', until: t0 + EXPECTED_DROP_MS };
  assert(expectedDropActive(drop, t0)); assert(!expectedDropActive(drop, t0 + EXPECTED_DROP_MS)); assert(!expectedDropActive(null, t0));
});

test('#connection-state 断开时直接给最终文字，不闪“未连接”', () => {
  const base = { connecting: false, alive: false, simulated: false, ready: false };
  assert.equal(connectionStateText({ ...base, hadHello: true, drop: null }), '已断开');
  assert.equal(connectionStateText({ ...base, hadHello: true, drop: { error: new Error('x') } }), '连接中断 / 结果待读回');
  assert.equal(connectionStateText({ ...base, hadHello: true, drop: { expected: 'reboot_to_saved_mode' } }), '设备重启中');
  assert.equal(connectionStateText({ ...base, hadHello: true, drop: { expected: 'enter_bootloader' } }), '已进入 UF2 下载模式');
  assert.equal(connectionStateText({ ...base, hadHello: false, drop: null }), '未连接');
  assert.equal(connectionStateText({ ...base, connecting: true }), '连接中');
  assert.equal(connectionStateText({ ...base, alive: true, ready: true }), '已连接并完成读回');
  assert.equal(connectionStateText({ ...base, alive: true, ready: false }), '读回未完成');
  assert.equal(connectionStateText({ ...base, alive: true, simulated: true }), '模拟会话');
});

test('读回未完成 / 设备仍忙：气泡与出错提示都附“重新读取设置”', () => {
  const b = baseBubble({ ...live, ready: false });
  assert.equal(b.kind, 'err'); assert.deepEqual(b.action, ACTIONS.read); assert.equal(b.action.label, '重新读取设置');
  assert.deepEqual(baseBubble({ ...live, revisionMatch: false }).action, ACTIONS.read);
  assert.deepEqual(recoveryAction({ ...live, ready: false }), ACTIONS.read);
  assert.deepEqual(recoveryAction({ ...live, alive: false }), ACTIONS.reconnect);
  assert.equal(recoveryAction({ ...live, alive: false, canReconnect: false }), undefined);
  assert.equal(recoveryAction(live), undefined);
  assert.equal(recoveryAction({ hasDevice: false }), undefined);
});

test('IO4 草稿脏时气泡指向“应用并保存 IO4 设置”，其他修改照常“还原修改”', () => {
  const io4 = baseBubble({ ...live, io4Draft: true });
  assert.equal(io4.kind, 'warn'); assert.equal(io4.title, '有 1 处修改还没应用');
  assert.match(io4.body, /应用并保存 IO4 设置/); assert.doesNotMatch(io4.body, /其他修改/); assert.deepEqual(io4.action, ACTIONS.io4);
  const mixed = baseBubble({ ...live, io4Draft: true, changes: 2, modeDraft: true });
  assert.equal(mixed.title, '有 4 处修改还没应用'); assert.match(mixed.body, /其他修改/); assert.equal(mixed.action.id, 'io4');
  const plain = baseBubble({ ...live, changes: 2 });
  assert.equal(plain.action.label, '还原修改'); assert.equal(plain.action.id, 'read');
  assert.equal(baseBubble({ ...live, deviceUnsaved: true }).title, '设置已应用，还没保存');
  assert.equal(baseBubble(live).kind, 'ok');
});

test('遥测轮询连续 3 次失败才报错且只报一次，成功一次即恢复', () => {
  let f = 0, reports = 0;
  for (let i = 0; i < 5; i++) { const r = pollOutcome(f, false); f = r.failures; if (r.report) reports++; if (i < 2) assert(!r.report); }
  assert.equal(reports, 1); assert.equal(f, 5);
  const ok = pollOutcome(f, true); assert.deepEqual(ok, { failures: 0, report: false, recovered: true });
  assert.equal(pollOutcome(1, true).recovered, false);
});

test('重新连接优先沿用上次授权的串口，重新枚举后按 VID/PID 找回，找不到再让用户选择', () => {
  const port = (vid, pid) => ({ getInfo: () => ({ usbVendorId: vid, usbProductId: pid }) });
  const last = port(0x2e8a, 0x000a), again = port(0x2e8a, 0x000a), other = port(0x1234, 1);
  assert.equal(pickPort(last, [other, last]), last);
  assert.equal(pickPort(last, [other, again]), again);
  assert.equal(pickPort(last, [other]), null);
  assert.equal(pickPort(last, [again, port(0x2e8a, 0x000a)]), null); // 两个同型号：不猜，交给用户选择
  assert.equal(pickPort(null, [last]), null);
  const bare = {}; assert.equal(pickPort(bare, []), bare); assert.equal(pickPort(bare, [other]), null);
});

test('初始读回只对 BUSY 短暂重试；其他错误、会话断开或次数用尽立即抛出', async () => {
  const busy = () => Object.assign(new Error('设备仍在应用/维护'), { code: 'BUSY' });
  const wait = async () => {};
  let n = 0;
  assert.equal(await readWithBusyRetry(async () => { if (++n < 3) throw busy(); return 'ok'; }, { wait }), 'ok'); assert.equal(n, 3);
  n = 0; await assert.rejects(readWithBusyRetry(async () => { n++; throw busy(); }, { retries: 2, wait }), e => isBusyError(e)); assert.equal(n, 3);
  n = 0; await assert.rejects(readWithBusyRetry(async () => { n++; throw new Error('坏应答'); }, { wait }), /坏应答/); assert.equal(n, 1);
  let alive = true; n = 0;
  await assert.rejects(readWithBusyRetry(async () => { n++; throw busy(); }, { wait: async () => { alive = false; }, alive: () => alive }), e => isBusyError(e)); assert.equal(n, 1);
});

test('传感器警示：无快照/未就绪为“无数据”，质量码转文字，未知码不猜含义', () => {
  assert.deepEqual(sensorStates(null), { hall: '无数据', knob0: '无数据', knob1: '无数据' });
  assert.deepEqual(sensorStates({ sample_ready: false }), { hall: '无数据', knob0: '无数据', knob1: '无数据' });
  const m = { sample_ready: true, adc_started: true, ssi_started: true, hall: { valid: false, quality: 5 }, knobs: [{ enabled: true, valid: true, quality: 0 }, { enabled: false, quality: 1 }] };
  assert.deepEqual(sensorStates(m), { hall: '信号弱', knob0: null, knob1: null });
  assert.equal(sensorWarning('hall', { ...m, hall: { valid: true, quality: 0 } }), null);
  assert.equal(sensorWarning('hall', { ...m, hall: { valid: false, quality: 1 } }), null); // Disabled：首页已有开关文字，不重复警示
  assert.equal(sensorWarning('hall', { ...m, hall: { quality: 42 } }), '状态码 42');
  assert.equal(sensorWarning('hall', { ...m, adc_started: false }), '采集未启动');
  assert.equal(sensorWarning('knob0', { ...m, ssi_started: false }), '采集未启动');
  assert.equal(sensorWarning('knob1', { ...m, knobs: [m.knobs[0], { enabled: true, quality: 2 }] }), 'CRC 错');
  assert.equal(sensorWarning('knob0', { ...m, knobs: 'bad' }), '无数据');
  assert.equal(sensorWarning('hall', { ...m, hall: null }), '无数据');
});

test('传感器状态去抖：连续 3 次才生效，初始正常不记，变化与恢复各记一次', () => {
  const w = new SensorWatch(3), ok = { hall: null }, weak = { hall: '信号弱' };
  for (let i = 0; i < 3; i++) assert.deepEqual(w.update(ok), []);
  assert.equal(w.get('hall'), null);
  assert.deepEqual(w.update(weak), []); assert.deepEqual(w.update(ok), []); assert.deepEqual(w.update(weak), []); // 抖动不生效
  w.update(weak); const changes = w.update(weak);
  assert.equal(changes.length, 1); assert.equal(changes[0].text, '滑轨传感器：信号弱'); assert.equal(w.get('hall'), '信号弱');
  assert.deepEqual(w.update(weak), []); // 同一状态不重复记
  w.update(ok); w.update(ok); assert.equal(w.update(ok)[0].text, '滑轨传感器恢复正常');
  w.reset(); assert.equal(w.get('hall'), null);
  const first = new SensorWatch(1); assert.equal(first.update({ knob1: '失跟踪' })[0].text, '右旋钮传感器：失跟踪');
});

test('get_status 可选健康字段：缺失 / 类型不对一律省略，旧固件不显示', () => {
  assert.deepEqual(statusDiagnostics(null), []); assert.deepEqual(statusDiagnostics({}), []);
  assert.deepEqual(statusDiagnostics({ flash_bytes: '4MiB', flash_ok: 'yes', app_recoveries: -1, core0_max_us: 1.5, sensor_fault_mask: 2 ** 33 }), []);
  const rows = Object.fromEntries(statusDiagnostics({ flash_bytes: 4 * 1048576, flash_ok: false, app_recoveries: 2, core0_max_us: 180, sensor_fault_mask: 5 }));
  assert.equal(rows['Flash 容量'], '4 MiB'); assert.match(rows['Flash 状态'], /异常/);
  assert.equal(rows['配置恢复次数'], '2'); assert.equal(rows['核心0最长处理'], '180 µs'); assert.equal(rows['传感器故障位'], '0x5（位 0、2）');
  assert.equal(Object.fromEntries(statusDiagnostics({ flash_bytes: 0, sensor_fault_mask: 0 }))['传感器故障位'], '无');
  assert.equal(Object.fromEntries(statusDiagnostics({ flash_bytes: 2048 }))['Flash 容量'], '2 KiB');
});

test('运动遥测新增诊断字段判空：缺失整行省略，残缺快照不抛错', () => {
  assert.deepEqual(motionDiagnostics(null), []); assert.deepEqual(motionDiagnostics({ sample_ready: false, hall: { signal: 9 } }), []);
  assert.deepEqual(motionDiagnostics({ sample_ready: true }), []);
  assert.deepEqual(motionDiagnostics({ sample_ready: true, hall: 'x', knobs: [null, 7], routing: [], telemetry_dropped: 0 }), []);
  const lines = motionDiagnostics({ sample_ready: true, hall: { signal: 812.25 }, knobs: [{ crc_errors: 3, weak_field: 'x' }, { loss_of_track: 1 }], routing: { owners: [1, 'hall'], switches: 4, queue_full: 1.5 }, telemetry_dropped: 2 });
  assert.deepEqual(lines, ['滑轨信号：812.3 ADC count', '左旋钮：CRC 错 3', '右旋钮：失跟踪 1', '来源接管：当前来源 1 / hall · 切换 4', '遥测丢弃：2']);
  const arrLines = motionDiagnostics({ sample_ready: true, routing: { owners: [1, 3], switches: [2, 1], discarded: [0, -1.5], discarded_abs: [0, 1.5], queue_full: 0, hall_superseded: 4 } });
  assert.deepEqual(arrLines, ['来源接管：当前来源 1 / 3 · 切换 2 / 1 · 丢弃 0 / -1.50 · 丢弃绝对量 0 / 1.50 · 队列满 0 · 滑轨被接替 4']);
  assert.equal(hallDataText(null), '等待设备遥测');
  assert.match(hallDataText({ sample_ready: true }), /三路 ADC：—\n滑轨：等待有效校准或信号\n质量：—（无数据）/);
  assert.match(motionSummaryText({ sample_ready: true }), /采集 ADC 未知 \/ SSI 未知/);
  assert.equal(calibrationView({ calibration: 'x' }).enabled, null);
  assert.equal(calibrationStateText({}), '校准状态未读取');
  assert.equal(phaseName(99), '阶段 99'); assert.equal(phaseName(undefined), '阶段未知');
});

test('自动重连序号校验与 ACK 前未确认断开文案', async () => {
  const { serialMatches } = await import('../src/bubble.js');
  assert.equal(serialMatches(null, 'AAA'), true);
  assert.equal(serialMatches('AAA', 'AAA'), true);
  assert.equal(serialMatches('AAA', 'BBB'), false);
  assert.equal(serialMatches('AAA', ''), false);
  const u = disconnectedBubble({ uncertain: 'enter_bootloader' }, true);
  assert.equal(u.kind, 'warn'); assert.match(u.body, /RPI-RP2/); assert.equal(u.action.id, 'reconnect');
  assert.equal(connectionStateText({ alive: false, drop: { uncertain: 'enter_bootloader' } }), '结果未知 / 连接已断');
});

test('底栏左下角展示等宽 Web 版本号', async () => {
  const html = await readFile(new URL('../index.html', import.meta.url), 'utf8');
  assert.match(html, /id="web-version"[^>]*>v\d+\.\d+/);
});

test('设备面板点击左右旋钮与滑轨会切换右侧检查器', async () => {
  const app = await readFile(new URL('../src/app.js', import.meta.url), 'utf8');
  assert.match(app, /\['knobL',\s*'knobR',\s*'slider'\][\s\S]*?\.onclick\s*=[\s\S]*?select\(\{\s*type\s*\}\)/);
});

test('滑轨填充条从中间基准点（50%）向输出位置左右展开', async () => {
  const { sliderFill } = await import('../src/knob-preview.js');
  const near = (a, b) => Math.abs(a - b) < 1e-9;
  assert.deepEqual(sliderFill(0.5), { left: 50, width: 0 });
  assert.deepEqual(sliderFill(0.75), { left: 50, width: 25 });
  assert.deepEqual(sliderFill(0.25), { left: 25, width: 25 });
  const right = sliderFill(0.8); assert(near(right.left, 50) && near(right.width, 30));
  const left = sliderFill(0.1); assert(near(left.left, 10) && near(left.width, 40));
  assert.deepEqual(sliderFill(-0.2), { left: 0, width: 50 });
  assert.deepEqual(sliderFill(1.5), { left: 50, width: 50 });
  assert.deepEqual(sliderFill(NaN), { left: 50, width: 0 });
});
