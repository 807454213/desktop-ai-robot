'use strict';
const $=id=>document.getElementById(id);
const action=(text,fn)=>{const b=document.createElement('button');b.textContent=text;b.onclick=fn;return b};
const put=(id,text)=>$(id).textContent=text;
const db=window.boards;
const all=db.flatMap((b,i)=>b.items.map(a=>({...a,b:i,key:b.id+'-'+a.id})));
const fitted=all.filter(a=>a.fit),first=['R8','R11','R10','U7','J8'];
const checks=[
 ['裸板与来料','核对 R2 板号、极性和焊接面。U6 与 U3 阻焊桥、U1 六孔、SW1 中位断开与三档保持均需检查。'],
 ['先测 U7，U1 留空','先断开电池、舵机、屏及相机。核对 R8、R11、R10。断电测 U7.2 对地开路约 66.5 kΩ，装帽约 19.2 kΩ。高档仅限独立受保护 5 V、至少 2 A 电源。全断电换帽，测完恢复 J8 开路。'],
 ['装 U1 后核电源','确认 J8 开路。核 SYS、RUN、3V3、3V3_H、3V3_SENS、2.8 V、1.2 V 和 V5S 关断隔离。用可吸流模拟器和电阻箱核 NTC 与终止电压。'],
 ['假负载与瞬态','先不上真电池和舵机。记录启动、阶跃和制动波形。复核实购线束和保护板更低的限制，出现复位或限流异常立即停测。'],
 ['屏与相机','按实物脚序逐线通断，BL 负载与极性待核。屏幕通过后再核相机触点、供电和隐私断电。'],
 ['轴系与布线','测空载中位、方向、机械端点、线束弯折和制动回灌。校准前不放行动作。'],
 ['闭壳与日用','核温升、声音与回授、遮挡、隐私、重连、升级回退、连续运行与拆装。分项结果以项目日用检查表为准。']
];
const measures=[['U7 低档 / mA',351,449],['U7 高档 / mA',1240,1440],['RUN 最低 / V',3.4,4.7],
 ['3V3_H 最低 / V',3,3.3],['3V3_H 最高 / V',3,3.3],['J5 最低 / V',4.8,5.5],['J5 最高 / V',4.8,5.5],['J4 峰值 / A',0,2.7]];
