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
    page.on('pageerror',e=>errors.push(e.message));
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
    await shot('desktop');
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
})().catch(e=>{console.error(e.message.replace(/#[0-9a-f]{64}/g,'#hidden'));process.exitCode=1;});
