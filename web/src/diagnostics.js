/** 运动遥测 / 设备状态的只读诊断视图（纯函数，不碰 DOM、不发请求）。
 * 所有字段都可能缺失：旧固件、后端尚未提供的增量字段或残缺应答一律优雅省略，不抛错。
 * 数字码顺序与固件枚举一致：hall::Quality、knobs::Quality、hall::CalibrationStage /
 * CalibrationError / CalibrationFailReason。未知码显示“状态码 N / 阶段 N”，不猜含义。
 */
const num = value => typeof value === 'number' && Number.isFinite(value);
const int = value => Number.isInteger(value) && value >= 0;
const fixed = (value, digits) => num(value) ? value.toFixed(digits) : '—';

export const PHASES = ['未启动', '空场采集', '等待传感器参考', '参考采集', '等待毫米标签', '标签采集', '检查曲线', '全轨扫描', '完成', '失败', '取消'];
/** 校准阶段名；越界显示“阶段 N”，缺失显示“阶段未知”。 */
export function phaseName(stage) {
  if (!int(stage)) return '阶段未知';
  return PHASES[stage] ?? '阶段 ' + stage;
}

// hall::Quality：Valid, Disabled, Uncalibrated, SamplingError, Saturated, WeakField, OffCurve, Ambiguous, Calibrating, Suspended
// Disabled 是用户关闭或无有效校准时的正常状态，首页已有开关文字，不重复警示。
const HALL_QUALITY = [null, null, '未校准', '采样出错', '信号饱和', '信号弱', '偏离校准曲线', '歧义', '正在校准', '采集暂停'];
// knobs::Quality：Valid, TransportError, CrcError, StrongField, WeakField, ReservedField, LossOfTrack, Reference, Ambiguous, Gap, Suspended
// Reference / Gap 是重建参考的瞬时状态，不作为警示；持续无效时读数仍显示“暂无有效位置”。
const KNOB_QUALITY = [null, '通信错误', 'CRC 错', '磁场过强', '磁场过弱', '磁场状态异常', '失跟踪', null, '歧义', null, '采集暂停'];
const qualityText = (table, code) => int(code) ? (code < table.length ? table[code] : '状态码 ' + code) : undefined;

/** 单个传感器的警示文字；null 表示正常 / 不需要提示。motion 为 null 表示设备支持遥测但还没有快照。 */
export function sensorWarning(kind, motion) {
  if (!motion || typeof motion !== 'object' || !motion.sample_ready) return '无数据';
  if (kind === 'hall') {
    if (motion.adc_started === false) return '采集未启动';
    const hall = motion.hall;
    if (!hall || typeof hall !== 'object') return '无数据';
    const text = qualityText(HALL_QUALITY, hall.quality);
    if (text !== undefined) return text;
    return hall.valid === true ? null : '无数据';
  }
  const index = kind === 'knob1' ? 1 : 0, knob = Array.isArray(motion.knobs) ? motion.knobs[index] : null;
  if (motion.ssi_started === false) return '采集未启动';
  if (!knob || typeof knob !== 'object') return '无数据';
  if (knob.enabled === false) return null;
  const text = qualityText(KNOB_QUALITY, knob.quality);
  if (text !== undefined) return text;
  return knob.valid === true ? null : '无数据';
}
export const SENSOR_LABELS = { hall: '滑轨', knob0: '左旋钮', knob1: '右旋钮' };
export function sensorStates(motion) {
  return { hall: sensorWarning('hall', motion), knob0: sensorWarning('knob0', motion), knob1: sensorWarning('knob1', motion) };
}

/** 去抖的传感器状态：同一状态连续出现 stable 次才生效，避免 10Hz 轮询里的瞬时抖动刷屏。
 * update() 返回已生效的变化，供历史操作记一条；初始即正常的不记录。 */
export class SensorWatch {
  constructor(stable = 3) { this.stable = stable; this.reset(); }
  reset() { this.shown = new Map(); this.candidate = new Map(); this.count = new Map(); }
  get(key) { return this.shown.get(key) ?? null; }
  update(states) {
    const changes = [];
    for (const [key, value] of Object.entries(states)) {
      if (this.candidate.get(key) !== value || !this.count.has(key)) { this.candidate.set(key, value); this.count.set(key, 0); }
      const seen = this.count.get(key) + 1; this.count.set(key, seen);
      if (seen < this.stable) continue;
      const known = this.shown.has(key), before = this.shown.get(key) ?? null;
      if (known && before === value) continue;
      this.shown.set(key, value);
      if (!known && value === null) continue;
      const name = (SENSOR_LABELS[key] ?? key) + '传感器';
      changes.push({ key, from: before, to: value, text: value ? name + '：' + value : name + '恢复正常' });
    }
    return changes;
  }
}

