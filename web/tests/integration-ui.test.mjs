import test from 'node:test';
import assert from 'node:assert/strict';
// This small DOM boundary runs the real adapter and real button callbacks.
// It checks user-selection retention across the asynchronous busy transition;
// browser rendering and Web Serial remain separate validation boundaries.
class Element {
  constructor(tag,doc){this.tagName=tag;this.doc=doc;this.children=[];this.style={};this.attributes={};this.textContent='';this.disabled=false;this.value='';}
  set id(v){this._id=v;this.doc.ids.set(v,this);}get id(){return this._id;}
  append(...items){for(const e of items){e.parent=this;this.children.push(e);}}
  insertBefore(item,reference){const i=this.children.indexOf(reference);assert(i>=0);item.parent=this;this.children.splice(i,0,item);}
  setAttribute(k,v){this.attributes[k]=v;}remove(){this.parent.children=this.parent.children.filter(e=>e!==this);}
  querySelectorAll(tag){return this.children.flatMap(e=>[...(e.tagName===tag?[e]:[]),...e.querySelectorAll(tag)]);}
  querySelector(tag){return this.querySelectorAll(tag)[0]??null;}
}
function documentBoundary(){const d={ids:new Map(),createElement(tag){return new Element(tag,this);},createElementNS(ns,tag){const e=this.createElement(tag);e.namespaceURI=ns;return e;},getElementById(id){return this.ids.get(id);},querySelector(s){return s==='#hall .soft-note'?this.ids.get('hall-note'):this.ids.get(s.slice(1));}};for(const id of ['io4-mode-switch','startup-mode-state','restart-device','io4-editor-mount','hall-note','knobs','input-telemetry','update','experimental-panel','experimental-content','experiment-calibration','hall-data','calibration-state','integration-calibration-content']){const e=d.createElement('div');e.id=id;}d.getElementById('experimental-panel').append(d.getElementById('experimental-content'));d.getElementById('experimental-content').append(d.getElementById('experiment-calibration'));return d;}
async function fixture(extra={}){
  globalThis.document=documentBoundary();const ui=await import('../src/integration.js?test='+Math.random());const calls=[];
  const snapshot={sample_ready:true,adc_started:true,ssi_started:true,raw_adc:[1,2,3],hall:{valid:true,mm:2,output:.5},calibration:{job_id:9,stage:7,collected:2,required:4},knobs:[{raw_turns:1.25,scaled_turns:2.5,valid:true,axis:0,crc_errors:0},{raw_turns:-1,scaled_turns:-2,valid:true,axis:1,crc_errors:0}],core1_max_service_us:20,calibration_generation:2,running:false,adopting:false};
  const client={alive:true,revision:5,last:{dirty:false},async request(op,p){calls.push([op,p]);return snapshot;}};
  const device={client,ready:true,revision:5,selected:4,localDirty:false,status:{config_ready:true,applying:false,maintenance:'idle'},meta:{startup_usb_mode:'NORMAL_NKRO',active_profile:4},profile:{name:'MULTI K',io4_bindings:Array(12).fill(0)},hello:{capabilities:{usb_cold_switch:true,io4:true,flash_save:true,bootloader_command:true,hall_calibration:true,motion_telemetry:true}},checkWritable(){assert.equal(this.revision,client.revision);assert(!this.localDirty);},async mutate(op,p){this.checkWritable();calls.push([op,p]);if(op==='set_io4_bindings')this.profile={...this.profile,io4_bindings:[...p.bindings]};if(op==='set_active_profile')this.meta.active_profile=p.profile_id;if(op==='set_startup_usb_mode')this.meta.startup_usb_mode=p.mode;}};
  ui.mountIntegration({getDevice:()=>device,getClient:()=>client,confirm:async()=>({}),notice:()=>{},readSettings:async()=>{device.profile={...device.profile};ui.lockIntegration(device,true);},refresh:async()=>{ui.resetModeDraft(device);ui.lockIntegration(device,true);},onControlsChange:()=>ui.lockIntegration(device),runAction:async task=>{ui.lockIntegration(device,true);try{await task();}finally{ui.lockIntegration(device,false);}},...extra});ui.lockIntegration(device);
  const button=text=>[...document.ids.values()].flatMap(e=>e.querySelectorAll('button')).find(e=>e.textContent===text);
  return {ui,device,client,calls,button};
}
test('启动模式确认仅形成待保存草稿，busy保留选择；IO4组合动作按应用再保存',async()=>{const f=await fixture();await document.getElementById('io4-mode-switch').onclick();assert.equal(f.ui.getModeDraft(),'IO4');assert.deepEqual(f.calls,[]);f.ui.lockIntegration(f.device,true);assert.equal(f.ui.getModeDraft(),'IO4');f.ui.resetModeDraft(f.device);f.ui.lockIntegration(f.device);const field=document.getElementById('io4-binding-0');field.value='12';field.onchange();await document.getElementById('io4-mapping-apply').onclick();assert.deepEqual(f.calls.map(c=>c[0]),['set_io4_bindings','save_config']);assert.equal(f.calls[0][1].bindings[0],12);});
test('断连/维护/未应用草稿禁用USB操作，旧设备job不带入新会话',async()=>{const f=await fixture();await f.ui.pollIntegration(f.device);f.device.localDirty=true;f.ui.lockIntegration(f.device);assert(document.getElementById('restart-device').disabled);assert(f.button('开始空场校准').disabled);f.device.localDirty=false;f.device.status.applying=true;f.ui.lockIntegration(f.device);assert(document.getElementById('io4-mode-switch').disabled);f.device.status.applying=false;f.client.alive=false;f.ui.lockIntegration(f.device);assert(f.button('进入 UF2 下载模式').disabled);assert(document.getElementById('restart-device').disabled);f.client.alive=true;f.ui.lockIntegration({...f.device});await assert.rejects(f.button('采集 H1 参考').onclick(),/没有校准任务/);});
test('真实圆盘使用设备累计量，不积分回绕角；开始校准须实际端点和空场确认',async()=>{const f=await fixture();await f.ui.pollIntegration(f.device);const motion=f.ui.getMotion();assert.equal(motion.knobs[0].raw_turns,1.25);assert.equal(motion.knobs[0].scaled_turns,2.5);assert.equal(motion.knobs[1].raw_turns,-1);f.calls.length=0;await assert.rejects(f.button('开始空场校准').onclick(),/移开磁铁/);assert.equal(f.calls.length,0);document.getElementById('integration-removed').checked=true;await assert.rejects(f.button('开始空场校准').onclick(),/填写实测端点/);assert.equal(f.calls.length,0);});

