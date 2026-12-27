// Optional web.cjs --measure. Sample only the isolated Win32 host, never the user's instance.
const {execFile}=require('node:child_process');
const run=require('node:util').promisify(execFile);
const path=require('node:path');
const assert=require('node:assert/strict');
module.exports=async function measure(page,tab,bin){
  const capture=async label=>{
    await page.waitForTimeout(2000);
    const {stdout}=await run('powershell.exe',['-NoProfile','-NonInteractive','-Command',`
      $ErrorActionPreference="Stop"
      $p=@(Get-Process -Name WebFixture | Where-Object {$_.Path -eq $env:ROBOT_QA_EXE})
      if ($p.Count -ne 1) {throw 'Expected a single test fixture'}
      $p=$p[0]
      $clock=[Diagnostics.Stopwatch]::StartNew()
      $cpu=$p.TotalProcessorTime.TotalSeconds
      $mem=0
      $threads=0
      for($i=0;$i -lt 20;$i++) {
        Start-Sleep -Milliseconds 1000
        $p.Refresh()
        $mem+=$p.PrivateMemorySize64 / 1MB
        $threads=[Math]::Max($threads,$p.Threads.Count)
      }
      $usage=($p.TotalProcessorTime.TotalSeconds-$cpu)*100/$clock.Elapsed.TotalSeconds/[Environment]::ProcessorCount
      @{seconds=[math]::Round($clock.Elapsed.TotalSeconds,3);cpu=[math]::Round($usage,4);mib=[math]::Round($mem/20,3);maxThreads=$threads} | ConvertTo-Json -Compress
    `],{windowsHide:true,env:{...process.env,ROBOT_QA_EXE:path.join(bin,'WebFixture.exe')}});
    const metrics=JSON.parse(stdout);
    assert(metrics.seconds>=20&&metrics.mib>0&&metrics.maxThreads>0);
    console.log('WebFixture '+label+' '+JSON.stringify(metrics));
  };
  await page.setViewportSize({width:1440,height:940});
  await tab('activity');
  await page.waitForFunction(()=>document.getElementById('startFocus').textContent==='开始专注');
  await capture('idle');
  await tab('automation');
  await page.check('#cpu');
  await page.selectOption('#rest','20');
  await page.fill('#app','RobotHostQASample.exe');
  await page.click('#saveConfig');
  await page.waitForFunction(()=>document.getElementById('saved').textContent==='当前场景');
  await tab('activity');
  await page.fill('#pid',String(process.pid));await page.click('#watchProcess');
  await page.waitForFunction(id=>document.getElementById('taskList').textContent.includes('PID '+id),process.pid);
  await page.click('#startFocus');
  await page.waitForFunction(()=>document.getElementById('startFocus').textContent==='结束专注');
  await capture('active');
  assert((await page.textContent('#taskList')).includes('PID '+process.pid));
  assert(await page.isEnabled('#pid'));
  assert.equal(await page.textContent('#startFocus'),'结束专注');
  await page.click('#watchProcess');
  await page.waitForFunction(()=>!document.getElementById('taskList').childElementCount);
  await page.click('#startFocus');
  await page.waitForFunction(()=>document.getElementById('startFocus').textContent==='开始专注');
  await tab('automation');
  assert(await page.isChecked('#cpu'));
  await page.uncheck('#cpu');
  await page.selectOption('#rest','0');
  await page.fill('#app','');
  await page.click('#saveConfig');
  await page.waitForFunction(()=>document.getElementById('saved').textContent==='当前场景');
  await tab('activity');
  await capture('idle-again');
  await tab('home');
};