// hall::CalibrationError / CalibrationFailReason
const CALIBRATION_ERRORS = [null, '磁铁未移开', '采样出错', '信号饱和', '噪声过大', '参考信号弱', '校准曲线无效', '行程覆盖不足', '超时', '已取消'];
const FAIL_REASONS = [null, 'ADC 帧错误', '采样序号中断', '采样间隔过长', '静态漂移', '曲线歧义', '扫描时位置歧义', '扫描时偏离曲线', '扫描时信号弱'];
const codeText = (table, code, unknown) => int(code) ? (code < table.length ? table[code] : unknown + ' ' + code) : null;
export const MIN_CALIBRATION_NODES = 7;
const REFERENCE_KEYS = [0, 1, 2].map(i => 'calibration_reference:' + i);

/** 实验页校准引导：当前阶段、进度、失败原因，以及该阶段可用的按钮键。
 * enabled 为 null 表示无法判断阶段（旧固件/缺字段），保持原来的全部可用逻辑。 */
export function calibrationView(motion) {
  const c = motion && typeof motion === 'object' && motion.calibration && typeof motion.calibration === 'object' ? motion.calibration : null;
  if (!c) return { stage: null, phase: '校准状态未读取', progress: '', problem: '', next: '', enabled: null };
  const stage = int(c.stage) ? c.stage : null, phase = phaseName(c.stage);
  const progress = int(c.collected) && int(c.required) && c.required > 0 ? c.collected + '/' + c.required : '';
  const error = codeText(CALIBRATION_ERRORS, c.error, '错误码'), reason = codeText(FAIL_REASONS, c.fail_reason, '原因码');
  const problem = error || reason ? '未通过：' + [error, reason].filter(Boolean).join(' · ') : '';
  let enabled = null, next = '';
  const nodes = int(c.nodes) ? c.nodes : null;
  if (stage === 0 || stage === 8 || stage === 9 || stage === 10) { enabled = ['calibration_start']; next = '填写实测端点、移开磁铁后，点“开始空场校准”。'; }
  else if (stage === 1 || stage === 3 || stage === 5 || stage === 6) { enabled = ['calibration_cancel']; next = '设备正在采集，请保持静止，稍候自动进入下一步。'; }
  else if (stage === 2) {
    const ref = int(c.next_reference) && c.next_reference < 3 ? c.next_reference : null;
    enabled = [...(ref === null ? REFERENCE_KEYS : [REFERENCE_KEYS[ref]]), 'calibration_cancel'];
    next = ref === null ? '把磁铁放到对应传感器上方，采集 H1～H3 参考。' : '把磁铁放到 H' + (ref + 1) + ' 上方，点“采集 H' + (ref + 1) + ' 参考”。';
  } else if (stage === 4) {
    const enough = nodes === null || nodes >= MIN_CALIBRATION_NODES;
    enabled = ['calibration_node', ...(enough ? ['calibration_begin_sweep'] : []), 'calibration_cancel'];
    next = '移到实测位置、填写毫米标签后采集' + (nodes === null ? '' : '（已采 ' + nodes + ' 个）') + (enough ? '；采完后点“检查曲线并开始全轨扫描”。' : '；至少 ' + MIN_CALIBRATION_NODES + ' 个后可开始全轨扫描。');
  } else if (stage === 7) { enabled = ['calibration_finish', 'calibration_cancel']; next = '沿全程来回推动滑块，覆盖两端后点“结束扫描并采用候选”。'; }
  return { stage, phase, progress, problem, next, enabled: enabled && new Set(enabled) };
}

/** 设备卡片：三路 ADC、滑轨位置与质量。 */
export function hallDataText(m) {
  if (!m || typeof m !== 'object') return '等待设备遥测';
  if (!m.sample_ready) return '等待设备采用采集配置';
  const hall = m.hall && typeof m.hall === 'object' ? m.hall : null;
  const adc = Array.isArray(m.raw_adc) ? m.raw_adc.join(' / ') : '—';
  const position = hall?.valid && num(hall.mm) ? hall.mm.toFixed(2) + ' mm · 归一化输出 ' + fixed(hall.output, 4) : '等待有效校准或信号';
  const warning = sensorWarning('hall', m);
  return '三路 ADC：' + adc + '\n滑轨：' + position + '\n质量：' + (int(hall?.quality) ? hall.quality : '—') + (warning ? '（' + warning + '）' : '') + (num(hall?.signal) ? '\n信号：' + hall.signal.toFixed(1) + ' ADC count' : '');
}
/** 实验页校准区上方的一行摘要。 */
export function motionSummaryText(m) {
  if (!m || typeof m !== 'object') return '等待当前设备的真实遥测';
  if (!m.sample_ready) return '采集尚未采用配置';
  const hall = m.hall && typeof m.hall === 'object' ? m.hall : null, view = calibrationView(m);
  const started = value => value === true ? '已启动' : value === false ? '失败' : '未知';
  const parts = ['采集 ADC ' + started(m.adc_started) + ' / SSI ' + started(m.ssi_started)];
  if (Array.isArray(m.raw_adc)) parts[0] += ' · 三ADC ' + m.raw_adc.join(' / ');
  parts.push('滑轨 ' + (hall?.valid && num(hall.mm) ? hall.mm.toFixed(2) + ' mm · 输出 ' + fixed(hall.output, 4) : '无有效输出，质量 ' + (int(hall?.quality) ? hall.quality : '—')));
  parts.push(view.phase + (view.progress ? ' ' + view.progress : ''));
  if (num(m.core1_max_service_us)) parts.push('核心1最大服务 ' + m.core1_max_service_us + ' µs');
  return parts.join('；');
}
export function calibrationStateText(m) {
  const view = calibrationView(m), c = m?.calibration;
  if (!c) return '校准状态未读取';
  return [view.phase + (view.progress ? ' · 进度 ' + view.progress : ''), int(c.job_id) ? 'job ' + c.job_id : null, int(m.calibration_generation) ? 'generation ' + m.calibration_generation : null, m.running ? '其他来源继续工作' : null].filter(Boolean).join(' · ');
}

