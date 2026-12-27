// Offline first. Also accepts an already running RobotHost origin to exercise the embedded kit.
const {chromium}=require('playwright'),assert=require('node:assert/strict'),path=require('node:path'),fs=require('node:fs');
const root=path.resolve(__dirname,'..'),out=path.join(root,'.build/host/web-qa/assembly');
fs.mkdirSync(out,{recursive:true});
const source=process.argv[2];
const url=source&&/^https?:/.test(source)?new URL('/assembly.html',source).href:
 require('node:url').pathToFileURL(source?path.resolve(source):path.join(root,'src/web/assembly.html')).href;
(async()=>{
 const browser=await chromium.launch({channel:'msedge',headless:true,args:['--enable-unsafe-swiftshader']});
 try{
 const p=await browser.newPage({viewport:{width:1440,height:940}});
 const errors=[];
 p.on('pageerror',e=>errors.push(e.message));p.on('console',m=>{if(m.type()==='error')errors.push(m.text())});
 p.on('request',r=>{if(!r.url().startsWith(new URL('.',url).href)&&!r.url().startsWith('blob:'))errors.push('outside asset')});
 const shot=async name=>p.screenshot({path:path.join(out,name+'.png')});
 await p.goto(url);await p.waitForSelector('#map');await shot('board');
 assert.equal(await p.evaluate(()=>window.boards.flatMap(b=>b.items).filter(a=>a.fit).length),140);
 await p.fill('#search','U1');await p.click('#mark');await p.waitForSelector('#check:visible');
 await p.fill('#v0','450');assert.match(await p.textContent('#notice'),/暂停排查.*J8 与 R8/);
 await p.fill('#v0','397');await p.fill('#v1','1340');
 for(let i=0;i<2;i++){
  await p.locator('#gates select').nth(i).selectOption({index:1});
  await p.locator('#gates textarea').nth(i).fill('模拟回归，不是实测');
 }
 await p.click('[data-page=board]');
 for(const key of ['U7','R8','R10','R11','J8','U1']){
  await p.fill('#search',key);await p.click('#mark');
 }
 assert.match(await p.textContent('#count'),/^6 /);
 await p.reload();assert.match(await p.textContent('#count'),/^6 /);
 await p.click('[data-pcb="0"]');await p.click('[data-side=B]');await p.fill('#search','JH3');await p.click('#zoom');await shot('mirror');
 const save=p.waitForEvent('download');await p.click('#save');const f=await (await save).path();
 p.on('dialog',d=>d.accept());await p.setInputFiles('#json',f);
 await p.click('[data-page=model]');await p.waitForFunction(()=>!!window.drawModel,null,{timeout:8000}).catch(()=>assert.fail(JSON.stringify(errors)));
 await p.waitForTimeout(450);await shot('model');await p.click('#play');await p.waitForTimeout(1400);await shot('mid');
 await p.waitForFunction(()=>document.querySelector('#apart').value==='100');await shot('expanded');
 await p.selectOption('#step',{index:3});await p.waitForTimeout(130);await shot('head');
 await p.setViewportSize({width:390,height:844});
 for(const page of ['model','board','check']){
  await p.click('[data-page='+page+']');await p.waitForTimeout(180);await shot('mobile-'+page);
  assert(await p.evaluate(()=>document.documentElement.scrollWidth<=innerWidth),page);
 }
 await p.pdf({path:path.join(out,'report.pdf'),format:'A4',printBackground:true});
 assert.deepEqual(errors,[]);console.log('Assembly OK: locks, report, 140 sites, mirror, STEP animation, mobile, offline');
 }finally{await browser.close()}
})().catch(e=>{console.error(e);process.exitCode=1});
