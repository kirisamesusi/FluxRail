import { errorReason } from './workflows.js';
/** 看板娘气泡与连接状态文字的纯函数（不碰 DOM、不发请求），app.js 负责收集状态并渲染。
 * 动作只用固定 id：reconnect（用上次授权的串口 / 模拟会话重连）、read（重新读取设置，
 * 有网页草稿时由 readSettings 先确认）、io4（跳到实验页 IO4 区的「应用并保存 IO4 设置」）。
 */
export const ACTIONS = {
  reconnect: { id: 'reconnect', label: '重新连接' },
  read: { id: 'read', label: '重新读取设置' },
  revert: { id: 'read', label: '还原修改' },
  io4: { id: 'io4', label: '前往 IO4 设置' },
};
/** 预期断开的有效期：确认重启 / 进入 UF2 后这段时间内断开按普通提示处理，之后的断开仍报错。 */
export const EXPECTED_DROP_MS = 15000;
export const expectedDropActive = (drop, now = Date.now()) => !!drop && now < drop.until;
const DROP_TEXT = {
  enter_bootloader: { state: '已进入 UF2 下载模式', title: '设备已进入 UF2 下载模式', body: '把匹配的 FluxRail UF2 复制到 RPI-RP2 磁盘，完成后点“重新连接”核对固件版本。' },
  reboot_to_saved_mode: { state: '设备重启中', title: '设备正在重启', body: '稍等几秒点“重新连接”，读回设备设置。启动模式为 IO4 时网页无法连接，按住 BT10 复位或上电可返回普通模式。' },
};
const UNCERTAIN_DROP_TEXT = {
  enter_bootloader: { state: '结果未知 / 连接已断', title: 'UF2 下载命令未收到确认', body: '结果未知，请检查电脑是否出现 RPI-RP2 磁盘，或稍候点“重新连接”核对设备状态。' },
  reboot_to_saved_mode: { state: '结果未知 / 连接已断', title: '重启命令未收到确认', body: '结果未知，请检查设备状态后点“重新连接”读回设置。' },
};
const dropText = op => DROP_TEXT[op] ?? DROP_TEXT.reboot_to_saved_mode;
const uncertainDropText = op => UNCERTAIN_DROP_TEXT[op] ?? UNCERTAIN_DROP_TEXT.reboot_to_saved_mode;

/** 断开后的常驻气泡。drop：null（用户主动断开）/ { expected: op } / { uncertain: op } / { error }。 */
export function disconnectedBubble(drop, canReconnect) {
  const action = canReconnect ? ACTIONS.reconnect : undefined;
  if (drop?.expected) { const t = dropText(drop.expected); return { kind: 'info', title: t.title, body: t.body, action }; }
  if (drop?.uncertain) { const t = uncertainDropText(drop.uncertain); return { kind: 'warn', title: t.title, body: t.body, action }; }
  if (drop?.error) return { kind: 'err', title: '连接已断开', body: errorReason(drop.error) + '。网页草稿仍保留，重新连接后会读回设备当前设置。', action };
  return { kind: 'info', title: '已断开连接', body: '重新连接后会读回设备当前设置。', action };
}

/** 常驻气泡。s：{ connecting, hasDevice, alive, ready, revisionMatch, changes, modeDraft, io4Draft, deviceUnsaved, drop, canReconnect } */
export function baseBubble(s) {
  if (s.connecting) return { kind: 'info', title: '正在连接…', body: '请在浏览器弹窗里选择 FluxRail。' };
  if (!s.hasDevice) return { kind: 'info', title: '尚未连接设备', body: '连接后可读取和修改设置。' };
  if (!s.alive) return disconnectedBubble(s.drop, s.canReconnect);
  if (!s.ready || !s.revisionMatch) return { kind: 'err', title: '需要重新读取设置', body: '读回未完成或设备版本已变化，请重新读取后再编辑。', action: ACTIONS.read };
  const n = (s.changes || 0) + (s.modeDraft ? 1 : 0) + (s.io4Draft ? 1 : 0);
  // IO4 草稿会锁住普通“应用并保存”，必须先在 IO4 区单独应用并保存，气泡直接带过去。
  if (s.io4Draft) return { kind: 'warn', title: '有 ' + n + ' 处修改还没应用', body: 'IO4 映射要先点“应用并保存 IO4 设置”单独写入' + (n > 1 ? '，其他修改随后再点右上角“应用并保存”。' : '。'), action: ACTIONS.io4 };
  if (n) return { kind: 'warn', title: '有 ' + n + ' 处修改还没应用', body: '点右上角“应用并保存”写入设备，或点“还原修改”放弃。', action: ACTIONS.revert };
  if (s.deviceUnsaved) return { kind: 'warn', title: '设置已应用，还没保存', body: '断电或重启后会丢失。点“应用并保存”写入设备。' };
  return { kind: 'ok', title: '设置和设备一致', body: '修改后点“应用并保存”写入设备' };
}

/** 出错气泡附带的恢复动作：会话已断给“重新连接”，会话仍在但读回未完成给“重新读取设置”。 */
export function recoveryAction(s) {
  if (!s.hasDevice) return undefined;
  if (!s.alive) return s.canReconnect ? ACTIONS.reconnect : undefined;
  if (!s.ready || !s.revisionMatch) return ACTIONS.read;
  return undefined;
}

/** 顶栏 #connection-state 文字。断开时直接给最终文字，不经过“未连接”中间态。 */
export function connectionStateText(s) {
  if (s.connecting) return '连接中';
  if (s.alive) return s.simulated ? '模拟会话' : s.ready ? '已连接并完成读回' : '读回未完成';
  if (s.drop?.expected) return dropText(s.drop.expected).state;
  if (s.drop?.uncertain) return uncertainDropText(s.drop.uncertain).state;
  if (s.drop?.error) return '连接中断 / 结果待读回';
  return s.hadHello ? '已断开' : '未连接';
}

/** 遥测轮询连续失败 limit 次才报错；成功一次清零。返回 { failures, report, recovered }。 */
export function pollOutcome(failures, ok, limit = 3) {
  if (ok) return { failures: 0, report: false, recovered: failures >= limit };
  const next = failures + 1;
  return { failures: next, report: next === limit, recovered: false };
}

/** 重连时挑选串口：优先上次授权的端口对象；设备重新枚举后按 USB VID/PID 在已授权列表里找。 */
export function pickPort(last, granted = []) {
  if (!last) return null;
  if (granted.includes(last)) return last;
  const info = typeof last.getInfo === 'function' ? last.getInfo() : {};
  if (info?.usbVendorId === undefined) return granted.length ? null : last;
  const same = granted.filter(p => { const i = p.getInfo?.() ?? {}; return i.usbVendorId === info.usbVendorId && i.usbProductId === info.usbProductId; });
  return same.length === 1 ? same[0] : null;
}

/** 自动重连核对设备序号：避免同 VID/PID 另一台设备被静默接管。 */
export function serialMatches(expected, actual) {
  if (!expected) return true;
  return typeof actual === 'string' && actual.length > 0 && actual === expected;
}
