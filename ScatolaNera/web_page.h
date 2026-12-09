// web_page.h - pagina servita dall'hotspot della Scatola Nera (http://192.168.4.1)
// Tutto in un file, nessuna risorsa esterna: il telefono non ha internet mentre e' collegato.
#pragma once

static const char WEB_PAGE[] = R"HTML(<!doctype html>
<html lang="it"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Scatola Nera</title>
<style>
:root{--bg:#0b0b0d;--card:#16161a;--line:#2a2a31;--text:#ece9e2;--dim:#8f8b82;--acc:#ffb547;--ok:#5dd39e;--bad:#ff6b59;--wifi:#9d8cff}
*{box-sizing:border-box}body{margin:0;background:var(--bg);color:var(--text);font:16px/1.5 system-ui,-apple-system,sans-serif}
.w{max-width:520px;margin:0 auto;padding:1.4rem 1rem 3rem}h1{font-size:1.5rem;margin:.2rem 0}
.v{color:var(--dim);font-size:.9rem}.c{background:var(--card);border:1px solid var(--line);border-radius:16px;padding:1rem 1.1rem;margin:1rem 0}
h2{font-size:1.05rem;margin:0 0 .5rem}label{display:block;color:var(--dim);font-size:.85rem;margin:.6rem 0 .2rem}
input,select{width:100%;padding:.7rem;border-radius:10px;border:1px solid var(--line);background:#0f0f12;color:var(--text);font-size:1rem}
button{font:600 1rem system-ui;padding:.7rem 1.1rem;border-radius:12px;border:0;background:var(--acc);color:#1b1305;cursor:pointer;margin-top:.8rem}
button.s{background:#2a2a31;color:var(--text)}button:disabled{opacity:.5}
.ok{color:var(--ok)}.bad{color:var(--bad)}.dim{color:var(--dim);font-size:.9rem}
progress{width:100%;height:12px;margin-top:.6rem;accent-color:var(--acc)}
</style></head><body><div class="w">
<h1>Scatola Nera</h1><div class="v">firmware <b id="ver">?</b> · hotspot <span id="ap"></span></div>

<div class="c"><h2>Rete di casa</h2>
<div id="st" class="dim">...</div>
<label>Rete</label><select id="nets"><option value="">cerco le reti...</option></select>
<label>Nome (se non e' in elenco)</label><input id="ssid" autocomplete="off" autocapitalize="off">
<label>Password</label><input id="pass" type="password" autocomplete="off">
<button id="save">Salva e collega</button> <button class="s" id="rescan">Cerca di nuovo</button>
<p class="dim">Serve solo per gli aggiornamenti: la Scatola Nera si collega solo in questa modalita'.</p></div>

<div class="c"><h2>Aggiornamenti</h2>
<div id="ota" class="dim">...</div><progress id="pr" max="100" value="0" hidden></progress>
<button id="check">Controlla</button> <button id="inst" hidden>Installa</button></div>

<div class="c"><h2>Carica un firmware (.bin)</h2>
<p class="dim">Senza internet: il file <b>blackbox-app.bin</b> di una release.</p>
<input type="file" id="file" accept=".bin"><button class="s" id="up">Carica</button>
<div id="upst" class="dim"></div></div>
</div><script>
const $=id=>document.getElementById(id);
let busyScan=false;
async function j(u,o){const r=await fetch(u,o);return r.json()}
function post(u,d){return j(u,{method:'POST',body:d?new URLSearchParams(d):undefined})}
async function scan(){
 if(busyScan)return;busyScan=true;
 for(let i=0;i<20;i++){const r=await j('/api/scan').catch(()=>({busy:true}));
  if(!r.busy){const s=$('nets');s.innerHTML='<option value="">— scegli —</option>';
   const seen={};r.nets.sort((a,b)=>b.rssi-a.rssi).forEach(n=>{if(seen[n.ssid])return;seen[n.ssid]=1;
    const o=document.createElement('option');o.value=n.ssid;o.textContent=n.ssid+' ('+n.rssi+' dBm'+(n.open?', aperta':'')+')';s.appendChild(o)});
   break}
  await new Promise(r=>setTimeout(r,1500))}
 busyScan=false}
const STA={none:'nessuna rete salvata',connecting:'mi collego a ',connected:'collegata a ',failed:'collegamento non riuscito a '};
const OTA={idle:'premi Controlla',checking:'controllo su GitHub...',up_to_date:'firmware aggiornato',available:'disponibile la versione ',
 downloading:'scarico e installo... non spegnere',done:'installato: riavvio...',error:'errore: '};
async function status(){
 try{const s=await j('/api/status');$('ver').textContent=s.version;$('ap').textContent=s.ap;
  let t=STA[s.sta]+(s.sta=='none'?'':s.ssid);if(s.sta=='connected')t+=' · '+s.ip+' · '+s.rssi+' dBm';
  $('st').textContent=t;$('st').className=s.sta=='connected'?'ok':s.sta=='failed'?'bad':'dim';
  let o=OTA[s.ota];if(s.ota=='available')o+=s.latest;if(s.ota=='error')o+=s.error;
  $('ota').textContent=o;$('ota').className=s.ota=='error'?'bad':s.ota=='available'||s.ota=='done'?'ok':'dim';
  $('inst').hidden=s.ota!='available';$('pr').hidden=s.ota!='downloading';$('pr').value=s.progress;
  $('check').disabled=s.sta!='connected'||s.ota=='checking'||s.ota=='downloading';
 }catch(e){$('st').textContent='Scatola Nera non raggiungibile (riavvio?)'}}
$('nets').onchange=e=>{if(e.target.value)$('ssid').value=e.target.value};
$('rescan').onclick=scan;
$('save').onclick=async()=>{const ssid=$('ssid').value.trim();if(!ssid)return alert('Scegli una rete');
 await post('/api/wifi',{ssid,pass:$('pass').value});$('pass').value='';status()};
$('check').onclick=()=>post('/api/check').then(status);
$('inst').onclick=()=>{if(confirm('Installare la nuova versione? La Scatola Nera si riavvia.'))post('/api/install').then(status)};
$('up').onclick=()=>{const f=$('file').files[0];if(!f)return;const fd=new FormData();fd.append('fw',f,f.name);
 const x=new XMLHttpRequest();x.open('POST','/update');
 x.upload.onprogress=e=>{if(e.lengthComputable)$('upst').textContent='invio '+Math.round(e.loaded*100/e.total)+'%'};
 x.onload=()=>{$('upst').textContent=x.status==200?'installato: riavvio...':'errore: '+x.responseText};
 x.onerror=()=>{$('upst').textContent='invio non riuscito'};x.send(fd)};
status();setInterval(status,2000);scan();
</script></body></html>)HTML";
