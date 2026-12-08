/*
 * SPDX-License-Identifier: MIT
 */

#include "web_ui.h"

namespace pb {

const std::string& web_ui_html() {
    static const std::string html = R"PBHTML(<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<meta name="color-scheme" content="light dark">
<title>PrintBridge</title>
<style>
:root{--bg:#f4f4f1;--card:#fff;--ink:#1f2225;--mute:#6b6f73;--line:#e3e3dc;--acc:#18a058;--err:#d03050;--warn:#c98a12;--r:14px}
@media (prefers-color-scheme:dark){:root{--bg:#101014;--card:#18181c;--ink:#e6e6e6;--mute:#9a9ea3;--line:#2c2c31;--acc:#63e2b7;--err:#e88080;--warn:#f2c97d}}
*{box-sizing:border-box}
body{margin:0;background:var(--bg);color:var(--ink);font:16px/1.45 system-ui,-apple-system,"Segoe UI",Roboto,sans-serif}
main{max-width:560px;margin:0 auto;padding:18px 14px 60px}
h1{font-size:22px;margin:4px 0 2px;letter-spacing:-.01em}
.sub{color:var(--mute);font-size:14px;margin:0 0 16px}
.card{background:var(--card);border:1px solid var(--line);border-radius:var(--r);padding:16px;margin:0 0 14px}
.card h2{font-size:15px;margin:0 0 12px;text-transform:uppercase;letter-spacing:.06em;color:var(--mute)}
.status{display:flex;align-items:center;gap:12px}
.dot{width:14px;height:14px;border-radius:50%;background:var(--mute);flex:none}
.dot.ok{background:var(--acc)}.dot.busy{background:var(--warn)}.dot.bad{background:var(--err)}
.big{font-size:20px;font-weight:650}
.small{font-size:13px;color:var(--mute)}
label{display:block;font-size:14px;color:var(--mute);margin:10px 0 4px}
input[type=text],input[type=number],input[type=password],textarea{width:100%;padding:11px 12px;border:1px solid var(--line);border-radius:10px;background:transparent;color:var(--ink);font:inherit}
textarea{min-height:110px;resize:vertical}
.row{display:flex;gap:10px}.row>*{flex:1}
.drop{border:2px dashed var(--line);border-radius:12px;padding:22px;text-align:center;cursor:pointer;color:var(--mute)}
.drop.has{border-style:solid;color:var(--ink)}
.drop input{display:none}
button{appearance:none;border:0;border-radius:10px;padding:12px 16px;font:inherit;font-weight:600;background:var(--acc);color:#fff;cursor:pointer;width:100%;margin-top:12px}
@media (prefers-color-scheme:dark){button{color:#0b0b0d}}
button.ghost{background:transparent;color:var(--ink);border:1px solid var(--line);width:auto;margin:0;padding:6px 10px;font-weight:500;font-size:14px}
button:disabled{opacity:.5;cursor:default}
.check{display:flex;align-items:center;gap:8px;margin-top:12px;font-size:15px}
.bar{height:6px;background:var(--line);border-radius:3px;overflow:hidden;margin-top:10px;display:none}
.bar i{display:block;height:100%;width:0;background:var(--acc);transition:width .15s}
.job{display:flex;align-items:center;gap:10px;padding:10px 0;border-top:1px solid var(--line)}
.job:first-child{border-top:0}
.job .t{flex:1;min-width:0;overflow:hidden;text-overflow:ellipsis;white-space:nowrap}
.steps{list-style:none;padding:0;margin:0}
.steps li{padding:6px 0;display:flex;gap:8px}
.steps li b{width:18px;flex:none}
code{background:var(--line);padding:1px 5px;border-radius:5px;font-size:13px;word-break:break-all}
#toast{position:fixed;left:50%;bottom:18px;transform:translateX(-50%);background:var(--ink);color:var(--bg);padding:10px 16px;border-radius:10px;font-size:14px;opacity:0;transition:opacity .2s;max-width:90%}
#toast.on{opacity:1}#toast.err{background:var(--err);color:#fff}
.hide{display:none}
details summary{cursor:pointer;color:var(--mute);font-size:14px}
</style>
</head>
<body>
<main>
<h1>PrintBridge</h1>
<p class="sub">CardputerZero &rarr; Canon printer</p>

<section id="login" class="card hide">
  <h2>Enter PIN</h2>
  <p class="small">The 6-digit PIN is on the Cardputer's home screen.</p>
  <input id="pin" type="password" inputmode="numeric" autocomplete="one-time-code" maxlength="6" placeholder="000000">
  <button id="loginBtn">Unlock</button>
</section>

<div id="app" class="hide">
<section class="card">
  <div class="status"><div id="dot" class="dot"></div>
    <div><div id="state" class="big">&hellip;</div><div id="reason" class="small"></div></div>
  </div>
</section>

<section id="setupCard" class="card hide">
  <h2>Finish setup</h2>
  <ul class="steps" id="steps"></ul>
  <div id="driverBox" class="hide">
    <label>Canon UFR II / UFRII LT driver for Linux (from canon.com, the <code>linux-UFRII-drv-*.tar.gz</code> file)</label>
    <div class="drop" id="drvDrop"><input type="file" id="drvFile" accept="application/octet-stream,application/gzip,application/x-gzip,application/x-compressed-tar,application/x-tar,application/vnd.debian.binary-package,.gz,.tgz,.deb"><span id="drvName">Tap to choose the driver file</span></div>
    <div class="bar" id="drvBar"><i></i></div>
    <button id="drvBtn" disabled>Upload driver</button>
  </div>
  <p class="small" id="setupHint"></p>
</section>

<section class="card">
  <h2>Print a file</h2>
  <div class="drop" id="drop"><input type="file" id="file" accept=".pdf,.jpg,.jpeg,.png,.gif,.tif,.tiff,.bmp,.txt,.ps"><span id="fname">Tap to choose a PDF, photo or text file</span></div>
  <div class="row">
    <div><label for="copies">Copies</label><input id="copies" type="number" min="1" max="99" value="1"></div>
    <div><label for="pages">Pages</label><input id="pages" type="text" placeholder="All, or 1-3,5"></div>
  </div>
  <label class="check"><input type="checkbox" id="fit" checked> Fit to page</label>
  <div class="bar" id="bar"><i></i></div>
  <button id="printBtn" disabled>Print</button>
</section>

<section class="card">
  <h2>Print a note</h2>
  <textarea id="note" placeholder="Type or paste text..."></textarea>
  <button id="noteBtn">Print note</button>
</section>

<section class="card">
  <h2>Queue</h2>
  <div id="jobs" class="small">No jobs</div>
</section>

<section class="card">
  <h2>Print from any app</h2>
  <p class="small" id="direct">Once setup is done, the printer appears automatically on iPhone/iPad (AirPrint), Android (Default Print Service) and Mac. On Windows, add a printer by address:</p>
  <p><code id="ippUrl">&hellip;</code></p>
  <details><summary>More</summary>
  <p class="small">Printing this way goes straight to CUPS on the Cardputer and works even when the PrintBridge app is closed. This page only works while the app is open.</p>
  <button class="ghost" id="logout">Log out</button>
  </details>
</section>
</div>
</main>
<div id="toast"></div>
<script>
const $=id=>document.getElementById(id);
let lastSeq=-1,toastT;
function toast(msg,err){const t=$('toast');t.textContent=msg;t.className='on'+(err?' err':'');clearTimeout(toastT);toastT=setTimeout(()=>t.className='',3500)}
async function api(path,opts={}){opts.headers=Object.assign({'X-PB':'1'},opts.headers||{});opts.credentials='same-origin';const r=await fetch(path,opts);let j={};try{j=await r.json()}catch(e){}if(r.status===401&&path!=='/api/login'){show(false)}return {status:r.status,body:j}}
function show(authed){$('login').classList.toggle('hide',authed);$('app').classList.toggle('hide',!authed)}
function upload(url,file,bar,done){const x=new XMLHttpRequest();x.open('POST',url);x.setRequestHeader('X-PB','1');x.setRequestHeader('Content-Type','application/octet-stream');
 bar.style.display='block';const fill=bar.firstElementChild;fill.style.width='0';
 x.upload.onprogress=e=>{if(e.lengthComputable)fill.style.width=(e.loaded/e.total*100)+'%'};
 x.onload=()=>{bar.style.display='none';let j={};try{j=JSON.parse(x.responseText)}catch(e){}if(x.status===401)show(false);done(x.status===200&&j.ok,j)};
 x.onerror=()=>{bar.style.display='none';done(false,{error:'Network error'})};x.send(file)}
function esc(s){return String(s).replace(/[&<>"']/g,c=>({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[c]))}
async function refresh(){const r=await api('/api/status');if(r.status!==200)return;show(true);const s=r.body;
 $('state').textContent=s.state;$('reason').textContent=s.reason||(s.setup.usb?(s.setup.usb_name||'Printer connected'):'Printer not detected on USB');
 const d=$('dot');d.className='dot '+(s.state==='Ready'?'ok':s.state==='Printing'?'busy':'bad');
 $('ippUrl').textContent=s.ip?('http://'+s.ip+':631/printers/'+s.queue):'(Cardputer has no network)';
 const st=s.setup;$('setupCard').classList.toggle('hide',st.complete);
 const step=(ok,txt)=>'<li><b>'+(ok?'&#10003;':'&#9675;')+'</b><span>'+txt+'</span></li>';
 $('steps').innerHTML=step(st.cups,'CUPS installed')+step(st.usb,'Printer plugged into USB'+(st.usb_name?' ('+esc(st.usb_name)+')':''))+step(st.driver,'Canon driver installed'+(!st.driver&&st.driver_upload?' (uploaded: '+esc(st.driver_upload)+')':''))+step(st.queue,'Print queue created')+step(st.shared,'Shared on the network');
 $('driverBox').classList.toggle('hide',st.driver);
 $('setupHint').textContent=st.running?'Setup is running on the Cardputer...':(!st.driver&&!st.driver_upload?'Upload the driver, then open Setup on the Cardputer (key 8).':'Open Setup on the Cardputer (key 8) and press Enter.');
 const jobs=s.jobs;$('jobs').innerHTML=jobs.length?jobs.map(j=>'<div class="job"><span class="t">'+esc(j.title)+'<br><span class="small">#'+j.id+' &middot; '+esc(j.rank)+' &middot; '+esc(j.owner)+'</span></span><button class="ghost" data-id="'+j.id+'">Cancel</button></div>').join(''):'No jobs';
 if(lastSeq>=0&&s.event.seq!==lastSeq&&s.event.text)toast(s.event.text,s.event.error);lastSeq=s.event.seq}
$('jobs').addEventListener('click',async e=>{const id=e.target.dataset&&e.target.dataset.id;if(!id)return;e.target.disabled=true;const r=await api('/api/cancel?id='+id,{method:'POST'});if(!r.body.ok)toast(r.body.error||'Cancel failed',true);refresh()});
$('loginBtn').onclick=async()=>{const r=await api('/api/login',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:'pin='+encodeURIComponent($('pin').value)});if(r.body.ok){$('pin').value='';refresh()}else toast(r.body.error||'Login failed',true)};
$('pin').addEventListener('keydown',e=>{if(e.key==='Enter')$('loginBtn').click()});
$('drop').onclick=()=>$('file').click();
$('file').onchange=()=>{const f=$('file').files[0];$('fname').textContent=f?f.name:'Tap to choose a file';$('drop').classList.toggle('has',!!f);$('printBtn').disabled=!f};
$('printBtn').onclick=()=>{const f=$('file').files[0];if(!f)return;const q=new URLSearchParams({name:f.name,copies:$('copies').value||'1',pages:$('pages').value.replace(/\s/g,''),fit:$('fit').checked?'1':'0'});
 $('printBtn').disabled=true;upload('/api/print?'+q,f,$('bar'),(ok,j)=>{$('printBtn').disabled=false;toast(ok?('Sent: job '+j.job):(j.error||'Print failed'),!ok);refresh()})};
$('noteBtn').onclick=async()=>{const t=$('note').value;if(!t.trim())return;$('noteBtn').disabled=true;const r=await api('/api/text?copies=1',{method:'POST',headers:{'Content-Type':'text/plain; charset=utf-8'},body:t});$('noteBtn').disabled=false;if(r.body.ok){toast('Sent: job '+r.body.job);$('note').value=''}else toast(r.body.error||'Print failed',true);refresh()};
$('drvDrop').onclick=()=>$('drvFile').click();
$('drvFile').onchange=()=>{const f=$('drvFile').files[0];$('drvName').textContent=f?f.name:'Tap to choose the driver file';$('drvDrop').classList.toggle('has',!!f);$('drvBtn').disabled=!f};
$('drvBtn').onclick=()=>{const f=$('drvFile').files[0];if(!f)return;$('drvBtn').disabled=true;upload('/api/driver?name='+encodeURIComponent(f.name),f,$('drvBar'),(ok,j)=>{$('drvBtn').disabled=false;toast(ok?j.message:(j.error||'Upload failed'),!ok);refresh()})};
$('logout').onclick=async()=>{await api('/api/logout',{method:'POST'});show(false)};
refresh().then(()=>{if($('app').classList.contains('hide'))show(false)});setInterval(()=>{if(!$('app').classList.contains('hide'))refresh()},3000);
</script>
</body>
</html>
)PBHTML";
    return html;
}

} // namespace pb