test('两设备revision/profile相同也重新加载选择并清除不支持设备的旧遥测',async()=>{const f=await fixture();await f.ui.pollIntegration(f.device);await document.getElementById('io4-mode-switch').onclick();const fields=document.getElementById('io4-editor-mount').querySelectorAll('select');fields[0].value='12';const second={...f.device,meta:{startup_usb_mode:'NORMAL_NKRO'},profile:{io4_bindings:Array(12).fill(2)},hello:{capabilities:{usb_cold_switch:true,hall_calibration:false,motion_telemetry:false}}};f.ui.lockIntegration(second);assert.equal(document.getElementById('io4-mode-switch').attributes['aria-checked'],'false');assert.equal(Number(fields[0].value),2);assert.equal(f.ui.getMotion(),null);assert.match(document.getElementById('integration-motion-summary').textContent,/当前设备/);await f.ui.pollIntegration(second);assert.equal(f.ui.getMotion(),null);});
test('遥测应答不会解除action忙锁，版本冲突禁用校准入口',async()=>{const f=await fixture();f.ui.lockIntegration(f.device,true);await f.ui.pollIntegration(f.device);assert(f.button('开始空场校准').disabled);f.ui.lockIntegration(f.device,false);f.client.revision=6;f.ui.lockIntegration(f.device);assert(f.button('开始空场校准').disabled);});

test('IO4草稿锁住共享保存/校准/切换，组合保存不自动激活其他模板',async()=>{const f=await fixture();f.device.meta.active_profile=1;const s=document.getElementById('io4-binding-10');s.value='11';s.onchange();assert(f.ui.hasIo4Draft());assert(f.button('开始空场校准').disabled);assert(f.button('进入 UF2 下载模式').disabled);assert(document.getElementById('io4-mode-switch').disabled);assert(document.getElementById('restart-device').disabled);await document.getElementById('io4-mapping-apply').onclick();assert.deepEqual(f.calls.map(c=>c[0]),['set_io4_bindings','save_config']);assert.equal(f.calls[0][1].profile_id,4);assert.equal(f.device.meta.active_profile,1);assert(!f.ui.hasIo4Draft());});
test('IO4外部revision冲突保留旧草稿并拒绝写入，明确读回后重新加载',async()=>{const f=await fixture();const s=document.getElementById('io4-binding-1');s.value='9';s.onchange();f.client.revision=6;f.ui.lockIntegration(f.device);assert.equal(Number(s.value),9);assert(document.getElementById('io4-mapping-apply').disabled);assert.match(document.getElementById('io4-mapping-status').textContent,/revision/);await assert.rejects(document.getElementById('io4-mapping-apply').onclick());assert.equal(f.calls.length,0);f.device.revision=6;f.device.profile={...f.device.profile,io4_bindings:Array(12).fill(2)};f.ui.lockIntegration(f.device);assert.equal(Number(s.value),2);assert(!f.ui.hasIo4Draft());});

