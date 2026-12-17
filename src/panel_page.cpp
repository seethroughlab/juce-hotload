namespace hotload {

extern const char* const kPanelPage;
const char* const kPanelPage = R"PAGE(<!doctype html>
<html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width">
<title>juce-hotload</title><style>
:root{--bg:#d9d9d5;--card:#fff;--ink:#151514;--dim:#5c5c57;--line:#a9a9a3;--mine:#ffe600;--live:#c8321a}
*{box-sizing:border-box;min-width:0}
body{margin:0;background:var(--bg);color:var(--ink);font:16px/1.45 "Helvetica Neue",Arial,sans-serif}
header,section{padding:18px 28px}header{display:flex;gap:24px;align-items:baseline;flex-wrap:wrap}
h1{font-size:30px;line-height:1.05;margin:0}h2{font-size:16px;margin:0 0 10px}
#bar{margin-left:auto;font-variant-numeric:tabular-nums}
button,input{font:inherit;color:inherit;background:var(--card);border:1px solid var(--line);border-radius:4px;min-height:36px;padding:4px 12px}
button{cursor:pointer}button:hover{border-color:var(--ink)}:focus-visible{outline:3px solid #0a58ca;outline-offset:1px}
#chain{display:flex;align-items:stretch;gap:0;overflow-x:auto;padding:4px 2px 12px}
.wire{flex:0 0 22px;align-self:center;height:3px;background:var(--ink)}
.box{flex:1 1 180px;min-width:180px;max-width:240px;background:var(--card);border:1px solid var(--line);border-radius:6px;padding:14px;display:flex;flex-direction:column;gap:8px}
.box b{font-size:17px;line-height:1.15;overflow-wrap:anywhere}.box small,.dim{color:var(--dim);font-size:14px}
.mine{background:var(--mine);border:2px solid var(--ink)}.off{opacity:.62;border-style:dashed}
.row{display:flex;gap:6px;flex-wrap:wrap;margin-top:auto}.row button{padding:2px 9px;font-size:14px}
canvas{display:block;width:100%;height:190px;background:var(--card);border:1px solid var(--line);border-radius:6px}
.bits{display:flex;gap:8px;flex-wrap:wrap;align-items:center;margin-top:10px}
.on{background:var(--ink);color:#fff;border-color:var(--ink)}
#tabs button{padding:4px 14px}#trbox button{min-width:36px;padding:4px 0}.dis{opacity:.45}
#grooves{display:grid;grid-template-columns:repeat(auto-fill,minmax(230px,1fr));gap:6px}
#grooves button{text-align:left;padding:8px 12px}#grooves small{display:block;font-size:13px;opacity:.75}
#say{position:sticky;bottom:0;background:var(--ink);color:#fff;padding:10px 28px;white-space:pre-line;min-height:44px}
dialog{border:2px solid var(--ink);border-radius:8px;width:min(560px,92vw);padding:18px}
#found{max-height:50vh;overflow:auto;margin-top:10px;display:grid;gap:4px}#found button{text-align:left}
</style></head><body>
<header><h1 id="name">Waiting for the plugin</h1><span class="dim" id="info"></span><span id="bar"></span><button id="pause" style="min-width:92px">Pause</button><button id="save">Save that</button><button id="folder">Recordings</button></header>
<section><h2>Chain</h2><div id="chain"></div></section>
<section><h2>Notes going in</h2><canvas id="roll" aria-label="Notes of the last eight seconds"></canvas>
<div class="bits"><span class="dim">MIDI devices</span><span id="devices" class="bits" style="margin:0"></span></div>
<div class="bits" id="pads"><span class="dim" id="padname">Play a drum</span></div></section>
<section id="drop"><h2>What it plays</h2><div class="bits" style="margin:0 0 12px"><label for="bpm">Tempo</label>
<input id="bpm" type="number" min="20" max="400" style="width:90px"><button id="auto">Each one's own</button>
<button id="vary" title="Drum grooves: each repeat a little different">Vary</button>
<span class="bits" style="margin:0" id="trbox"><span class="dim">Transpose</span><button id="down" aria-label="Transpose down a semitone">−</button>
<output id="tr" aria-live="polite" style="min-width:2.5em;text-align:center">0</output><button id="up" aria-label="Transpose up a semitone">+</button></span>
<button id="silent">Nothing (play it yourself)</button></div>
<div id="tabs" class="bits" role="tablist" style="margin:0 0 10px"></div><div id="grooves"></div>
<div class="bits"><button id="open">Add MIDI files</button><input id="file" type="file" accept=".mid,.midi" multiple hidden>
<button id="lib">Show the folder</button><span class="dim" id="hint"></span></div><div class="bits" id="channels"></div></section>
<div id="say" role="status"></div>
<dialog id="pick"><label for="q" id="what"></label><br><input id="q" placeholder="Search" style="width:100%;margin-top:8px"><div id="found"></div>
<div class="bits"><button id="close">Cancel</button></div></dialog>
)PAGE" R"PAGE(<script>{
const $=i=>document.getElementById(i),el=(t,p={},...k)=>{const e=Object.assign(document.createElement(t),p);e.append(...k);return e};
const post=(u,b)=>fetch(u,{method:'POST',headers:{'X-Hotload':'1'},body:b}).catch(()=>{});
const cmd=c=>post('/command',c);
let S={},notes=[],last=-1,drawn='',plugins=null,lost=false;
const DR={36:'kick',38:'snare',39:'clap',42:'hat',46:'open hat',45:'tom',49:'crash',51:'ride'};
const NN=['C','C♯','D','E♭','E','F','F♯','G','A♭','A','B♭','B'];
const KEYS={48:'C3',55:'G3',60:'C4',62:'D4',64:'E4',65:'F4',67:'G4',69:'A4',71:'B4',72:'C5'};
let padsFor=null;function pads(){const d=!!(S.plugin?.drums||(S.plugin&&!S.plugin.instrument&&!S.instrument));if(d===padsFor)return;padsFor=d;
 $('padname').textContent=d?'Play a drum':'Play a note';const m=d?DR:KEYS;
 $('pads').replaceChildren($('padname'),...Object.keys(m).map(k=>el('button',{textContent:m[k],onpointerdown:()=>post('/note',k),onkeydown:e=>{if(e.key==='Enter'||e.key===' ')post('/note',k)}})))}
const wire=()=>el('div',{className:'wire'});
const b=(t,c,l)=>{const x=el('button',{textContent:t,onclick:()=>cmd(c)});x.setAttribute('aria-label',l||t);return x};
function chain(){
 const c=$('chain'),key=JSON.stringify([S.plugin,S.source,S.instrument?.name,S.instrument?.failed,S.effects?.map(e=>[e.name,e.bypassed,e.failed])]);
 if(key===drawn)return;drawn=key;c.replaceChildren();
 const fx=S.plugin&&!S.plugin.instrument&&S.plugin.inputs>0,I=S.instrument;
 c.append(el('div',{className:'box'},el('small',{textContent:fx&&!I?'Test signal':'Notes'}),el('b',{textContent:S.source||''})),wire());
 if(I)c.append(el('div',{className:'box'+(I.failed?' off':'')},el('small',{textContent:I.failed?'Crashed or hung, silent':'Instrument'}),el('b',{textContent:I.name}),
  el('div',{className:'row'},b('Open','instrument open','Open '+I.name),el('button',{textContent:'Change',onclick:()=>pick(1)}),b('Remove','instrument off'))),wire());
 else if(fx)c.append(el('button',{textContent:'+ Add instrument',style:'flex:none;align-self:center;min-height:64px',onclick:()=>pick(1)}),wire());
 c.append(el('div',{className:'box mine'},el('small',{textContent:'Your plugin, reloads on every build',style:'color:inherit'}),el('b',{textContent:S.plugin?.name||'No build yet'}),el('div',{className:'row'},b('Open windows','w'))));
 (S.effects||[]).forEach((e,i)=>{const n=i+1;c.append(wire(),el('div',{className:'box'+(e.bypassed||e.failed?' off':'')},
  el('small',{textContent:e.failed?'Crashed or hung, skipped':e.bypassed?'Bypassed':'Effect '+n}),el('b',{textContent:e.name}),
  el('div',{className:'row'},b('Open','open '+n,'Open '+e.name),b(e.bypassed?'Turn on':'Bypass','bypass '+n),
   ...(i?[b('◀',`move ${n} ${n-1}`,'Move '+e.name+' earlier')]:[]),...(n<S.effects.length?[b('▶',`move ${n} ${n+1}`,'Move '+e.name+' later')]:[]),b('Remove','remove '+n))))});
 c.append(wire(),el('button',{textContent:'+ Add effect',style:'flex:none;align-self:center;min-height:64px',onclick:()=>pick(0)}),wire(),
  el('div',{className:'box',style:'flex:0 0 130px;min-width:0'},el('small',{textContent:'Out'}),el('b',{textContent:S.device||'Speakers'})));
}
let front=0;async function pick(f){front=f;$('what').textContent=f?'Choose an installed instrument to play into your effect':'Add an installed effect';$('pick').showModal();$('q').value='';$('q').focus();if(!plugins)plugins=await(await fetch('/plugins')).json();found()}
function found(){const q=$('q').value.toLowerCase();$('found').replaceChildren(...plugins.filter(p=>p.name.toLowerCase().includes(q)).map(p=>
 el('button',{onclick:()=>{cmd(front?'instrument '+p.path:`add ${(S.effects?.length||0)+1} ${p.path}`);$('pick').close()}},p.name+' ',el('small',{className:'dim',textContent:p.format}))))}
$('q').oninput=()=>plugins&&found();$('close').onclick=()=>$('pick').close();
$('pause').title='Space does the same';$('pause').onclick=()=>cmd(S.paused?'play':'pause');
addEventListener('keydown',e=>{if(e.code!=='Space'||e.repeat||$('pick').open||e.target.matches('input,button:focus-visible'))return;e.preventDefault();$('pause').click()});
$('save').title='Keeps the last five minutes of what you heard';$('save').onclick=()=>cmd('save');$('folder').onclick=()=>cmd('recordings');
$('auto').onclick=()=>cmd('tempo auto');$('vary').onclick=()=>cmd('vary');$('silent').onclick=()=>cmd('groove none');
$('bpm').onchange=e=>cmd('tempo '+e.target.value);
let dk='';function devices(){const d=S.midi||[],k=JSON.stringify(d);if(k===dk)return;dk=k;
 $('devices').replaceChildren(...(d.length?[...d.map((x,i)=>el('button',{textContent:x.name+(x.on?' (on)':''),className:x.on?'on':'',onclick:()=>cmd('midi '+(i+1))})),b('All','midi all'),b('None','midi off')]:['none found; plug one in']))}
let tab='',gk='';const L=()=>S.library||[];
function showTab(t){tab=t;gk=''}
function grooves(){
 if(!tab&&L().length){const p=L().find(g=>g.items.some(x=>x.id===S.playing));tab=p?p.name:S.plugin?.drums?'Drums':'Chords'}
 const k=JSON.stringify([L(),tab,S.playing]);
 if(k!==gk){gk=k;const G=L().find(g=>g.name===tab)||L()[0];
  $('tabs').replaceChildren(...L().map(g=>{const x=el('button',{textContent:g.name,className:g.name===G?.name?'on':'',onclick:()=>showTab(g.name)});x.setAttribute('role','tab');x.setAttribute('aria-selected',g.name===G?.name);
   if(g.items.some(i=>i.id===S.playing))x.append(el('span',{textContent:' ●',title:'Playing from here'}));return x}));
  const items=G?.items||[];
  $('grooves').replaceChildren(...(items.length?items.map(x=>el('button',{className:x.id===S.playing?'on':'',onclick:()=>cmd(x.builtin?'groove '+x.id:'load '+x.id)},x.name,
   el('small',{textContent:x.builtin?[x.tempo?x.tempo+' BPM':'',x.about].filter(Boolean).join(', '):'MIDI file'}))):[el('span',{className:'dim',textContent:'No MIDI files in '+G?.name+' yet: add some, or drop them here.'})]));
  const into=G&&G.name!=='Checks'&&G.name!=='Unsorted'?G.name:'';
  $('hint').textContent='or drop them anywhere in this window: they go in '+(into||'the MIDI folder')+'.'}
 $('vary').classList.toggle('on',!!S.vary);$('silent').classList.toggle('on',S.pattern==='none');
 const t=S.transpose||0;$('tr').textContent=(t>0?'+':'')+t;$('trbox').classList.toggle('dis',!S.transposes);
 $('trbox').title=S.transposes?'In semitones, for what is not drums':'Drums are not transposed'}
$('down').onclick=()=>cmd('transpose '+Math.max(-24,(S.transpose||0)-1));$('up').onclick=()=>cmd('transpose '+Math.min(24,(S.transpose||0)+1));
$('lib').onclick=()=>cmd('library');
async function send(list){for(const f of list){const into=tab&&tab!=='Checks'&&tab!=='Unsorted'?'&group='+encodeURIComponent(tab):'';
 const r=await fetch('/midi?name='+encodeURIComponent(f.name)+into,{method:'POST',headers:{'X-Hotload':'1','Content-Type':'audio/midi'},body:f}).catch(()=>null);
 if(!r?.ok){note=f.name+' was not loaded: '+(r?await r.text()||'it is too big':'juce-hotload did not answer');noteT=performance.now()}}}
let note='',noteT=-1e9,fk='';
$('open').onclick=()=>$('file').click();$('file').onchange=async e=>{await send([...e.target.files]);e.target.value=''};
addEventListener('dragover',e=>e.preventDefault());addEventListener('drop',e=>{e.preventDefault();send([...e.dataTransfer.files])});
function files(){const g=S.song||{},k=JSON.stringify(g);if(k===fk)return;fk=k;
 $('channels').replaceChildren(...(g.channels?.length>1?[el('span',{className:'dim',textContent:'Channels of '+g.name}),...[0,...g.channels].map(c=>el('button',{textContent:c?c+(c===10?' (drums)':''):'All',className:c===g.channel?'on':'',onclick:()=>cmd('channel '+(c||'all'))}))]:[]))}
async function poll(){
 try{const r=await fetch('/state');S=await r.json();if(lost){last=-1;lost=false;drawn=''}
  const t=performance.now();if(last<0)last=S.notes?.at(-1)?.[0]||0;for(const n of S.notes||[])if(n[0]>last){last=n[0];notes.push({t,key:n[1],v:n[2],live:n[3]})}
  $('name').textContent=S.plugin?.name||'Waiting for the plugin';const T=S.plugin?S.plugin.name+' in juce-hotload':'juce-hotload';if(document.title!==T)document.title=T;
  $('pause').textContent=S.paused?'Play':'Pause';$('pause').classList.toggle('on',!!S.paused);
  $('info').textContent=S.plugin?`${S.plugin.format} ${S.plugin.version||''}, ${S.late||0} late blocks, ${S.reloads||0} reloads`:'';
  $('bar').textContent=S.tempo?`${+S.tempo.toFixed(1)} BPM, beat ${Math.floor(S.beats)+1}`:'';
  if(document.activeElement!==$('bpm')&&S.tempo)$('bpm').value=+S.tempo.toFixed(1);
  $('say').textContent=performance.now()-noteT<8000?note:S.message||'';chain();devices();pads();grooves();files();
 }catch{if(!lost){lost=true;$('say').textContent='juce-hotload has stopped. Start play again to continue.'}}
 setTimeout(poll,60)}
function draw(){const c=$('roll'),w=c.clientWidth,h=c.clientHeight,d=devicePixelRatio||1;if(c.width!==Math.round(w*d)||c.height!==Math.round(h*d)){c.width=Math.round(w*d);c.height=Math.round(h*d)}
 const g=c.getContext('2d'),now=performance.now(),span=8000;g.setTransform(d,0,0,d,0,0);g.clearRect(0,0,w,h);
 notes=notes.filter(n=>now-n.t<span);const keys=[...new Set([...(S.plugin?.instrument===false&&!S.instrument||S.song?.name?[]:Object.keys(DR).map(Number)),...notes.map(n=>n.key)])].sort((a,b)=>a-b);
 const rh=h/Math.max(1,keys.length),lab=92;g.font='13px Helvetica Neue,Arial';g.textBaseline='middle';
 keys.forEach((k,i)=>{const y=h-(i+.5)*rh;g.fillStyle='#e6e6e2';g.fillRect(lab,y,w,1);if(rh>=12){g.fillStyle='#5c5c57';g.fillText(`${k} ${padsFor?DR[k]||'':NN[k%12]+(Math.floor(k/12)-1)}`,8,y)}});
 for(const n of notes){const x=w-8-(now-n.t)/span*(w-lab-8),y=h-(keys.indexOf(n.key)+.5)*rh,s=Math.min(rh*.8,20)*(.45+.55*n.v);g.fillStyle=n.live?'#c8321a':'#151514';g.fillRect(x-3,y-s/2,6,s)}
 requestAnimationFrame(draw)}
poll();draw();
}</script></body></html>)PAGE";

}   // namespace hotload
