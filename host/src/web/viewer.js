'use strict';
window.startModel=async function(){
 const steps=[
  ['底座与电源','核对 P02、USB 和开关位置，先布六根 SW1 引线。先测 U7，J8 恢复开路后再焊 U1。底部不要封死。',1],
  ['水平转台','先在脱离连杆的夹具上核中位与方向。舵盘孔距目标 15 mm，保留中心螺钉工具通道。',2],
  ['立柱与从动轴','核对 M3 半牙光杆、轴座与隔套，检查两侧阻尼片。全程转动不得夹线。',2],
  ['屏幕与四夹','先试打头壳与四夹。核 76.56 × 40 mm 孔距，先穿线后交叉轻紧。软垫只压黑框。',3],
  ['相机、按键与头板','核 FPC 触点面及脚 1。检查推杆、隐私拨叉行程和麦克风声孔，天线端留空。',3],
  ['后盖与声腔','检查喇叭密封、导线余量和防尘网。面盖最后定位，拆修前断开全部电源。',0]
 ];
 const routes=[
  ['转台穿线','转台示例路径长度变化约 15 mm，另留弯折与维修余量。模拟通径原件 Ø2.64，试件 Ø3.90 mm。'],
  ['俯仰过线','示例跨距变化 5.42 mm。线束走活动侧，避开从动轴和夹臂，实测两端极限。'],
  ['从动轴','M3 × 25 半牙，光杆接近 Ø3。隔套长 12 mm，阻尼片目标 0.75 mm，实测螺头及牙长。'],
  ['屏幕与面盖','JH3 按信号名接七线，BL 另核，SDA-O 留空。先看四角和摄像头视野再固定面盖。']
 ];
 steps.forEach(([n],i)=>$('step').add(new Option('0'+(i+1)+'　'+n,i)));
 routes.forEach(([n,t])=>{const c=document.createElement('div');c.className='card';c.innerHTML='<b></b><p></p>';c.firstChild.textContent=n;c.lastChild.textContent=t;$('routes').append(c)});
 const canvas=$('cad'),gl=canvas.getContext('webgl2',{antialias:true,alpha:true,preserveDrawingBuffer:true});
 if(!gl)throw Error('WebGL2 unavailable');
 const program=gl.createProgram();
 function shader(type,src){
  const sh=gl.createShader(type);gl.shaderSource(sh,'#version 300 es\n'+src);gl.compileShader(sh);
  if(!gl.getShaderParameter(sh,gl.COMPILE_STATUS))throw Error(gl.getShaderInfoLog(sh));gl.attachShader(program,sh);
 }
 shader(gl.VERTEX_SHADER,`
 layout(location=0) in vec3 pos;
 layout(location=1) in vec3 normal;
 uniform vec3 delta;
 uniform float offset;
 uniform vec4 angles;
 uniform vec2 scale;
 out vec3 N;
 mat2 rot(float t){float c=cos(t),s=sin(t);return mat2(c,s,-s,c);}
 void main(){
  vec3 p=pos-vec3(0.,0.,110.);
  p.yz=rot(-angles.w)*p.yz;p.xy=rot(angles.z)*p.xy;p+=delta+vec3(0.,0.,34.);
  p.z+=offset;p.xy=rot(angles.x)*p.xy;p.yz=rot(angles.y)*p.yz;
  gl_Position=vec4(p.xz*scale,p.y/400.,1.);
  vec3 n=normal;n.yz=rot(-angles.w)*n.yz;n.xy=rot(angles.z+angles.x)*n.xy;
  n.yz=rot(angles.y)*n.yz;N=n;
 }`);
 shader(gl.FRAGMENT_SHADER,`
 precision highp float;
 in vec3 N;uniform vec3 color;out vec4 result;
 void main(){
  vec3 n=normalize(N);if(n.y>0.)n=-n;
  float light=max(0.,dot(n,normalize(vec3(-.55,-.65,.85))));
  float rim=pow(1.+n.y,2.);
  result=vec4(color*(.60+.48*light)+vec3(.06,.085,.14)*rim,1.);
 }`);
 gl.linkProgram(program);if(!gl.getProgramParameter(program,gl.LINK_STATUS))throw Error(gl.getProgramInfoLog(program));
 gl.useProgram(program);gl.enable(gl.DEPTH_TEST);
 const u=name=>gl.getUniformLocation(program,name),angle=u('angles'),scale=u('scale'),offset=u('offset'),delta=u('delta'),color=u('color');
 const raw=s=>Uint8Array.from(atob(s),c=>c.charCodeAt(0));
 const data=await new Response(new Blob([raw(window.robotMesh)]).stream().pipeThrough(new DecompressionStream('gzip'))).json();
 window.robotMesh=null;
 function material(k){
  if(/^(Dock|BaseTray|Cowl|RearCover|Hatch|SoleReturn|FrontBadge)$/.test(k))return 'e1eafa';
  if(/^(P01|P02|CAM1|LCD1)$/.test(k))return '168786';
  if(/^(LensGlint|Lightpipe|Eye|Smile|Dimple)/.test(k))return '72e8ff';
  if(/^(Blush|Privacy_Handle|Talk_Cap|Accent)/.test(k))return 'ff9465';
  if(/^(Glass|Aperture|Lens|Vents|Foot|SpeakerMesh)/.test(k))return '112847';
  if(/^(TiltMotor|YawMotor|Clip|Pack|Privacy_|Stem|Seam)/.test(k))return '3276e4';
  if(/^(U12|Idler|YawHorn|TiltSpline|SW1)/.test(k))return 'adbfd3';
  return '496686';
 }
 function shift(k,g){
  if(/^(Glass|Eye|Smile|Dimple|Blush|Lens|Aperture)/.test(k))return [0,-97,17];
  if(k==='Trim')return [0,-74,17];
  if(k==='LCD1'||k==='CAM1')return [0,-46,17];
  if(k.startsWith('Clip'))return [k[4]==='R'?22:-22,-21,17];
  if(k==='RearCover')return [0,90,17];
  if(k.startsWith('Speaker')||k==='RearCabinet')return [0,57,17];
  if(/^(P01|U12|Mic)/.test(k))return [0,32,63];
  if(/^(Privacy|Talk)/.test(k))return [0,0,80];
  if(k==='Cowl')return [0,0,17];
  if(k==='Idler'||k==='IdlerSpacer'||k==='IdlerSeat')return [k==='Idler'?-78:k==='IdlerSeat'?-42:-26,0,8];
  if(k==='TiltSeat'||k==='TiltMotor')return [k==='TiltSeat'?55:30,0,14];
  if(g===1)return [0,0,0];
  if(k==='Dock'||/^(Vents|FrontBadge|Accent)/.test(k))return [75,0,-26];
  if(k.startsWith('SW1')||/^(Lightpipe|IoPlug|PlugInsert)/.test(k))return [0,40,-65];
  if(k==='Pack')return [0,-44,-62];
  if(k==='P02'||k==='J4_XA_mated')return [0,0,-65];
  if(/^(Yaw)/.test(k))return [0,0,k==='YawMotor'?-33:-16];
  return [0,0,-94];
 }
 const parts=data.map(([k,g,n,s])=>{
  const buf=raw(s).buffer,v=new Int16Array(buf,0,3*n),ix=new Uint16Array(buf,6*n);
  const vao=gl.createVertexArray();gl.bindVertexArray(vao);
  const vertices=new Float32Array(ix.length*6);
  for(let i=0;i<ix.length;i+=3){
   const a=3*ix[i],b=3*ix[i+1],c=3*ix[i+2];
   const x=v[b]-v[a],y=v[b+1]-v[a+1],z=v[b+2]-v[a+2],X=v[c]-v[a],Y=v[c+1]-v[a+1],Z=v[c+2]-v[a+2];
   for(let j=i;j<i+3;j++){
    const l=3*ix[j];vertices.set([v[l]/100,v[l+1]/100,v[l+2]/100,y*Z-z*Y,z*X-x*Z,x*Y-y*X],6*j);
   }
  }
  gl.bindBuffer(gl.ARRAY_BUFFER,gl.createBuffer());gl.bufferData(gl.ARRAY_BUFFER,vertices,gl.STATIC_DRAW);
  for(let i=0;i<2;i++){gl.enableVertexAttribArray(i);gl.vertexAttribPointer(i,3,gl.FLOAT,false,24,12*i)}
  return {k,g,vao,length:ix.length,move:shift(k,g),rgb:material(k).match(/../g).map(c=>parseInt(c,16)/255)};
 });
 let az=-.46,el=.26,mag=1,run=0;
 const draw=window.drawModel=()=>{
  if(!canvas.clientWidth)return;
  const r=Math.min(1.7,devicePixelRatio),w=Math.round(canvas.clientWidth*r),h=Math.round(canvas.clientHeight*r);
  if(canvas.width!==w||canvas.height!==h){canvas.width=w;canvas.height=h}
  gl.viewport(0,0,w,h);gl.clear(gl.COLOR_BUFFER_BIT|gl.DEPTH_BUFFER_BIT);
  const q=+$('apart').value/100,sub=$('isolate').selectedIndex,rad=Math.PI/180;
  const s=mag*Math.min(w/(sub===2?105+155*q:142+157*q),h/(sub===2?115+80*q:sub===1||sub===3?135+136*q:190+176*q));
  gl.uniform1f(offset,sub===3?-39-27*q:sub===1?46+45*q:sub===2?-14:0);
  gl.uniform2f(scale,2*s/w,2*s/h);
  for(const p of parts){
   if(sub===4?/^(Glass|Eye|Blush|Smile|Dimple|Trim|Dock|RearCover|Cowl|FrontBadge|Lens|Aperture)/.test(p.k):sub&&p.g!==sub-1)continue;
   gl.bindVertexArray(p.vao);
   gl.uniform3fv(color,p.rgb);gl.uniform3fv(delta,p.move.map(v=>v*q));
   gl.uniform4f(angle,az-.56*q,el,p.g?rad*$('pan').value:0,p.g===2?rad*$('tilt').value:0);
   gl.drawArrays(gl.TRIANGLES,0,p.length);
  }
  put('pct',Math.round(q*100)+'%');for(const k of ['pan','tilt'])put(k+'Val',$(k).value+'°');
 };
 const stop=()=>{cancelAnimationFrame(run);run=0;put('play',+$('apart').value===100?'播放合拢':'播放拆解')};
 $('play').onclick=()=>{
  if(run){stop();return}
  if($('model').hidden)return;
  const a=+$('apart').value,b=a===100?0:100,start=performance.now();put('play','暂停');
  let prev=-100;
  function tick(t){
   if($('model').hidden||document.hidden){stop();return}
   const u=Math.min(1,(t-start)/3600);
   if(t-prev>=33||u===1){$('apart').value=a+(b-a)*u*u*(3-2*u);draw();prev=t}
   if(u<1)run=requestAnimationFrame(tick);else stop();
  }
  run=requestAnimationFrame(tick);
 };
 for(const key of ['pan','tilt','apart','isolate'])$(key).oninput=()=>{stop();draw()};
 $('step').onchange=()=>{
  const [name,desc,g]=steps[$('step').selectedIndex];put('stepName',name);put('advice',desc);$('isolate').selectedIndex=g;
  $('apart').value=65;stop();draw();
 };
 $('home').onclick=()=>{az=-.46;el=.26;mag=1;$('pan').value=$('tilt').value=$('apart').value=0;$('isolate').selectedIndex=0;stop();draw()};
 canvas.onpointerdown=e=>{
  const x=e.clientX,y=e.clientY,a=az,b=el;canvas.setPointerCapture(e.pointerId);
  canvas.onpointermove=e=>{az=a+(e.clientX-x)*.012;el=Math.max(-1.55,Math.min(1.55,b+(e.clientY-y)*.01));draw()};
  canvas.onpointerup=canvas.onpointercancel=()=>canvas.onpointermove=null;
 };
 canvas.onwheel=e=>{e.preventDefault();mag=Math.min(3,Math.max(.5,mag*(e.deltaY>0?.9:1.1)));draw()};
 new ResizeObserver(draw).observe(canvas);
 $('step').selectedIndex=0;$('step').onchange();$('home').click();
};