test('IO4 独立挂载；旋钮/滑轨遥测只经 getMotion 交给首页设备面板',async()=>{await fixture();assert.equal(document.getElementById('io4-mapping-editor').parent.id,'io4-editor-mount');assert.equal(document.getElementById('knob-telemetry'),undefined);});
test('UF2 按实际升级能力启用；维护期间校准不允许写入',async()=>{const f=await fixture();f.device.hello.capabilities.hall_calibration=false;f.ui.lockIntegration(f.device);assert(!f.button('进入 UF2 下载模式').disabled);assert(f.button('开始空场校准').disabled);f.device.hello.capabilities.bootloader_command=false;f.ui.lockIntegration(f.device);assert(f.button('进入 UF2 下载模式').disabled);f.device.hello.capabilities.hall_calibration=true;f.device.status.maintenance='saving';f.ui.lockIntegration(f.device);assert(f.button('开始空场校准').disabled);});

test('确认重启后标记预期断开：ACK 前断开不报错，设备拒绝则取消标记并报错',async()=>{
  const marks=[];const f=await fixture({expectDisconnect:op=>marks.push(op)});
  f.client.request=async op=>{f.calls.push([op]);f.client.alive=false;throw Object.assign(new Error('串口已断开'),{code:'DISCONNECTED'});};
  await document.getElementById('restart-device').onclick();
  assert.deepEqual(marks,['reboot_to_saved_mode']);assert.deepEqual(f.calls.map(c=>c[0]),['reboot_to_saved_mode']);
  const g=await fixture({expectDisconnect:op=>marks.push(op)});marks.length=0;
  g.client.request=async()=>{throw Object.assign(new Error('设备正忙'),{code:'BUSY'});};
  await assert.rejects(document.getElementById('restart-device').onclick(),/设备正忙/);
  assert.deepEqual(marks,['reboot_to_saved_mode',null]);assert(g.client.alive);
});
test('进入 UF2：取消确认不标记预期断开，确认后按 pending→acked 推进；ACK 前超时取消预期并报错',async()=>{
  const marks=[],notes=[];let answer=false;
  const f=await fixture({expectDisconnect:(op,phase)=>marks.push(op?[op,phase]:null),notice:text=>notes.push(text),confirm:async()=>answer});
  await document.getElementById('integration-bootloader').onclick();assert.deepEqual(marks,[]);assert.equal(f.calls.length,0);
  answer={};await document.getElementById('integration-bootloader').onclick();
  assert.deepEqual(marks,[['enter_bootloader','pending'],['enter_bootloader','acked']]);assert.match(notes.at(-1),/下载模式/);
  const t=await fixture({expectDisconnect:(op,phase)=>marks.push(op?[op,phase]:null)});marks.length=0;
  t.client.request=async()=>{t.client.alive=false;throw Object.assign(new Error('结果未知'),{code:'TIMEOUT'});};
  await assert.rejects(document.getElementById('integration-bootloader').onclick(),/结果未知/);
  assert.deepEqual(marks,[['enter_bootloader','pending'],null]);
});
test('校准运行中 status.applying=true 时放行当前阶段步骤与取消，仍锁定开始与普通配置',async()=>{
  const f=await fixture();
  f.client.request=async()=>({sample_ready:true,running:true,adopting:false,calibration:{stage:2,next_reference:0,job_id:7,collected:0,required:128,nodes:0}});
  await f.ui.pollIntegration(f.device);
  f.device.status.applying=true;f.ui.lockIntegration(f.device);
  assert(f.button('开始空场校准').disabled);
  assert(!f.button('采集 H1 参考').disabled);
  assert(f.button('采集 H2 参考').disabled);
  assert(!f.button('取消校准，保留旧记录').disabled);
});
test('flash_save=false 或 flash_ok=false 时禁用启动模式开关与 IO4 映射编辑',async()=>{
  const f=await fixture();
  f.device.hello.capabilities.flash_save=false;f.ui.lockIntegration(f.device);
  assert(document.getElementById('io4-mode-switch').disabled);
  assert(document.getElementById('io4-binding-0').disabled);
  assert(document.getElementById('io4-mapping-apply').disabled);
  f.device.hello.capabilities.flash_save=true;f.device.status.flash_ok=false;f.ui.lockIntegration(f.device);
  assert(document.getElementById('io4-mode-switch').disabled);
  assert(document.getElementById('io4-binding-0').disabled);
});
