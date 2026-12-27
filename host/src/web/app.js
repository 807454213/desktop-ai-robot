'use strict';
const $ = id => document.getElementById(id);
const buttons = [...document.querySelectorAll('[data-api]')];
const scenes = [...$('scenes').querySelectorAll('button')];
const credentials = location.hash.slice(1);
const storage = 'RobotHost.session';
let token = credentials;
if (credentials) history.replaceState(null, '', '/');
try {
  if (credentials) sessionStorage.setItem(storage, credentials);
  else token = sessionStorage.getItem(storage);
} catch { /* A private tab may not have storage. */ }
let current, pending = false, live = false, toastTimer;
function notify(message) {
  clearTimeout(toastTimer);
  $('toast').textContent = message;
  $('toast').hidden = false;
  toastTimer = setTimeout(() => $('toast').hidden = true, 3300);
}
function dateTime() {
  const now = new Date();
  const h = now.getHours();
  $('date').textContent = now.toLocaleDateString('zh-CN',{month:'long', day:'numeric'}) +
    '  ' + now.toLocaleDateString('zh-CN',{weekday:'long'});
  $('clock').textContent = now.toLocaleTimeString('zh-CN',{hour:'2-digit', minute:'2-digit', hour12:false});
  $('greet').textContent = h < 6 ? '夜深了' : h < 12 ? '早上好' : h < 14 ? '中午好' : h < 18 ? '下午好' : '晚上好';
}
function render() {
  window.dispatchEvent(new Event('robot-state'));
  const s = current;
  const active = !!s && live;
  const home = active && s.mode === 0;
  const connected = active && s.link.startsWith('已连接');
  const blocked = !active || pending || s.editing;
  $('service').textContent = active ? '上位机在线' : '上位机未连接';
  $('service').classList.toggle('live', active);
  $('banner').textContent = !active ? '网页会话已断开，请从 RobotHost 重新打开网页控制台。' :
    s.editing ? '原生控制台正在编辑，请先保存或取消修改，再使用网页控制。' : '';
  $('banner').hidden = !$('banner').textContent;
  for (const b of buttons) b.disabled = !active || pending;
  scenes.forEach((b,i) => {
    b.disabled = blocked;
    b.setAttribute('aria-pressed', String(active && s.mode === i));
  });
  $('tts').disabled = blocked || !home;
  $('tts').setAttribute('aria-checked', String(!!(home && s.tts)));
  document.querySelector('[data-api="test"]').disabled = blocked || !connected || !home || !s.tts;
  document.body.dataset.mode = active ? s.mode : '';
  $('details').classList.toggle('connected', connected);
  $('link').textContent = active ? s.link : '状态未知';
  $('connection').textContent = $('link').textContent;
  $('hint').textContent = !active ? '等待上位机重新连接。' :
    s.mode === 2 ? '会议中，已暂停采集和动作。' :
    s.link === '隐私保护已开启' ? '机身隐私开关已开启。' :
    s.link === '后台服务异常' ? '请检查原生控制台。' :
    !connected ? '连接机器人，开始互动。' :
    s.mode === 1 ? '办公静音中，机身不会外放。' : '机器人已连接，随时可以互动。';
  if (!active) {
    for (const id of ['owner','privacy','questions','voiceInfo','soundInfo','used','limit','calendar','weather','paired']) $(id).textContent = '—';
    $('usage').value = 0;
    return;
  }
  $('soundInfo').textContent = !home ? '当前模式下机身保持静音。' :
    !s.tts ? '开启后允许机器人通过机身外放。' :
    !connected ? '已允许外放，连接设备后可试播。' :
    s.synthesis ? '使用云端合成，试播会消耗请求次数。' : '使用 Windows 本地语音。';
  $('voiceInfo').textContent = '识别 · ' + (s.asr ? '云端' : s.localAsr ? '本地' : '未配置') +
    '　合成 · ' + (s.office ? '停用' : s.synthesis ? '云端' : '本地');
  const valid = s.used !== 4294967295;
  $('used').textContent = valid ? s.used : '异常';
  $('limit').textContent = s.limit;
  $('usage').max = Math.max(s.limit,1);
  $('usage').value = valid ? s.used : 0;
  $('privacy').textContent = s.link === '隐私保护已开启' ? '已开启' : connected ? '未开启' : '状态未知';
  $('owner').textContent = s.owner ? '已登记' : '未登记';
  $('questions').textContent = s.questions ? '已开启' : '已关闭';
  $('paired').textContent = s.paired ? '已配对' : '未配对';
  $('calendar').textContent = s.calendar ? '已配置' : '未配置';
  $('weather').textContent = s.weather ? '已配置' : '未配置';
}
let busy = false, nextAction;
async function request(action = 'state') {
  if (!token) return;
  if (busy) {
    if (!pending && action !== 'state') nextAction = action;
    return;
  }
  busy = true;
  pending = action !== 'state';
  if (pending) render();
  try {
    const r = await fetch('/api/' + action, {
      method: pending ? 'POST' : 'GET', headers: {'X-Robot-Session':token},
      cache:'no-store', credentials:'omit', redirect:'error', signal:AbortSignal.timeout(4200)
    });
    if (r.status === 409 || r.status === 412) {
      notify(r.status === 409 ? '请先结束原生控制台中的编辑' : '当前模式或设备状态不支持该操作');
      return;
    }
    if (!r.ok) throw Error();
    current = await r.json();
    live = true;
    if (pending) {
      if (['native','local','speech','connect'].includes(action)) {
        $('info').close();
        notify('已请求打开原生控制台');
      } else notify(action === 'test' ? '已发送试播请求' : '设置已保存');
    }
  } catch {
    live = false;
  } finally {
    pending = busy = false;
    render();
    const queued = nextAction;
    nextAction = undefined;
    if (queued && live) request(queued);
  }
}
for (const b of buttons) {
  b.disabled = true;
  b.addEventListener('click', () => {
    if (b.getAttribute('aria-pressed') === 'true') return;
    request(b.dataset.api);
  });
}
$('tts').addEventListener('click', () => request(current.tts ? 'mute' : 'enable'));
$('details').addEventListener('click', () => $('info').showModal());
$('dismiss').addEventListener('click', () => $('info').close());
$('info').addEventListener('click', e => { if (e.target === $('info')) $('info').close(); });
dateTime();
setInterval(dateTime, 15000);
if (token) {
  request();
  setInterval(() => {
    if (!document.hidden && (!live || !$('overview').hidden)) request();
  }, 2500);
  document.addEventListener('visibilitychange', () => {if (!document.hidden) request();});
} else render();
