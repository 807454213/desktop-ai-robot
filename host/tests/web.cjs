// Run with Node and Playwright after building WebFixture and SettingsUI.
// The isolated Win32 test desktop supplies the connection URL over a private pipe.
const {chromium}=require('playwright');
const assert=require('node:assert/strict');
const path=require('node:path');
const http=require('node:http');
const fs=require('node:fs');
const {spawn}=require('node:child_process');
const readline=require('node:readline');
const root=path.resolve(__dirname,'..','.build','host');
const bin=path.join(root,'bin');
const cwd=path.join(root,'web-qa');
fs.mkdirSync(cwd,{recursive:true});
const fixture=spawn(path.join(bin,'SettingsUI.exe'),[path.join(bin,'WebFixture.exe'),'--web'],
  {cwd,windowsHide:true,stdio:['pipe','pipe','inherit']});
const output=readline.createInterface({input:fixture.stdout})[Symbol.asyncIterator]();
const done=new Promise(resolve=>fixture.once('exit',resolve));
async function check(op){
  fixture.stdin.write(op+'\n');
  assert.equal((await output.next()).value,'OK',op);
}
async function run(){
  const url=(await output.next()).value;
  assert(url);
  const {origin,hash}=new URL(url);
  const auth={'X-Robot-Session':hash.slice(1)};
  const api=(id,headers,method='GET')=>fetch(origin+'/api/'+id,{headers,method,signal:AbortSignal.timeout(5000)});
  const wrongHost=await new Promise((resolve,reject)=>{
    const req=http.get(origin+'/api/state',{headers:{Host:'example.invalid',...auth}},res=>{
      res.resume();resolve(res.statusCode);
    });
    req.setTimeout(5000,()=>req.destroy());req.on('error',reject);
  });
  assert.equal(wrongHost,400);
  assert.equal((await api('state',{})).status,403);
  assert.equal((await api('office',{Origin:origin},'POST')).status,403);
  assert.equal((await api('office',auth)).status,405);
  assert.equal((await api('office',{...auth,Origin:'https://example.invalid'},'POST')).status,403);
  assert.equal((await api('state',auth)).status,200);
  assert.equal((await api('test',{...auth,Origin:origin},'POST')).status,412);
  const state=await (await api('state',auth)).json();
  assert.equal(state.mode,0);
  assert(!Object.keys(state).some(k=>/endpoint|url|path|workspace|key|port|identity|^ip$/i.test(k)));
  console.log('PASS local session, host/method/origin checks, offline trial blocked, filtered state');
  const browser=await chromium.launch({channel:'msedge',headless:true});
  try{
    const page=await browser.newPage({viewport:{width:1440,height:940},reducedMotion:'reduce'});
    page.setDefaultTimeout(6000);
    const errors=[];
    page.on('pageerror',e=>{console.error(e.message);errors.push(e.message)});
    const shot=async name=>{
      assert(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
      await page.screenshot({path:path.join(cwd,name+'.png'),fullPage:true});
    };
    const mode=async id=>{
      await page.click('[data-api="'+id+'"]');
      await page.waitForSelector('[data-api="'+id+'"][aria-pressed="true"]');
    };
    await page.goto(url);
    await page.waitForSelector('#service.live');
    assert(!page.url().includes('#'));
    const mark=page.locator('.brand img.logo');
    assert.equal(await mark.getAttribute('src'),'/robot-mark.png');
    assert.equal(await page.getAttribute('link[rel="icon"]','href'),'/robot-mark.png');
    assert.equal(await mark.evaluate(async el=>{await el.decode();return el.naturalWidth;}),96);
    const embedded=await fetch(origin+'/robot-mark.png');
    assert.equal(embedded.headers.get('content-type'),'image/png');
    assert.deepEqual(Buffer.from(await embedded.arrayBuffer()),fs.readFileSync(path.join(__dirname,'../src/web/robot-mark.png')));
    console.log('PASS embedded RobotHost icon, native large and small handles, web logo and favicon');
    await shot('desktop');
    const desk=async (p,opts={})=>fetch(origin+'/api/desk',{method:'POST',headers:{...auth,Origin:origin,'Content-Type':'application/json',...opts},body:JSON.stringify(p)});
    assert.equal((await desk({op:'read'},{Origin:'https://other.invalid'})).status,403);
    assert.equal((await desk({op:'read'},{'X-Robot-Session':'none'})).status,403);
    const initial=await (await desk({op:'read'})).json();
    assert(!initial.config.bridge&&!initial.config.multi&&!initial.config.memory&&!initial.config.voice);
    const post=(op,a={})=>desk({op,rev:initial.rev,epoch:initial.epoch,...a});
    assert.equal((await post('mic')).status,412);
    assert.equal((await post('ask',{prompt:'no',jpeg:''})).status,412);
    assert.equal((await post('settings',{config:{rules:[{}]}})).status,400);
    assert.equal((await post('focus',{minutes:999})).status,400);
    const tab=async name=>{
      await page.click('[data-tab="'+name+'"]');
      if(name!=='home')await page.waitForSelector('#'+name+':visible');
    };
    await tab('lab');await page.waitForFunction(()=>document.querySelector('#procCPU').textContent.includes('%'));
    await shot('lab-desktop');
    if(process.argv.includes('--dark')){
      await page.emulateMedia({colorScheme:'dark'});await shot('lab-dark');
      await tab('home');await shot('home-dark');await tab('lab');await page.emulateMedia({colorScheme:'light'});
    }
    if(process.argv.includes('--assembly')){
      const kit=await Promise.all([page.waitForEvent('popup'),page.click('.kitLink')]).then(v=>v[0]);
      assert.equal(kit.url(),origin+'/assembly.html');
      await kit.waitForSelector('#map');
      assert.equal(await kit.evaluate(()=>window.boards.flatMap(b=>b.items).filter(a=>a.fit).length),140);
      await kit.click('[data-page=model]');
      await kit.waitForFunction(()=>!!window.drawModel);
      await kit.close();
      console.log('PASS embedded assembly resources over localhost, lazy geometry');
    }
    await page.locator('#yaw').press('ArrowRight');
    assert.equal(await page.textContent('#yawVal'),'1°');
    await page.selectOption('#pattern','grid');
    assert.equal(await page.getAttribute('#display','data-pattern'),'grid');
    await page.click('#calibration summary');
    assert.equal(await page.textContent('#pulse'),'1506 μs / 1500 μs');
    await page.fill('#panCenter','1300');assert(await page.isDisabled('#saveCal'));
    await page.fill('#panCenter','1500');await page.click('#calibration summary');
    await page.click('#center');
    const downloadLog=page.waitForEvent('download');await page.click('#exportLog');
    const diag=JSON.parse(fs.readFileSync(await (await downloadLog).path(),'utf8'));
    assert.equal(diag.health.disconnects,0);assert.equal(diag.health.min_mV,0);
    assert(Array.isArray(diag.logs)&&!diag.online&&!diag.run_mV&&!JSON.stringify(diag).includes('PRIVATE'));
    await page.locator('#steps select').first().selectOption('2');
    await page.locator('#steps input').first().fill('QA');
    await page.click('#saveSteps');await page.waitForFunction(()=>document.getElementById('toast').textContent.includes('保存本'));
    await page.locator('#steps select').first().selectOption('0');
    await page.locator('#steps input').first().fill('');
    await page.click('#saveSteps');
    await page.setViewportSize({width:390,height:844});await page.waitForSelector('#toast',{state:'hidden'});await shot('lab-mobile');
    await tab('automation');await page.check('#bridge');await page.selectOption('#trigger','1');
    await page.fill('#custom','编译已完成');await page.click('#saveRule');
    await page.waitForFunction(()=>document.querySelector('#saved').textContent==='当前场景');
    assert.equal((await post('clear')).status,409);
    await check('codex');await tab('activity');
    await page.waitForSelector('#events>div');assert.match(await page.textContent('#events'),/编译已完成/);
    assert(!await page.textContent('#events').then(x=>x.includes('QA_PRIVATE')));
    await check('progress');
    await page.waitForFunction(()=>document.getElementById('taskList').textContent.includes('build · 42%'));
    await page.click('#taskList button');
    await page.waitForFunction(()=>!document.querySelector('#taskList>div'));
    await check('notify');
    await page.waitForFunction(()=>document.getElementById('events').textContent.includes('等待确认'));
    const target=spawn(process.execPath,['-e','setTimeout(()=>process.exit(7),1800)'],{windowsHide:true});
    await page.fill('#pid',String(target.pid));await page.click('#watchProcess');
    await page.waitForFunction(()=>document.getElementById('watchProcess').textContent.includes('取消'));
    const other=spawn(process.execPath,['-e','setTimeout(()=>process.exit(7),1700)'],{windowsHide:true});
    await page.fill('#pid',String(other.pid));await page.fill('#watchLabel','并行任务');await page.click('#addWatch');
    await page.waitForFunction(()=>document.querySelectorAll('#taskList>div').length===2);
    await page.waitForFunction(()=>document.getElementById('events').textContent.includes('任务失败'),null,{timeout:14000});
    await page.waitForFunction(()=>document.getElementById('events').textContent.includes('并行任务')&&!document.querySelector('#taskList>div'),null,{timeout:14000});
    await page.click('#startFocus');await page.waitForFunction(()=>document.querySelector('#startFocus').textContent.includes('结束'));
    await page.click('#startFocus');
    await page.setViewportSize({width:1440,height:980});await shot('activity-desktop');
    await page.setViewportSize({width:320,height:700});await shot('activity-small');await tab('assist');await shot('assist-small');
    assert(await page.isDisabled('#share'));assert(await page.isDisabled('#sendQuestion'));
    await page.setViewportSize({width:1440,height:1000});await tab('automation');await shot('automation');
    const waitDownload=page.waitForEvent('download');await page.click('#backup');
    const backup=await waitDownload;const savedPath=await backup.path();
    const config=JSON.parse(fs.readFileSync(savedPath,'utf8'));
    assert(config.config.bridge && config.config.rules[1].text==='编译已完成');
    assert(!Object.keys(config.config).some(k=>/password|token|credential|private|endpoint/.test(k)));
    await page.setInputFiles('#configFile',savedPath);
    await page.waitForFunction(()=>document.querySelector('#saved').textContent==='导入待确认');
    await page.click('#saveConfig');await page.waitForFunction(()=>document.querySelector('#saved').textContent==='当前场景');
    await page.reload();await page.waitForSelector('#service.live');await tab('automation');
    assert(await page.isChecked('#bridge'));await page.selectOption('#trigger','1');
    assert.equal(await page.inputValue('#custom'),'编译已完成');
    await tab('home');await mode('office');await tab('automation');
    assert(!await page.isChecked('#bridge'));await tab('home');await mode('meeting');
    await page.click('[data-tab="lab"]');
    await page.waitForSelector('#workPause:visible');
    assert((await (await desk({op:'read'})).json()).blocked);
    await tab('home');await mode('home');
    await page.setViewportSize({width:1440,height:940});
    console.log('PASS workbench, session protection, offline diagnostics, simulation, checks, rules, privacy, alerts and focus');
    await page.click('#details');
    await shot('device');
    await page.click('[data-api="connect"]');await page.waitForTimeout(300);await check('device');
    await mode('office');await check('office');
    assert(await page.isDisabled('#tts'));
    await mode('meeting');
    await page.setViewportSize({width:810,height:1080});
    await page.waitForSelector('#toast',{state:'hidden'});await shot('tablet');
    await mode('home');await page.click('#tts');
    await page.waitForSelector('#tts[aria-checked="true"]');await check('enabled');
    await page.reload();await page.waitForSelector('#tts[aria-checked="true"]');
    assert(await page.isDisabled('[data-api="test"]'));
    await page.setViewportSize({width:390,height:844});
    await shot('mobile');
    await page.setViewportSize({width:320,height:640});await shot('small');
    if(process.argv.includes('--measure'))await require('./desk_load.cjs')(page,tab,bin);
    await check('dirty');
    await page.waitForSelector('#banner:not([hidden])');
    assert(await page.isDisabled('[data-api="meeting"]'));
    assert.equal((await api('mute',{...auth,Origin:origin},'POST')).status,409);
    await check('reopen');await page.waitForSelector('#banner[hidden]',{state:'attached'});
    assert(await page.isEnabled('#tts'));
    await check('hide');
    await page.click('[data-api="local"]');await page.waitForTimeout(420);await check('back');
    await check('revoke');await page.waitForSelector('#banner:not([hidden])');
    await assert.rejects(api('state',auth));
    assert(await page.isDisabled('#tts'));
    assert.deepEqual(errors,[]);
    console.log('PASS web entry, native navigation, three modes, synchronized speaker, reload, edit protection, revocation, 4 widths');
  }finally{await browser.close();}
}
(async()=>{
  try {await run();}
  finally{fixture.stdin.end('exit\n');assert.equal(await done,0);}
})().catch(e=>{console.error(e.stack.replace(/#[0-9a-f]{64}/g,'#hidden'));process.exitCode=1;});
