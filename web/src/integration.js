import { confirmedCommand, confirmationGuard, connectionLost } from './workflows.js';
import { assert } from './config.js';
import { mountIo4Editor } from './io4-editor.js';
import { actionLabel } from './keyboard.js';
import { calibrationView, hallDataText, motionSummaryText, calibrationStateText, motionDiagnostics } from './diagnostics.js';
/** 整合适配只调用已冻结CDC v1，不产生实时运动。圈数来自设备累计值，
 * 页面丢快照也不积分相邻角度；记录表示10Hz诊断而非毫秒级性能验收。
 * 遥测/校准字段全部判空（diagnostics.js），旧固件缺字段时省略而不是抛错。 */
let view=null,last=null,lastDevice=null;
function make(tag,text=''){const e=document.createElement(tag);e.textContent=text;return e;}
const setText=(id,text)=>{const e=document.getElementById(id);if(e&&e.textContent!==text)e.textContent=text;};
function paintDiagnostics(lines){const e=document.getElementById('motion-diagnostics');if(!e)return;const text=lines.join('\n');if(e.textContent!==text)e.textContent=text;e.hidden=!text;}
function paintCalibration(){
  if(!view?.progress)return;const v=calibrationView(last);
  view.progress.textContent=last?.calibration?(v.next?'下一步：'+v.next:v.phase):'';view.progress.hidden=!view.progress.textContent;
  view.problem.textContent=v.problem;view.problem.hidden=!v.problem;
}
function clearTelemetry(){
  last=null;setText('integration-motion-summary','等待当前设备的真实遥测');
  setText('hall-data','连接支持运动遥测的设备后，显示三路 ADC、滑轨位置与信号质量。');
  paintDiagnostics([]);paintCalibration();
}
/** 最近一次 get_motion 快照（约10Hz）；设备面板的旋钮 / 滑轨指示据此显示，没有数据时为 null。 */
export function getMotion(){return last;}
export function mountIntegration(context){
  // 共享校准挂载到滑轨高级组，设备遥测挂载到首页；复用原命令/轮询/能力锁。
  const parent=document.getElementById('integration-calibration-content');
  view=make('div');view.className='calibration-content';parent.append(view);
  const intro=make('p','查看滑轨与旋钮的设备状态，建立所有模板共用的滑轨校准。填写实测端点、确认磁铁已移开后开始；采用结果后需保存到设备。');intro.className='hint';view.append(intro);
  const availability=make('p','连接支持共享校准的设备后可使用以下操作。');availability.id='calibration-availability';availability.className='hint';view.append(availability);
  const fields=make('div');fields.className='form-grid';view.append(fields);
  const actions=make('div');actions.className='toolbar calibration-actions';view.append(actions);
  const inputs={};
  for(const [id,label,type,value]of [['left','实测左端 mm','number',''],['right','实测右端 mm','number',''],['removed','磁铁已移开，可采集空场','checkbox',''],['node','当前实测标签 mm','number','']]){
    const field=make('label',label),input=make('input');input.type=type;input.id='integration-'+id;if(type==='number')input.step='any';input.value=value;if(type==='checkbox')field.className='check-field';field.append(input);fields.append(field);inputs[id]=input;
  }
  const buttons=[];let job=0;
  // key 用于按校准阶段启用对应下一步；按钮文字与处理函数保持原样。
  const opButton=(text,op,extra=()=>({}),key=op)=>{
    const button=make('button',text);button.type='button';button.disabled=true;button.calibrationKey=key;actions.append(button);buttons.push(button);
    button.onclick=()=>context.runAction(async()=>{
      const device=context.getDevice(),client=context.getClient();assert(client?.alive&&device?.ready&&device.hello.capabilities.hall_calibration,'请连接支持校准的整合固件');
      assert(!device.localDirty,'先应用或舍弃网页草稿');
      if(op==='calibration_start'){
        device.checkWritable();assert(inputs.removed.checked,'请移开磁铁后勾选确认');
        assert(inputs.left.value.trim()&&inputs.right.value.trim(),'填写实测端点，不使用估计行程');job=Date.now()%0xffffffff||1;
      }else job=last?.calibration?.job_id||job;
      assert(job,'没有校准任务，请先开始或读回');
      await client.request(op,{expected_revision:client.revision,job_id:job,...extra()},4000);
      await pollIntegration(device);
      if(op==='calibration_finish'||op==='calibration_cancel')await context.refresh();
    },'设备已确认校准命令。等待实际采样阶段，合格结果需显式保存。');
  };
  opButton('开始空场校准','calibration_start',()=>({magnet_removed:inputs.removed.checked,left_mm:Number(inputs.left.value),right_mm:Number(inputs.right.value)}));
  for(let i=0;i<3;++i)opButton('采集 H'+(i+1)+' 参考','calibration_reference',()=>({channel:i}),'calibration_reference:'+i);
  opButton('采集当前毫米标签','calibration_node',()=>{assert(inputs.node.value.trim(),'填写当前实测毫米标签');return {mm:Number(inputs.node.value)};});
  opButton('检查曲线并开始全轨扫描','calibration_begin_sweep');opButton('结束扫描并采用候选','calibration_finish');opButton('取消校准，保留旧记录','calibration_cancel');
  const progress=make('p');progress.id='calibration-progress';progress.className='hint';progress.setAttribute('role','status');progress.hidden=true;view.append(progress);
  const problem=make('p');problem.id='calibration-problem';problem.className='hint';problem.hidden=true;view.append(problem);
  view.progress=progress;view.problem=problem;
  const summary=make('p','等待支持真实遥测/校准的设备');summary.id='integration-motion-summary';summary.className='soft-note';view.append(summary);
  const note=make('p','校准需空场、H1/H2/H3参考、7～17个含端点与交接的实测标签，然后全轨扫描。失败/取消保留旧记录。诊断轮询不证明采样无丢失。');note.className='hint';view.append(note);
  let boot=document.getElementById('integration-bootloader');
  if(!boot){boot=make('button','进入 UF2 下载模式');boot.type='button';boot.id='integration-bootloader';boot.disabled=true;document.querySelector('#update')?.append(boot);}
  const command=op=>context.runAction(async()=>{
    const d=context.getDevice();let changed;
    // 发送前标记 pending，只有收到设备 ACK 后才标记 acked；
    // ACK 前超时不宣称已进入下载模式/已重启，而是提示结果未知。
    try{changed=await confirmedCommand(d,op,context.confirm,{isCurrent:()=>context.getDevice()===d,hasDraft:()=>hasIo4Draft()||hasModeDraft(),calibrationBusy:hasCalibrationJob,beforeSend:()=>context.expectDisconnect?.(op,'pending')});}
    catch(error){
      if(context.expectDisconnect&&error?.code==='DISCONNECTED'&&!d.client?.alive)return;
      context.expectDisconnect?.(null);throw error;
    }
    if(changed){
      context.expectDisconnect?.(op,'acked');
      context.notice(op==='enter_bootloader'?'设备准备进入下载模式；手动复制 UF2 后重新连接核对版本。':'重启请求已确认；请重新连接。IO4 返回普通需按住 BT10 复位或上电。');
    }
  },null);
  boot.onclick=()=>command('enter_bootloader');
  const mode=document.getElementById('io4-mode-switch'),reboot=document.getElementById('restart-device');
  mode.onclick=()=>context.runAction(async()=>{
    const d=context.getDevice(),guard=confirmationGuard(d,()=>context.getDevice()===d);
    assert(!hasIo4Draft()&&!hasCalibrationJob(),'请先处理 IO4 草稿或校准任务');
    const next=view.modeValue==='IO4'?'NORMAL_NKRO':'IO4';
    const bt10=d.draft?.config?.keyboard?.bindings?.[9]?.action??d.profile?.config?.keyboard?.bindings?.[9]?.action;
    const mappingState=d.localDirty?'网页草稿映射':d.selected!==d.meta?.active_profile?'编辑模板映射':'当前映射';
    const bt10Label='本设备的 BT10（'+(bt10?mappingState+'：'+actionLabel(bt10):'映射未读回')+'）';
    if(next==='IO4'&&!await context.confirm({title:'启用 IO4 模式？',confirmLabel:'了解，选择 IO4',warning:'启用后，配置网页将无法连接设备。',description:'应用并保存后，下次上电进入 IO4 模式。需要返回普通模式时，按住'+bt10Label+'，再重新接通电源。',note:'这里只选择启动模式，不会直接切换,应用并保存后重启生效。'}))return;
    guard();assert(!hasIo4Draft()&&!hasCalibrationJob(),'设备状态已变化');
    view.modeValue=next;context.notice('启动模式选择尚未应用；请点击应用并保存。');
  },null);
  reboot.onclick=()=>command('reboot_to_saved_mode');
  view.io4Editor=mountIo4Editor(context);
  view.buttons=buttons;view.boot=boot;view.modeControls={mode,reboot};
}
export function lockIntegration(device,busy=false){
  if(!view)return;
  view.busy=busy;
  if(lastDevice!==device){clearTelemetry();lastDevice=device;view.modeValue=device?.meta?.startup_usb_mode??null;view.modeBase=view.modeValue;}
  if(!device?.client?.alive||!device?.hello?.capabilities.motion_telemetry)clearTelemetry();
  view.io4Editor.sync(device,busy);
  const {mode,reboot}=view.modeControls;
  const writable=device?.client?.alive&&device?.ready&&!busy&&!device.localDirty&&device.revision===device.client.revision&&device.status.config_ready&&!device.status.applying&&device.status.maintenance==='idle';
  // IO4草稿也属于未应用配置；校准/UF2会改变配置或断开设备，应先处理草稿。
  const io4Draft=view.io4Editor.hasDraft();
  const canSave=!!(device?.hello?.capabilities.flash_save&&device?.status?.flash_ok!==false);
  const modeWritable=device?.client?.alive&&device?.ready&&!busy&&device.revision===device.client.revision&&device.status.config_ready&&!device.status.applying&&device.status.maintenance==='idle';
  const modes=modeWritable&&canSave&&!io4Draft&&!hasCalibrationJob()&&device.hello.capabilities.usb_cold_switch;
  if(device?.meta&&!hasModeDraft()){view.modeValue=device.meta.startup_usb_mode;view.modeBase=view.modeValue;}
  mode.disabled=!modes;mode.setAttribute('aria-checked',String(view.modeValue==='IO4'));
  document.getElementById('startup-mode-state').textContent=!device?.meta?'连接后读取启动模式':(!device.client.alive?'上次读回 · ':'')+(hasModeDraft()?'待应用：':'已读回：')+(view.modeValue==='IO4'?'IO4 模式':'普通模式')+(!canSave&&device.client.alive?'（不支持保存）':'');
  reboot.disabled=!writable||io4Draft||hasModeDraft()||!modes||!!device?.client?.last?.dirty;
  const capable=device?.client?.alive&&device?.ready&&device.revision===device.client.revision&&device.hello.capabilities.hall_calibration;
  document.getElementById('calibration-availability').textContent=!device?.client?.alive?'连接支持共享校准的设备后可使用以下操作。':device?.hello?.capabilities.hall_calibration?'设备支持共享校准；完成采集并采用后，点击保存到设备。':device?.client?.port?.simulated?'模拟演示支持参数编辑与本地旋转预览；共享校准需连接支持校准的设备。':'当前固件未提供共享校准功能，请连接支持校准的整合固件。';
  // 校准运行中固件 busy() 会使 status.applying=true 以阻挡普通配置写入；
  // 当前校准任务的后续步骤和取消按阶段、adopting 与维护状态单独放行。
  const idleBase=capable&&device.status.config_ready&&device.status.maintenance==='idle';
  const canStart=idleBase&&!device.status.applying;
  const canStep=idleBase&&(last?.running&&!last?.adopting||!device.status.applying);
  const step=calibrationView(last).enabled; // null：阶段未知或旧固件，保持原有全部可用逻辑
  for(const b of view.buttons){
    const allowed=b.calibrationKey==='calibration_start'?canStart:canStep;
    b.disabled=!allowed||busy||device.localDirty||io4Draft||hasModeDraft()||!!last?.adopting||!!(step&&!step.has(b.calibrationKey));
  }
  for(const input of view.querySelectorAll('input'))input.disabled=!canStep||busy||device.localDirty||io4Draft||hasModeDraft()||!!last?.adopting;
  view.boot.disabled=!writable||io4Draft||hasModeDraft()||!device?.hello?.capabilities.bootloader_command||last?.running||last?.adopting;
}
export async function pollIntegration(device){
  if(!view)return;
  if(!device?.hello?.capabilities.motion_telemetry){clearTelemetry();return;}
  const m=await device.client.request('get_motion');last=m&&typeof m==='object'?m:null;
  setText('hall-data',hallDataText(last));
  setText('integration-motion-summary',motionSummaryText(last));
  paintDiagnostics(motionDiagnostics(last));paintCalibration();
  lockIntegration(device,view.busy);
  if(last?.calibration)setText('calibration-state',calibrationStateText(last));
}

// 共享页面可据此阻止未应用IO4选择时保存/切换模板/冷切换，避免保存旧映射。
export function hasIo4Draft(){return !!view?.io4Editor?.hasDraft();}

export function hasModeDraft(){return !!view&&view.modeValue!==view.modeBase;}
export function getModeDraft(){return hasModeDraft()?view.modeValue:null;}
export function resetModeDraft(device){if(view){view.modeValue=device?.meta?.startup_usb_mode??null;view.modeBase=view.modeValue;}}
export function hasCalibrationJob(){return !!(last?.running||last?.adopting);}
