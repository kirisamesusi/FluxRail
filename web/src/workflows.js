import { assert } from './config.js';

/** 错误码 + 原因，供气泡/历史显示；不吞掉 code。DOMException 的数字 code 改用 name。 */
export function errorReason(error) {
  const code = typeof error?.code === 'string' && error.code ? error.code : error?.name && error.name !== 'Error' ? error.name : '';
  const message = String(error?.message ?? error ?? '未知错误').replace(/[。.]+$/, '');
  return (code && !message.startsWith(code) ? code + '：' : '') + message;
}
/** 写请求超时或会话已断：结果未知，只能重新连接后核对。 */
export const connectionLost = (device, error) => error?.code === 'TIMEOUT' || error?.code === 'DISCONNECTED' || device?.client?.alive === false;
export const RECONNECT_HINT = '请重新连接后核对结果。';
const withHint = (text, lost) => lost && !text.includes(RECONNECT_HINT) ? text.replace(/[。.]?$/, '。') + RECONNECT_HINT : text;
function wrap(message, error, device) {
  const wrapped = new Error(withHint(message + (error?.message ?? ''), connectionLost(device, error)), { cause: error });
  if (typeof error?.code === 'string') wrapped.code = error.code;
  return wrapped;
}

export const isBusyError = error => error?.code === 'BUSY';
/** 只读请求遇到设备正忙时短间隔重试；其他错误、会话已断或次数用尽立即抛出。
 * 只能包裹只读操作（hello / refresh）——写请求结果未知时绝不重试。 */
export async function readWithBusyRetry(read, { retries = 3, delay = 250, alive = () => true, wait = ms => new Promise(resolve => setTimeout(resolve, ms)) } = {}) {
  for (let attempt = 0; ; attempt++) {
    try { return await read(); }
    catch (error) {
      if (!isBusyError(error) || attempt >= retries || !alive()) throw error;
      await wait(delay);
      if (!alive()) throw error;
    }
  }
}

/** Compose the existing ACK + readback operations; never retry an uncertain write. */
export async function applyAndSave(device, { startupMode = null, validateDraft = () => {}, isCurrent = () => true, hasIo4Draft = () => false } = {}) {
  device.checkWritable();
  assert(isCurrent() && !hasIo4Draft(), '请先处理 IO4 草稿');
  assert(device.hello.capabilities.flash_save, '此固件不支持保存');
  validateDraft();
  let applied = false;
  try {
    if (device.localDirty) { await device.apply(); applied = true; }
    assert(isCurrent() && !hasIo4Draft(), '设备或草稿已变化，请重新读回');
    if (startupMode && startupMode !== device.meta?.startup_usb_mode) {
      assert(device.hello.capabilities.usb_cold_switch, '此固件不支持启动模式');
      await device.mutate('set_startup_usb_mode', { mode: startupMode }); applied = true;
    }
  } catch (error) {
    throw wrap((applied ? '部分设置已应用，但未保存。' : '应用未完成，未开始保存。') + '请重新读取设置核对结果。', error, device);
  }
  assert(isCurrent() && !hasIo4Draft(), '设备或草稿已变化，请重新读回');
  try { await device.mutate('save_config'); }
  catch (error) { throw wrap('设置已应用，但保存未确认；结果可能未知，请重新读取设置核对，勿直接重试。', error, device); }
}

export function confirmationGuard(device, isCurrent = () => true) {
  const revision = device.revision, selected = device.selected, client = device.client;
  return () => {
    assert(isCurrent() && device.client === client && revision === device.revision && selected === device.selected, '确认期间设备或模板已变化，请重新读回');
    device.checkWritable();
  };
}

/** beforeSend 在最终复核通过、真正发送前调用（例如标记“预期断开”）；取消或复核失败不会调用。 */
export async function confirmedCommand(device, op, confirm, { isCurrent = () => true, hasDraft = () => false, calibrationBusy = () => false, beforeSend = () => {} } = {}) {
  const check = () => {
    device.checkWritable();
    assert(!device.localDirty && !hasDraft(), '先应用并保存或重新读取网页草稿');
    assert(!calibrationBusy(), '校准进行中，请先结束或取消');
    assert(op !== 'reboot_to_saved_mode' || !device.client.last?.dirty, '设备设置尚未保存，请先应用并保存');
    assert(device.hello.capabilities[op === 'enter_bootloader' ? 'bootloader_command' : 'usb_cold_switch'], '此固件不支持此操作');
  };
  check(); const guard = confirmationGuard(device, isCurrent);
  const boot = op === 'enter_bootloader';
  if (!await confirm({ title: boot ? '进入 UF2 下载模式' : '重启设备', confirmLabel: boot ? '确认进入下载模式' : '确认重启', description: boot
    ? '请先保存需要保留的设置。确认后连接将断开，进入下载模式不代表更新完成。'
    : '重启后，未保存的修改会丢失，设备将使用已保存的设置。确定要重启吗？',
    ...(!boot ? { note: '点击“确认重启”后，设备将重启并断开网页连接。' } : {}),
    ...(boot ? { steps: ['等待电脑出现 RPI-RP2 磁盘。', '手动复制匹配此设备的 FluxRail UF2 到磁盘，Web Serial 不传送固件。', '完成后重新连接，核对固件版本并检查功能。'], fallback: '按住键盘上的 BOOT 接入 USB 后松开。' } : {}) })) return false;
  guard(); check(); beforeSend(op);
  try {
    await device.client.request(op, { expected_revision: device.revision, ...(boot ? {} : { target: device.meta.startup_usb_mode }) }, 4000);
  } catch (error) {
    device.ready = false;
    // 设备拒绝（会话仍在）保留原错误；超时/断开结果未知，追加重新连接核对提示并保留错误码。
    throw connectionLost(device, error) ? wrap('', error, device) : error;
  }
  return true;
}