const format='R2-9P-'+db.map(v=>v.hash.slice(0,12)).join('-');
let data={format,done:[],tests:checks.map(()=>[0,'']),values:measures.map(()=>'')};
function valid(obj){
 return obj?.format===format&&Array.isArray(obj.done)&&obj.done.length<=140&&new Set(obj.done).size===obj.done.length&&obj.done.every(k=>fitted.some(a=>a.key===k))
  &&Array.isArray(obj.tests)&&obj.tests.length===checks.length&&obj.tests.every(t=>Array.isArray(t)&&t.length===2&&[0,1,2].includes(t[0])&&typeof t[1]==='string'&&t[1].length<=1000)
  &&Array.isArray(obj.values)&&obj.values.length===measures.length&&obj.values.every(v=>typeof v==='string'&&v.length<32&&(v===''||/^-?\d+(\.\d+)?$/.test(v)));
}
function backup(){
 if(!valid(data)){put("storage","请修正测量数值后再保存");return}
 try{localStorage.setItem(format,JSON.stringify(data));put('storage','本浏览器暂存 · 更换文件或服务端口前请导出记录')}
 catch{put('storage','浏览器未保存，请导出记录')}
}
try{const old=JSON.parse(localStorage.getItem(format));if(valid(old))data=old}catch{}
$('save').onclick=()=>{
 if(!valid(data)){alert('请修正测量数值');return}
 const a=document.createElement('a');
 a.href=URL.createObjectURL(new Blob([JSON.stringify(data,null,2)],{type:'application/json'}));
 a.download='R2-装配记录.json';a.click();setTimeout(()=>URL.revokeObjectURL(a.href),5000);
};
$('load').onclick=()=>$('json').click();
$('json').onchange=async e=>{
 try{
  const f=e.target.files[0];if(!f)return;if(f.size>100000)throw Error();
  const obj=JSON.parse(await f.text());if(!valid(obj))throw Error();
  if(!confirm('用文件记录替换本页暂存的记录？'))return;
  data={format,done:obj.done,tests:obj.tests,values:obj.values};backup();forms();refresh();
 }catch{alert('记录格式、板号或取值不匹配，未覆盖现有记录。')}
 finally{e.target.value=''}
};
function ok(i){
 const [_,lo,hi]=measures[i],v=data.values[i];
 return /^-?\d+(\.\d+)?$/.test(v) && (i===2||i===7?+v>lo:+v>=lo) && +v<=hi;
}
function gate(i){
 const t=data.tests[i];
 if(t[0]!==1||!t[1].trim())return false;
 if(i===1)return [0,1].every(ok)&&first.every(id=>data.done.includes('P02R2-'+id));
 if(i===2)return data.done.includes('P02R2-U1')&&[2,3,4].every(ok)&&+data.values[3]<=+data.values[4];
 if(i===3)return [5,6,7].every(ok)&&+data.values[5]<=+data.values[6];
 return true;
}
const u1ok=()=>gate(0)&&gate(1);
function audit(){
 const failed=[];
 measures.forEach(([label,lo,hi],i)=>{
  const bad=data.values[i]!==''&&!ok(i);
  $('v'+i).classList.toggle('fail',bad);if(bad)failed.push(label);
 });
 for(const i of [3,5])if(ok(i)&&ok(i+1)&&+data.values[i]>+data.values[i+1])failed.push('最低值大于最高值');
 const next=checks.findIndex((_,i)=>!gate(i));
 data.tests.forEach(([s],i)=>{if(s===2)failed.push(checks[i][0]);});
 if(data.done.includes('P02R2-U1')&&!u1ok())failed.push('已登记 U1，前置检查缺失。保持断电，复核 U7 记录');
 if([0,1].some(i=>data.values[i]&&!ok(i)))failed.push('断电复测 J8 与 R8、R11，核对 U7 型号及接线');
 if([2,3,4].some(i=>data.values[i]&&!ok(i)))failed.push('断电隔离头板，查 RUN 和 3V3_H 供电及线束');
 if([5,6,7].some(i=>data.values[i]&&!ok(i)))failed.push('停止负载测试，核升压、回灌及 J4 路径，保持运动关闭');
 const msg=failed.length?'暂停排查 · '+failed.join('、'):next<0?'分项记录已填，日用验收仍需人工复核':'待核 · '+checks[next][0]+'。通过项需填写实测依据。';
 put('notice',msg+'\n'+(u1ok()?'U7 记录已填，装 U1 前再次确认 J8 开路。':'暂缓装 U1。先记录 U7 组五个位号及前两项检查。')+'  记录不放行固件。');
 put('missing',fitted.filter(a=>!data.done.includes(a.key)).map(a=>a.key).join('、')||'已登记全部 140 位');
}
function forms(){
 $('readings').replaceChildren(...measures.map(([n,lo,hi],i)=>{
  const l=document.createElement('label'),v=document.createElement('input');l.textContent=n;
  v.id='v'+i;v.inputMode='decimal';v.maxLength=24;v.value=data.values[i];v.placeholder=(i===2||i===7?'> ':'')+lo+' – '+hi;
  v.oninput=()=>{data.values[i]=v.value.trim();audit();if(valid(data))backup();else put('storage','测量数值格式错误，本次更改尚未保存')};
  l.append(v);return l;
 }));
 $('gates').replaceChildren(...checks.map(([name,desc],i)=>{
  const c=document.createElement('div');c.className='card';
  c.innerHTML='<div class="line"><strong></strong><select><option>待测</option><option>通过</option><option>未通过</option></select></div><p></p><textarea rows="2" maxlength="1000" placeholder="测量条件、仪器读数、证据文件名与复测结果"></textarea><div class="printNote" hidden></div>';
  c.querySelector('strong').textContent='0'+(i+1)+'　'+name;c.querySelector('p').textContent=desc;
  const s=c.querySelector('select'),t=c.querySelector('textarea');
  s.setAttribute('aria-label',name);s.selectedIndex=data.tests[i][0];t.value=data.tests[i][1];
  s.onchange=t.oninput=()=>{data.tests[i]=[s.selectedIndex,t.value];audit();backup()};return c;
 }));
 audit();
}
$('print').onclick=()=>window.print();
window.onbeforeprint=()=>document.querySelectorAll('.printNote').forEach((e,i)=>{e.hidden=false;e.textContent=data.tests[i][1]});
window.onafterprint=()=>document.querySelectorAll('.printNote').forEach(e=>e.hidden=true);
let selected=all.find(a=>a.id==='U7'),side='T',zoom=1,dx=0,dy=0,scale=1,items=[],same=false,net='';
const map=$('map'), ctx=map.getContext('2d');
const done=a=>data.done.includes(a.key);
const layer=(a,s=side)=>a.pads.some(p=>p[2]===3||p[2]===(s==='B'?2:1));
const xy=(x,y)=>[map.clientWidth/2+dx+(side==='B'?-x:x)*scale,map.clientHeight/2+dy-y*scale];
const siblings=a=>a.fit&&selected.fit&&a.part===selected.part&&a.pkg===selected.pkg;
function draw(){
 if(!map.clientWidth)return;
 const w=map.clientWidth,h=map.clientHeight,r=Math.min(devicePixelRatio,2),b=db[selected.b];
 map.width=Math.round(w*r);map.height=Math.round(h*r);ctx.setTransform(r,0,0,r,0,0);
 scale=Math.min((w-34)/(selected.b?75:46),(h-32)/(selected.b?50:45))*zoom;
 ctx.save();ctx.translate(...xy(0,0));ctx.scale((side==='B'?-1:1)*scale,-scale);
 ctx.beginPath();let last;
 for(const [g,x,y,i,j] of b.outline){
  if(!last)ctx.moveTo(x,y);
  else if(g===1)ctx.lineTo(x,y);
  else{
   const cx=last[0]+i,cy=last[1]+j;
   ctx.arc(cx,cy,Math.hypot(i,j),Math.atan2(-j,-i),Math.atan2(y-cy,x-cx),g===2);
  }
  last=[x,y];
 }
 ctx.closePath();ctx.fillStyle='#163962';ctx.fill();ctx.strokeStyle='#0a2449';ctx.lineWidth=.18;ctx.stroke();
 for(const [x,y,d] of b.holes){ctx.beginPath();ctx.arc(x,y,d/2,0,7);ctx.fillStyle='#e4f0ff';ctx.fill()}
 ctx.restore();
 const list=all.filter(a=>a.b===selected.b&&layer(a));
 const tags=[];
 for(const a of list.sort((a,b)=>Number(a===selected)-Number(b===selected))){
  const active=a===selected;
  const q=$('search').value.trim().toUpperCase();
  const pads=a.pads.filter(p=>p[2]===3||p[2]===(side==='B'?2:1));
  for(const [num,n,l,x,y,u,v] of pads){
   const [px,py]=xy(x,y),pw=scale*u,ph=scale*v;
   ctx.fillStyle=active?'#56ddff':n&&(n===net||n===q)?'#f78bb8':siblings(a)?'#ffb447':done(a)?'#55deb1':a.fit?'#adc7e2':'#8596b2';
   ctx.fillRect(px-pw/2,py-ph/2,pw,ph);
   if(l===3){ctx.beginPath();ctx.arc(px,py,Math.min(pw,ph)*.24,0,7);ctx.fillStyle='#163962';ctx.fill()}
   if((active||zoom>=2)&&(num==='1'||num==='A1')){
    ctx.beginPath();ctx.arc(px,py,Math.max(2,Math.min(pw,ph)*.25),0,7);ctx.strokeStyle='#ff634c';ctx.lineWidth=2;ctx.stroke();
   }
  }
  const [px,py]=xy(a.x,a.y);
  if(active){
   const boxes=pads.map(p=>{const [x,y]=xy(p[3],p[4]);return [x-p[5]*scale/2,y-p[6]*scale/2,x+p[5]*scale/2,y+p[6]*scale/2]});
   const [x,y,r,b]=[0,1,2,3].map(i=>(i<2?Math.min:Math.max)(...boxes.map(t=>t[i])));
   ctx.strokeStyle='#63dcff';ctx.lineWidth=2;
   ctx.strokeRect(x-4,y-4,r-x+8,b-y+8);
   tags.push([a.id,(x+r)/2,y-15,true]);
  }else if(zoom>1.8||siblings(a)||items.length<18&&items.includes(a)||/^(U|J|SW|L)/.test(a.id)){
   tags.push([a.id,px,py,false]);
  }
 }
 ctx.font='bold 12px Segoe UI';ctx.textAlign='center';ctx.textBaseline='middle';
 const used=[];
 for(const [id,x0,y0,active] of tags.reverse()){
  const tw=ctx.measureText(id).width+8;
  const x=active?Math.min(w-tw/2,Math.max(tw/2,x0)):x0,y=active?Math.max(10,y0):y0;
  if(used.some(([a,b,u])=>Math.abs(x-a)<(tw+u)/2&&Math.abs(y-b)<17))continue;
  used.push([x,y,tw]);ctx.fillStyle=active?'#2166da':'#09284bd9';ctx.fillRect(x-tw/2,y-8,tw,16);
  ctx.fillStyle='#fff';ctx.fillText(id,x,y);
 }
 put('position',Math.round(100*zoom)+'% · '+(side==='B'?'左右镜像':'顶视'));
}
function choose(a,locate=false){
 if(!a)return;
 if(a.b!==selected.b)fit();
 selected=a;if(!layer(a))side=a.side;
 net='';refresh();if(locate||zoom>1.1)center();
}
function filter(){
 let v=$('filter').value,q=$('search').value.trim().toUpperCase();
 items=all.filter(a=>(q||same||a.b===selected.b&&layer(a))&&(!same||siblings(a))&&
  (!q||[a.key,a.part,a.value,a.pkg,a.design,...a.pads.map(p=>p[1])].some(s=>s.toUpperCase().includes(q)))&&
  (v==='all'||v==='first'&&first.includes(a.id)||v==='net'&&/^(J|SW|TP)/.test(a.id)||v==='aux'&&!a.fit||v==='todo'&&a.fit&&!done(a)||v==='ok'&&done(a)));
 items.sort((a,b)=>Number(b.id===q)-Number(a.id===q)||a.b-b.b||a.id.localeCompare(b.id,'en',{numeric:true}));
 put('match',(same?'相同实购料':q?'两板检索':'本面位号')+' · '+items.length);
 $('list').replaceChildren(...items.map(a=>{
  const b=action((done(a)?'✓ ':'')+((q||same)?'P0'+(a.b+1)+' / ':'')+a.id+'　'+a.value,()=>choose(a));
  b.title=a.part;b.setAttribute('aria-pressed',a===selected);b.className=done(a)?'done':'';return b;
 }));
 put('same',same?'退出同料':'只看同料');
}
function refresh(){
 filter();
 const a=selected;
 document.querySelectorAll('[data-pcb]').forEach(b=>b.setAttribute('aria-pressed',+b.dataset.pcb===a.b));
 document.querySelectorAll('[data-side]').forEach(b=>b.setAttribute('aria-pressed',b.dataset.side===side));
 put('count',data.done.length+' / 140 位已装');$('progress').value=data.done.length;
 put('title',db[a.b].id+'　'+(side==='B'?'背面':'正面')+' · '+(a.b?'75 × 50':'46 × 45')+' mm');
 put('part',a.id+'　'+a.value);put('sku',a.part);put('source',a.pkg+' · '+a.source);
 put('side',a.side+' · '+a.rot+'°');
 const rules={U3:'器件中心 (8.650, −3.450) mm，CPL 中点偏 0.175 mm。',U1:'先测 U7 两档限流。断电并恢复 J8 开路后再装 U1。',SW1:'面板开关，用六线接入。核中位断开。',J8:'装排针，默认不装帽。电脑禁止用高档。',U7:'核 R8、R11、R10。U1 暂不装，电池、舵机、相机与屏均断开。',JH3:'按网名接屏，BL 先悬空。拨动 SW2 前核对相机供电。'};
 put('note',[rules[a.id],a.note].filter(Boolean).join(' ')||'按丝印和引脚号核对方向。图中仅表示铜焊盘，勿作贴装坐标。');
 $('pins').replaceChildren(...a.pads.map(([p,n])=>action(p+' · '+(n||'无网名'),()=>{if(n){net=n;$('search').value=n;same=false;$('filter').value='all';filter();draw()}})));
 put('mark',!a.fit?'不计数':done(a)?'撤销已装':a.id==='U1'&&!u1ok()?'先核 U7':'标为已装');
 $('mark').disabled=!a.fit;$('same').disabled=!a.fit;draw();
}
function fit(){zoom=1;dx=dy=0;draw()}
function center(){
 zoom=3;dx=dy=0;draw();
 const [x,y]=xy(selected.x,selected.y);
 dx=map.clientWidth/2-x;dy=map.clientHeight/2-y;draw();
}
function changeZoom(f,x=0,y=0){
 const next=Math.max(1,Math.min(9,zoom*f));
 dx=x+(dx-x)*next/zoom;dy=y+(dy-y)*next/zoom;zoom=next;
 if(zoom===1)fit();else draw();
}
$('fit').onclick=fit;$('zoom').onclick=center;$('in').onclick=()=>changeZoom(1.5);$('out').onclick=()=>changeZoom(1/1.5);
map.onwheel=e=>{e.preventDefault();changeZoom(e.deltaY<0?1.2:1/1.2,e.offsetX-map.clientWidth/2,e.offsetY-map.clientHeight/2)};
map.onpointerdown=e=>{
 map.setPointerCapture(e.pointerId);
 const {clientX:x,clientY:y}=e,orig=[dx,dy];
 map.onpointermove=e=>{dx=orig[0]+e.clientX-x;dy=orig[1]+e.clientY-y;draw()};
 map.onpointerup=e=>{
  map.onpointermove=null;
  if(Math.hypot(e.clientX-x,e.clientY-y)>5)return;
  let near=22,hit=null;
  for(const a of all)if(a.b===selected.b&&layer(a)){
   for(const p of a.pads){
    if(p[2]!==3&&p[2]!== (side==='B'?2:1))continue;
    const [u,v]=xy(p[3],p[4]),d=Math.hypot(e.offsetX-u,e.offsetY-v);
    if(d<near){near=d;hit=a}
   }
  }
  if(hit){same=false;choose(hit)}
 };
 map.onpointercancel=()=>map.onpointermove=null;
};
function resetSearch(){same=false;net='';$('filter').value='all';$('search').value=''}
document.querySelectorAll('[data-pcb]').forEach(b=>b.onclick=()=>{resetSearch();side='T';fit();choose(all.find(a=>a.id===(+b.dataset.pcb?'U7':'U12')))});
document.querySelectorAll('[data-side]').forEach(b=>b.onclick=()=>{side=b.dataset.side;resetSearch();fit();choose(all.find(a=>a.b===selected.b&&a.side===side)||all.find(a=>a.b===selected.b&&layer(a)))});
$('mark').onclick=()=>{
 const a=selected;if(!a.fit)return;
 if(done(a))data.done=data.done.filter(k=>k!==a.key);
 else if(a.id==='U1'&&!u1ok()){page('check');return}
 else data.done.push(a.key);
 backup();refresh();
};
$('same').onclick=()=>{const turn=!same;resetSearch();same=turn;refresh()};
$('next').onclick=()=>{
 const i=items.indexOf(selected);
 const seq=items.slice(i+1).concat(items.slice(0,i+1));
 choose(seq.find(a=>a.fit&&!done(a))||seq[0]);
};
$('filter').onchange=()=>{same=false;net='';if($('filter').value==='first'){$('search').value='';side='T';choose(all.find(a=>a.id==='U7'))}refresh()};
$('search').oninput=()=>{same=false;net='';filter();const a=items.find(v=>v.id===$('search').value.trim().toUpperCase());if(a)choose(a);else draw()};
$('search').onkeydown=e=>{if(e.key==='Enter')choose(items[0],true)};
const script=name=>new Promise((resolve,reject)=>{const el=document.createElement('script');el.src=name;el.onload=resolve;el.onerror=reject;document.head.append(el)});
let viewer;
async function page(id){
 for(const b of document.querySelectorAll('nav button')){
  const active=b.dataset.page===id;b.setAttribute('aria-pressed',active);$(b.dataset.page).hidden=!active;
 }
 if(id==='board')refresh();
 if(id==='check')audit();
 if(id==='model'){
  viewer??=script('model.js').then(()=>script('viewer.js')).then(()=>window.startModel());
  try{await viewer;window.drawModel()}catch(err){put('geometry','当前浏览器无法载入三维视图。请启用 WebGL 2，或用 STEP 查看。');console.error(err)}
 }
}
document.querySelectorAll('nav button').forEach(b=>b.onclick=()=>page(b.dataset.page));
new ResizeObserver(draw).observe(map);
forms();backup();page('board');
