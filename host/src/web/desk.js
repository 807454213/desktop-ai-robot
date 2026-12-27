'use strict';
(()=>{
const headings={
 lab:['调试台','调整虚拟姿态，核对真机回传与首板记录。'],
 activity:['任务与提醒','在本机接收任务状态，安排一段专注时间。'],
 automation:['自动化','按场景保存，只有启用的规则才会运行。'],
 assist:['看屏问答','先选择窗口，检查画面，再决定是否发送。']
};
const moods=['休眠','平静','好奇','开心','倾听'];
const triggers=['任务开始','任务完成','任务失败','等待确认','新文件','打印完成','应用消息','主人回来','暂时离开','久坐提醒','高负载持续 5 分钟','日程前 5 分钟','专注结束','免打扰开始'];
const ids=['start','done','failed','waiting','file','print','message'];
const switches={restore:'重启后恢复进程提醒，只保存进程号和创建时间',present:'系统演示时进入会议模式，全屏游戏时静音',discover:'从配对 USB 设备自动记住 Wi-Fi 地址',bridge:'接收本机任务事件',presence:'根据主人识别提醒离开与返回',cpu:'电脑 CPU 持续超过 90% 时提醒',calendar:'日程前 5 分钟提醒',voice:'允许固定语音指令控制电脑',multi:'允许语音追问带上最近三轮文字',memory:'允许从网页发送单次图文提问'};
let tab='home',view,config,rule=0,dirty=false,dirtyNotes=false,frame=-1,still='',serial=0,loading=false,audio;
const tabs=[...document.querySelectorAll('[data-tab]')];
const fill=(id,list)=>list.forEach((t,i)=>$(id).add(new Option(t,String(i))));
fill('trigger',triggers);fill('expression',moods);fill('sampleType',triggers.slice(0,ids.length));
const checks=['裸板与焊接','U7 限流','电源轨与隔离','假负载与温升','屏幕与相机','拾音与播报','机械与限位','整机日用'];
function node(tag,text){let e=document.createElement(tag);if(text!=null)e.textContent=text;return e;}
const set=(id,text)=>{if($(id).textContent!==text)$(id).textContent=text;};
const btn=(id,fn)=>$(id).addEventListener('click',fn);
const displayTime=n=>[Math.floor(n/60),Math.floor(n%60)].map(v=>String(v).padStart(2,'0')).join(':');
const date=()=>new Date().toISOString().slice(0,10);
function file(name,obj){
 const a=node('a');a.href=URL.createObjectURL(new Blob([JSON.stringify(obj,null,2)],{type:'application/json'}));
 a.download='RobotHost-'+name+'-'+date()+'.json';a.click();setTimeout(()=>URL.revokeObjectURL(a.href),1500);
}
const rows=checks.map((name,i)=>{
 let row=node('div'),s=node('select'),n=node('input');
 s.setAttribute('aria-label',name+'结果');n.setAttribute('aria-label',name+'实测');n.placeholder='实测值';n.maxLength=80;
 for(const [k,label] of ['待测','通过','未通过'].entries())s.add(new Option(label,k));
 row.append(node('span',name),s,n);$('steps').append(row);return {s,n};
});
const notes=()=>rows.map(({s,n})=>({state:+s.value,note:n.value}));
const count=()=>set('stepCount',rows.filter(x=>x.s.value==='1').length+' / 8 通过');
$('steps').oninput=()=>{dirtyNotes=true;count()};
for(const [id,text] of Object.entries(switches)){
 const l=node('label',text),input=node('input');input.id=id;input.type='checkbox';l.append(input);$('switches').append(l);
}
function recallRule(){
 const x=config.rules[rule];$('expression').value=x.face;$('effect').selectedIndex=x.effect;$('custom').value=x.text;
}
function pick(){
 const r=config.rules[rule];r.text=$('custom').value.trim();r.effect=$('effect').selectedIndex;r.face=+$('expression').value;
}
$('trigger').onchange=()=>{pick();rule=+$('trigger').value;recallRule();};
function loadConfig(c){
 config=structuredClone(c);$('style').selectedIndex=c.style;
 for(const k of ['rest','quiet','app','network'])$(k).value=c[k];
 for(const k of Object.keys(switches))$(k).checked=c[k];
 recallRule();dirty=false;set('saved','当前场景');
}
function options(){
 pick();config.style=$('style').selectedIndex;
 for(const k of ['rest','quiet'])config[k]=+$(k).value;
 for(const k of ['app','network'])config[k]=$(k).value.trim();
 for(const k of Object.keys(switches))config[k]=$(k).checked;
 return config;
}
$('automation').oninput=e=>{if(!['trigger','configFile'].includes(e.target.id)){dirty=true;set('saved','未保存');}};
function mediaOff(){
 still='';$('still').removeAttribute('src');$('still').hidden=true;$('stillNote').hidden=false;
 $('question').value='';set('answer','等待提问。');$('photo').removeAttribute('src');$('photo').hidden=true;
 frame=-1;if(audio){audio.close().catch(()=>{});audio=null;}
}
function erase(){
 resetLists();
 serial++;mediaOff();config=undefined;view=undefined;dirty=dirtyNotes=false;
 $('workPages').hidden=true;$('events').replaceChildren();
 for(const {s,n} of rows){s.value=0;n.value=''}
 for(const id of ['app','network','custom'])$(id).value='';
}
let taskKey='',eventKey='',focusUntil=0,clockId;
function draw(s){
 const changed=view && (s.mode!==view.mode||!!s.blocked!==!!view.blocked);
 if(changed)erase();
 if(view && s.epoch!==view.epoch)mediaOff();
 view=s;
 $('workPause').hidden=!s.blocked;$('workPages').hidden=!!s.blocked;
 set('workMode',['家庭模式','办公静音','会议模式'][s.mode]);
 if(s.blocked)return;
 if(!s.config&&!config){$('workPages').hidden=true;return;}
 if(s.config&&!dirty)loadConfig(s.config);
 if(s.checks&&!dirtyNotes){rows.forEach(({s:sel,n},i)=>{sel.value=s.checks[i]?.state||0;n.value=s.checks[i]?.note||'';});count();}
 const on=s.online;
 set('procCPU',s.cpu.toFixed(2)+'%');set('procRAM',s.ram.toFixed(1)+' MiB');
 set('boardLink',on?(s.low?'低电压':current.link):'设备离线');
 set('fw',s.upgrade>=0?'写入 '+s.upgrade+'%':s.firmware?s.firmware+(s.found?' · 已入网':''):on?'等待设备报告':'—');
 $('panelTest').disabled=!s.service||!on||s.low||!s.firmware;
 set('voltage',on&&s.run?(s.run/1000).toFixed(3)+' V':'—');set('angles',on?(s.pan/100).toFixed(1)+'° / '+(s.tilt/100).toFixed(1)+'°':'—');
 set('age',on?s.age+' 秒前':'—');set('elapsed',Math.floor(s.uptime/3600)+' 时 '+Math.floor(s.uptime%3600/60)+' 分');
 set('level',s.level?'等级 '+s.level:'正常');set('speaker',on?s.playing?'播放中':s.sound?'可用':'未就绪':'—');
 if(s.jpeg){$('photo').src='data:image/jpeg;base64,'+s.jpeg;frame=s.frame;}
 $('photo').hidden=!s.preview||!$('photo').getAttribute('src');$('feedNote').hidden=!$('photo').hidden;
 if(!s.preview){$('photo').removeAttribute('src');frame=-1;}
 set('feedNote',s.preview?'等待机身画面，首板固件默认关闭相机':on?'手动预览，不改变相机保护设置':'连接设备后，可短时查看机身画面');
 $('peak').value=s.peak;set('peakVal',s.mic?Math.round(s.peak*100/32768)+'%':s.audio?(s.audio/16000).toFixed(1)+' 秒':'—');
 set('mic',s.mic?'长按机身键录音':'测试麦克风');set('preview',s.preview?'预览中':'预览 30 秒');
 $('preview').disabled=!on||s.low||s.preview;$('mic').disabled=!on||s.low||s.mic;
 $('trySpeaker').disabled=!on||s.low||!s.sound||!current.tts||s.mode!==0;
 $('listen').disabled=!s.audio;$('stopMedia').disabled=!(s.mic||s.preview||s.audio);
 set('watchProcess',s.watch?'取消全部进程提醒':'等待进程结束');
 $('addWatch').hidden=!s.watch;$('addWatch').disabled=(s.tasks||[]).filter(t=>t.pid).length>=8;
 const health=s.health||{};
 set('health','本场景 · 断连 '+(health.disconnects||0)+' 次 · 低电量 '+(health.voltageDrops||0)+' 次 · RUN '+(health.min_mV?health.min_mV+'–'+health.max_mV+' mV':'暂无采样'));
 set('summary',s.missed?'已静默 '+s.missed+' 条提醒':'文件稳定后提醒一次，跳过临时下载。');
 const key=JSON.stringify(s.tasks||[]);
 if(key!==taskKey){
  taskKey=key;
  $('taskList').replaceChildren(...(s.tasks||[]).map(item=>{
   const row=node('div'),cancel=node('button','取消');
   row.className='line';cancel.className='lite';
   cancel.onclick=()=>item.id?api('cancelTask',{id:item.id}):api('watch',{pid:item.pid,cancel:true});
   row.append(node('span',item.id?item.id+' · '+(item.pct<0?'等待确认':item.pct+'%')+' · '+item.minutes+' 分钟':(item.label?item.label+' · ':'')+'PID '+item.pid),cancel);return row;
  }));
 }
 set('watchFolder',s.directory?'取消文件提醒':'选择文件夹');
 set('bridgeState',config?.bridge?'已开启':'未开启');
 const events=JSON.stringify(s.events.map(v=>[v.text,Math.floor(v.ago/60)]));
 if(eventKey!==events){eventKey=events;
 $('events').replaceChildren(...s.events.map(v=>{const d=node('div');d.append(node('span',v.text),node('small',v.ago<60?'刚刚':Math.floor(v.ago/60)+' 分钟前'));return d;}));
 }
 focusUntil=s.focus?Date.now()+1000*s.focus:0;
 armClock();
 set('clockFocus',displayTime(s.focus||+$('duration').value*60));set('startFocus',s.focus?'结束专注':'开始专注');$('duration').disabled=!!s.focus;
 set('answer',s.ask?'等待模型回复…':s.answer||'等待提问。');
 const allow=config?.memory&&s.cloud;
 $('sendQuestion').disabled=!allow||s.ask;$('share').disabled=!allow||s.ask||!navigator.mediaDevices?.getDisplayMedia;
 set('askHint',!s.cloud?'当前场景未授权云端问答。':!config?.memory?'请在自动化里开启网页提问。':'仅发送预览中的图片与输入文字。可能产生云端费用。');
}
let chain=Promise.resolve();
function api(op='read',data={},message=''){
 const ticket=serial,epoch=view?.epoch,rev=view?.rev;
 const job=async()=>{
  if(!live||ticket!==serial||!token)return;
  loading=true;
  try{
   const body={op,epoch,rev,known:config&&!view?.blocked?view?.rev:0,photo:tab==='lab',last:frame,...data};
   const r=await fetch('/api/desk',{method:'POST',headers:{'X-Robot-Session':token,'Content-Type':'application/json'},body:JSON.stringify(body),cache:'no-store',credentials:'omit',redirect:'error',signal:AbortSignal.timeout(4000)});
   if(ticket!==serial)return;
   if(!r.ok){if(op==='read'){erase();request();}else notify(r.status===409?'设置已变化或正在编辑，请刷新后重试':r.status===412?'当前场景或设备不支持此操作':'请检查填写的内容');return;}
   const next=await r.json();if(ticket!==serial)return;
   if(op==='settings')dirty=false;if(op==='check')dirtyNotes=false;
   draw(next);if(current&&current.mode!==next.mode)request();if(message)notify(message);return next;
  }catch{if(op==='read'){erase();request()}else notify('未收到上位机确认');}
  finally{loading=false;}
 };
 chain=chain.then(job,job);return chain;
}
function go(id){
 if(tab===id)return;
 if(view&&(tab==='assist'||(tab==='lab'&&(view.preview||view.mic||view.audio)))){mediaOff();api('stop');}
 $('toast').hidden=true;tab=id;
 for(const b of tabs){if(b.dataset.tab===id)b.setAttribute('aria-current','page');else b.removeAttribute('aria-current');}
 $('overview').hidden=id!=='home';$('work').hidden=id==='home';
 for(const e of document.querySelectorAll('.page'))e.hidden=e.id!==id;
 if(id==='home'){armClock();request();}
 if(id!=='home'){set('pageName',headings[id][0]);set('pageDesc',headings[id][1]);timer();}
 window.scrollTo(0,0);
}
tabs.forEach(b=>b.onclick=()=>go(b.dataset.tab));
let pollId;
function timer(){
 armClock();clearTimeout(pollId);
 if(document.hidden||tab==='home')return;
 if(live&&!loading)api();
 pollId=setTimeout(timer,view?.mic?280:view?.preview?700:tab==='lab'||view?.ask?2500:5000);
}
function countdown(){
 if(tab==='activity'&&!document.hidden&&focusUntil&&view&&!view.blocked){
  set('clockFocus',displayTime(Math.max(0,Math.ceil((focusUntil-Date.now())/1000))));
 }
}
function armClock(){
 clearInterval(clockId);
 if(!document.hidden&&tab==='activity'&&focusUntil&&view&&!view.blocked)clockId=setInterval(countdown,1000);
}
function resetLists(){
 taskKey=eventKey='';focusUntil=0;armClock();
 $('taskList').replaceChildren();$('watchLabel').value='';
}
document.addEventListener('visibilitychange',()=>{timer();if(document.hidden && view && (view.preview||view.mic||view.audio)){mediaOff();api('stop');}});
window.addEventListener('robot-state',()=>{
 if((!live&&view)||(view&&current?.mode!==view.mode)||current?.link==='隐私保护已开启'&&!view?.blocked){
  erase();if(live&&tab!=='home')api();
 }
 for(const b of tabs)b.disabled=!live&&b.dataset.tab!=='home';
});
timer();
const mood=i=>{
 $('display').dataset.mood=i;$('pattern').value='';$('display').dataset.pattern='';
 [...$('moods').children].forEach((b,k)=>b.setAttribute('aria-pressed',String(k===i)));
};
moods.forEach((m,i)=>{const b=node('button',m);b.onclick=()=>mood(i);$('moods').append(b);});mood(3);
function pulse(){
 const axes=[['pan','yaw'],['tilt','pitch']].map(([k,source])=>{
  const center=+$(k+'Center').value,sign=+$(k+'Sign').value,angle=+$(source).value;
  if(!Number.isInteger(center)||center<1400||center>1600)return null;
  return {axis:k,center,sign,angle,us:Math.min(2000,Math.max(1000,center+Math.trunc(sign*angle*100/15)))};
 });
 const valid=axes.every(Boolean);$('saveCal').disabled=!valid;
 set('pulse',valid?axes[0].us+' μs / '+axes[1].us+' μs':'中位需要 1400–1600 的整数');
 return valid?axes:null;
}
$('calibration').oninput=pulse;
btn('saveCal',()=>{const axes=pulse();if(axes)file('校准草稿',{axes,live:false})});
const pose=()=>{
 const y=+$('yaw').value,p=+$('pitch').value;
 $('bot').style.transform='rotateY('+y+'deg) rotateX('+(-p)+'deg)';
 set('yawVal',y+'°');set('pitchVal',p+'°');pulse();
};
$('yaw').oninput=$('pitch').oninput=pose;pose();
btn('center',()=>{$('yaw').value=$('pitch').value=0;pose();mood(3);});
$('pattern').onchange=()=>{$('display').dataset.pattern=$('pattern').value;};
btn('panelTest',()=>api('panel',{pattern:$('pattern').selectedIndex||7},$('pattern').selectedIndex?'已请求真机显示 5 秒，请目视核对':'已请求结束真机测试'));
btn('connectLab',()=>request('connect'));btn('trySpeaker',()=>request('test'));
btn('preview',()=>api('preview'));btn('mic',()=>api('mic',{},'30 秒内长按机身键，录制最多 5 秒本地样本'));
btn('stopMedia',()=>{mediaOff();api('stop');});
btn('listen',async()=>{
 if(audio)await audio.close();
 const ctx=audio=new AudioContext(),r=await api('read',{listen:true});
 if(!r?.pcm||ctx!==audio){if(ctx.state!=='closed')await ctx.close();return;}
 const raw=atob(r.pcm),buf=ctx.createBuffer(1,raw.length/2,16000),out=buf.getChannelData(0);
 for(let i=0;i<out.length;i++)out[i]=((raw.charCodeAt(2*i)|(raw.charCodeAt(2*i+1)<<8))<<16>>16)/32768;
 const src=ctx.createBufferSource();src.buffer=buf;src.connect(ctx.destination);
 src.onended=()=>{if(audio===ctx){audio=null;ctx.close();}};src.start();
});
btn('exportLog',async()=>{
 const s=await api('read',{logs:true});if(!s||s.blocked)return;
 const {mode,online,run,pan,tilt,age,cpu,ram,level,uptime,sound,low,logs}=s;
 file('诊断',{version:'1.5.0',health:s.health,mode,online,run_mV:online?run:null,pan_centideg:pan,tilt_centideg:tilt,age,cpu,ram,level,uptime,sound,low,logs});
});
btn('saveSteps',()=>api('check',{checks:notes()},'已保存本场景的实测记录'));
btn('exportSteps',()=>file('首板检查',notes().map((x,i)=>({项目:checks[i],结果:['待测','通过','未通过'][x.state],记录:x.note}))));
function save(){api('settings',{config:structuredClone(options())},'偏好和规则已保存');}
btn('saveConfig',save);btn('saveRule',save);
btn('testRule',()=>{if(dirty)return notify('请先保存规则');api('test',{id:rule},'已按当前规则处理');});
btn('backup',()=>file('偏好',{version:1,config:options()}));
btn('importPreview',()=>$('configFile').click());
$('configFile').onchange=async()=>{
 const importStamp=serial;const f=$('configFile').files[0];$('configFile').value='';
 if(!f)return;
 try{
  if(f.size>16000)throw Error();
  const x=JSON.parse(await f.text()),c=x.config;
  if(serial!==importStamp||tab!=='automation')return;
  if(x.version!==1||!Array.isArray(c.rules)||c.rules.length!==triggers.length||
   !c.rules.every(r=>typeof r?.text==='string'&&r.face>=0&&r.face<5&&r.effect>=0&&r.effect<=3))throw Error();
  loadConfig(c);dirty=true;set('saved','导入待确认');notify('请核对授权开关。保存后才会应用。');
 }catch{notify('配置文件格式不匹配');}
};
$('duration').onchange=()=>set('clockFocus',displayTime(+$('duration').value*60));
async function addWatch(){
 const pid=+$('pid').value;
 if(!Number.isInteger(pid)||pid<=0||pid>4294967295)return notify('请填写有效的进程 ID');
 if(await api('watch',{pid,label:$('watchLabel').value.trim()})){$('pid').value='';$('watchLabel').value='';}
}
btn('watchProcess',()=>view.watch?api('watch',{pid:0}):addWatch());
btn('addWatch',addWatch);
btn('watchFolder',()=>api('folder'));
btn('startFocus',()=>api('focus',{minutes:view.focus?0:+$('duration').value}));
btn('clearLog',()=>api('clear'));btn('openRules',()=>go('automation'));
$('sampleType').onchange=()=>set('example','.\\RobotHost.exe --event '+ids[+$('sampleType').value]);$('sampleType').onchange();
btn('copyExample',async()=>{try{await navigator.clipboard.writeText($('example').textContent);notify('命令已复制');}catch{notify('请选中并复制命令');}});
const resetShot=()=>{still='';$('still').hidden=true;$('still').removeAttribute('src');$('stillNote').hidden=false;};
btn('removeStill',resetShot);
btn('forget',()=>{mediaOff();api('stop');});
btn('share',async()=>{
 const stamp=serial,scope=view?.epoch;
 let stream,video=node('video');resetShot();
 try{
  stream=await navigator.mediaDevices.getDisplayMedia({video:{displaySurface:'window'},audio:false,monitorTypeSurfaces:'exclude',selfBrowserSurface:'exclude'});
  const surface=stream.getVideoTracks()[0]?.getSettings().displaySurface;
  if(surface!=='window'&&surface!=='browser')throw Error();
  video.srcObject=stream;video.muted=true;
  let timeout;
  try{await Promise.race([video.play(),new Promise((_,reject)=>{timeout=setTimeout(reject,3500);})]);}
  finally{clearTimeout(timeout);}
  if(tab!=='assist'||serial!==stamp||view?.epoch!==scope||!live||!video.videoWidth)return;
  let canvas=node('canvas'),ratio=Math.min(1,1280/video.videoWidth,960/video.videoHeight);
  canvas.width=Math.round(video.videoWidth*ratio);canvas.height=Math.round(video.videoHeight*ratio);
  canvas.getContext('2d').drawImage(video,0,0,canvas.width,canvas.height);
  const url=canvas.toDataURL('image/jpeg',.72);canvas.width=0;
  if(url.length>420000){notify('图片较大，请选取更小的窗口');return;}
  still=url.split(',')[1];$('still').src=url;$('still').hidden=false;$('stillNote').hidden=true;
 }catch{notify('未取得画面，请选择单个窗口或标签页。');}
 finally{stream?.getTracks().forEach(t=>t.stop());video.srcObject=null;}
});
btn('sendQuestion',async()=>{
 const prompt=$('question').value.trim().replace(/[\r\n\t]+/g,' ');
 if(!prompt)return notify('请先填写问题');
 if(!confirm(still?'将预览图片和问题发送到当前问答服务，可能产生费用。确认发送？':'将问题文字发送到当前问答服务，可能产生费用。确认发送？'))return;
 if(await api('ask',{prompt,jpeg:still})){resetShot();$('question').value='';}
});
})();
