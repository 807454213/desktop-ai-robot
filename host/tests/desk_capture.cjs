// Synthetic browser test. Neither the desktop nor a model provider is accessed.
const { chromium }=require('playwright');
const path=require('node:path'),assert=require('node:assert/strict');
(async()=>{
 const browser=await chromium.launch({channel:'msedge',headless:true});
 try{
  const page=await browser.newPage({viewport:{width:1152,height:820}});
  const errors=[],requests=[];
  page.on('pageerror',e=>errors.push(e.message));
  page.setDefaultTimeout(5000);
  const origin='http://127.0.0.1:64220';
  const cfg={memory:true,style:0,rest:0,quiet:-1,network:'',app:'',
     rules:Array.from({length:14},()=>({text:'',face:1,effect:2}))};
  await page.route('**/*',async r=>{
   const url=new URL(r.request().url());assert.equal(url.origin,origin);
   let file=url.pathname.slice(1)||'index.html';
   if(file==='api/state')return r.fulfill({json:{link:'设备未连接',questions:true,mode:0,used:0,limit:5}});
   if(file==='api/desk'){
    const j=r.request().postDataJSON();
    if(j.op==='ask')requests.push(j);
    return r.fulfill({json:{config:cfg,epoch:1,rev:1,mode:0,cloud:true,events:[],cpu:0,ram:0,
      checks:[],peak:0,uptime:60,answer:j.op==='ask'?'模拟回答':''}});
   }
   if(!['index.html','app.js','desk.js','ui.css','desk.css','robot-mark.png'].includes(file))return r.abort();
   return r.fulfill({path:path.resolve(__dirname,'../src/web',file)});
  });
  await page.addInitScript(()=>{
   // Only a synthetic test-pattern canvas can be captured.
   window.testTracks=[];
   navigator.mediaDevices.getDisplayMedia=async opts=>{
    if(opts.audio!==false)throw Error('audio');
    const canvas=document.createElement('canvas');canvas.width=500;canvas.height=300;
    const ctx=canvas.getContext('2d');ctx.fillStyle='#197766';ctx.fillRect(0,0,500,300);
    const s=canvas.captureStream(2),track=s.getVideoTracks()[0];
    track.getSettings=()=>({displaySurface:'window'});window.testTracks.push(track);
    return s;
   };
  });
  await page.goto(origin+'/#offline-fixture');
  await page.waitForSelector('#service.live');
  await page.click('[data-tab="assist"]');await page.click('#share');
  await page.waitForSelector('#still:visible');
  assert.equal(await page.evaluate(()=>window.testTracks[0].readyState),'ended');
  assert.equal(requests.length,0);
  await page.fill('#question','请分析测试图');
  page.once('dialog',d=>d.dismiss());await page.click('#sendQuestion');assert.equal(requests.length,0);
  page.once('dialog',d=>d.accept());await page.click('#sendQuestion');
  await page.waitForSelector('#still',{state:'hidden'});
  assert.equal(requests.length,1);assert.match(requests[0].jpeg,/^\/9j\//);
  assert.equal(requests[0].prompt,'请分析测试图');assert(!('history' in requests[0]));
  assert.equal(await page.getAttribute('#still','src'),null);
  await page.click('#share');await page.waitForSelector('#still:visible');
  await page.click('[data-tab="home"]');assert.equal(await page.getAttribute('#still','src'),null);
  assert.equal(requests.length,1);assert.deepEqual(errors,[]);
  console.log('PASS synthetic window: one frame, track stopped, cancel sends nothing, confirm sends once, tab switch clears preview');
 }finally{await browser.close();}
})().catch(e=>{console.error(e);process.exitCode=1});