const KNOB_COUNTERS = [['crc_errors', 'CRC 错'], ['transport_errors', '通信错误'], ['field_errors', '磁场异常'], ['strong_field', '磁场过强'], ['weak_field', '磁场过弱'], ['loss_of_track', '失跟踪'], ['ambiguous', '歧义'], ['gaps', '采样间隔'], ['gap', '采样间隔']];
const ROUTING_FIELDS = [['switches', '切换'], ['discarded', '丢弃'], ['discarded_abs', '丢弃绝对量'], ['queue_full', '队列满'], ['hall_superseded', '滑轨被接替']];
const listText = value => Array.isArray(value) ? value.map(v => typeof v === 'number' || typeof v === 'string' ? String(v) : '—').join(' / ')
  : value && typeof value === 'object' ? Object.entries(value).filter(([, v]) => typeof v === 'number' || typeof v === 'string').map(([k, v]) => k + ' ' + v).join(' · ') : typeof value === 'number' || typeof value === 'string' ? String(value) : '';
/** 后端增量诊断（滑轨信号、旋钮错误计数、来源接管统计）；缺失的字段整行省略。 */
export function motionDiagnostics(m) {
  if (!m || typeof m !== 'object' || !m.sample_ready) return [];
  const lines = [];
  if (num(m.hall?.signal)) lines.push('滑轨信号：' + m.hall.signal.toFixed(1) + ' ADC count');
  if (Array.isArray(m.knobs)) m.knobs.slice(0, 2).forEach((knob, i) => {
    if (!knob || typeof knob !== 'object') return;
    const counts = KNOB_COUNTERS.filter(([key]) => int(knob[key])).map(([key, label]) => label + ' ' + knob[key]);
    if (counts.length) lines.push((i ? '右旋钮' : '左旋钮') + '：' + counts.join(' · '));
  });
  const routing = m.routing && typeof m.routing === 'object' ? m.routing : null;
  if (routing) {
    const parts = [];
    const owners = listText(routing.owners);
    if (owners) parts.push('当前来源 ' + owners);
    for (const [key, label] of ROUTING_FIELDS) {
      const value = routing[key];
      if (int(value)) parts.push(label + ' ' + value);
      else if (Array.isArray(value) && value.length && value.every(v => num(v))) {
        parts.push(label + ' ' + value.map(v => Number.isInteger(v) ? String(v) : v.toFixed(2)).join(' / '));
      }
    }
    if (parts.length) lines.push('来源接管：' + parts.join(' · '));
  }
  if (int(m.telemetry_dropped) && m.telemetry_dropped > 0) lines.push('遥测丢弃：' + m.telemetry_dropped);
  return lines;
}
const bytesText = bytes => bytes === 0 ? '未识别' : bytes % 1048576 === 0 ? bytes / 1048576 + ' MiB' : bytes % 1024 === 0 ? bytes / 1024 + ' KiB' : bytes + ' 字节';
const maskBits = mask => { const bits = []; for (let i = 0; i < 32; i++) if (mask & (2 ** i)) bits.push(i); return bits; };
/** get_status 的可选健康字段；旧固件没有就返回空数组，设备信息区不显示。 */
export function statusDiagnostics(status) {
  if (!status || typeof status !== 'object') return [];
  const rows = [];
  if (int(status.flash_bytes)) rows.push(['Flash 容量', bytesText(status.flash_bytes)]);
  if (typeof status.flash_ok === 'boolean') rows.push(['Flash 状态', status.flash_ok ? '正常' : '异常 · 设置只在 RAM 中，不写入 Flash']);
  if (int(status.app_recoveries)) rows.push(['配置恢复次数', String(status.app_recoveries)]);
  if (int(status.core0_max_us)) rows.push(['核心0最长处理', status.core0_max_us + ' µs']);
  if (int(status.sensor_fault_mask) && status.sensor_fault_mask <= 0xffffffff) rows.push(['传感器故障位', status.sensor_fault_mask === 0 ? '无' : '0x' + status.sensor_fault_mask.toString(16).toUpperCase() + '（位 ' + maskBits(status.sensor_fault_mask).join('、') + '）']);
  return rows;
}
