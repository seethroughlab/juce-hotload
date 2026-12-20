namespace hotload {

// The controls page: a transport bar, a browser of what to play, the notes going in and the chain. It polls /state
// and sends typed commands to /command, so everything on it is also a command.
extern const char* const kPanelPage;
const char* const kPanelPage = R"PAGE(<!doctype html>
<html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width">
<title>juce-hotload</title><style>
:root{--bg:#1c1d20;--bar:#26282c;--side:#222327;--panel:#202125;--box:#2a2c31;--well:#15161a;--line:#3a3d42;--edge:#111214;
--ink:#e6e7e9;--dim:#a3a7ad;--mine:#ffd43b;--live:#ff8a5c;--ok:#6cc07a;--bad:#e5604d;--sel:#3a3d42}
*{box-sizing:border-box;min-width:0}
html,body{height:100%}
body{margin:0;background:var(--bg);color:var(--ink);font:13px/1.35 -apple-system,"Helvetica Neue",Arial,sans-serif;display:grid;grid-template-rows:auto 1fr auto;overflow:hidden}
button,input,select{font:inherit;color:inherit;background:#2f3236;border:1px solid var(--line);border-radius:4px;min-height:30px;padding:0 10px}
button{cursor:pointer}button:hover{border-color:#6a6f77}button:disabled{opacity:.4;cursor:default}
:focus-visible{outline:2px solid #6aa8ff;outline-offset:1px}
.on{background:var(--mine);color:#141414;border-color:var(--mine)}
.dim{color:var(--dim)}.mono{font-family:ui-monospace,"SF Mono",Menlo,monospace;font-variant-numeric:tabular-nums}
.cap{font-size:11px;text-transform:uppercase;letter-spacing:.06em;color:var(--dim)}
header{display:flex;align-items:center;gap:14px;padding:10px 14px;background:var(--bar);border-bottom:1px solid var(--edge);flex-wrap:wrap}
#title{display:flex;flex-direction:column;min-width:170px}#name{font-weight:700;font-size:15px;margin:0}#info{font-size:12px}
#transport{flex:1;display:flex;justify-content:center;align-items:center;gap:6px;flex-wrap:wrap}
.well{display:flex;align-items:center;height:30px;background:var(--well);border:1px solid var(--line);border-radius:4px}
.well>.cap{padding:0 8px}.well button{border:0;border-left:1px solid var(--line);border-radius:0;background:none;min-height:28px;width:28px;padding:0}
#bpm{width:76px;-moz-appearance:textfield;border:0;background:none;min-height:28px;padding:0 6px;font-size:14px}
#bpm::-webkit-inner-spin-button,#bpm::-webkit-outer-spin-button{-webkit-appearance:none;margin:0}
#pos{padding:0 12px;font-size:14px;min-width:96px;text-align:center}#tr{width:38px;text-align:center;font-size:14px}
#pause{width:40px;padding:0;display:flex;align-items:center;justify-content:center}#right{display:flex;gap:6px;align-items:center}
.split{display:flex;min-height:0}
aside{width:290px;flex:none;display:flex;flex-direction:column;background:var(--side);border-right:1px solid var(--edge)}
#q{width:100%;background:var(--well)}
#browse{display:flex;flex:1;min-height:0}
#cats{width:128px;flex:none;border-right:1px solid #2f3236;overflow:auto;padding:2px 0}
#cats button,#items button{display:flex;width:100%;border:0;border-radius:0;background:none;min-height:28px;padding:0 10px;align-items:center;gap:6px;text-align:left}
#cats button.sel,#items button.sel{background:var(--sel);font-weight:600}
#cats button.genre{padding-left:22px;font-size:12px;min-height:24px;color:var(--dim)}#cats button.genre.sel{color:var(--ink)}
#cats .n{margin-left:auto;color:#8f949a;font-weight:400;font-size:12px}
#list{flex:1;display:flex;flex-direction:column;min-height:0}#items{flex:1;overflow:auto}
#items .ic{width:12px;flex:none;color:#8f949a;font-size:11px}#items .sel .ic{color:var(--mine)}
#items .nm{flex:1;overflow:hidden;text-overflow:ellipsis;white-space:nowrap}#items .g{color:#8f949a;font-size:11px}
#items .bpm{color:#8f949a;font-size:11px}
.listhead{display:flex;justify-content:space-between;padding:6px 10px;border-bottom:1px solid #2f3236}
#channels{display:flex;flex-wrap:wrap;gap:4px;padding:8px 10px;border-top:1px solid #2f3236}#channels:empty{display:none}
#channels button{min-height:24px;padding:0 8px;font-size:12px}
.foot{padding:10px;border-top:1px solid #2f3236;display:flex;flex-direction:column;gap:6px}.foot div{display:flex;gap:6px}.foot button{flex:1}
main{flex:1;display:flex;flex-direction:column;min-height:0}
#notes{flex:1;display:flex;flex-direction:column;padding:10px 14px;min-height:150px;border-bottom:1px solid var(--edge)}
.head{display:flex;justify-content:space-between;gap:10px;margin-bottom:6px}
canvas{flex:1;min-height:0;width:100%;display:block;background:#18191c;border:1px solid #2f3236;border-radius:4px}
#pads{display:flex;gap:4px;align-items:center;flex-wrap:wrap;margin-top:8px}#pads button{min-height:28px;padding:0 10px;font-size:12px}
#chainbox{flex:none;padding:10px 14px 12px;background:var(--panel)}
#chain{display:flex;gap:6px;align-items:stretch;overflow-x:auto;padding-bottom:2px;min-height:176px}
.dev{width:156px;flex:none;display:flex;flex-direction:column;border-radius:4px;overflow:hidden;background:var(--box);border:1px solid var(--line)}
.dev.mine{border-color:var(--mine);width:196px}.dev.off{opacity:.6}
.dh{display:flex;align-items:center;gap:8px;min-height:28px;padding:0 8px;background:#34373c}
.mine .dh{background:var(--mine);color:#141414}
.dh b{flex:1;overflow:hidden;text-overflow:ellipsis;white-space:nowrap}
.dot{width:12px;height:12px;min-height:0;padding:0;border-radius:50%;border:1px solid #141414;background:var(--ok);flex:none}
.dot.x{background:#6b6f76}.dot.bad{background:var(--bad)}
.db{flex:1;padding:8px 10px;display:flex;flex-direction:column;gap:5px}.db small{font-size:12px}
.cpu{margin-top:auto;display:flex;align-items:center;gap:6px;font-size:11px;color:var(--dim)}
.cpu i{flex:1;height:4px;border-radius:2px;background:var(--well);overflow:hidden}.cpu i span{display:block;height:4px;background:#7fb2e5}
.row{display:flex;gap:4px}.row button{flex:1;min-height:26px;padding:0 6px;font-size:12px}
.add{width:118px;flex:none;border:1px dashed #4a4e55;background:none;color:var(--dim)}
.out{width:130px;flex:none;margin-left:auto;position:sticky;right:0;box-shadow:-8px 0 8px var(--panel);display:flex;flex-direction:column;gap:4px;padding:10px;border-radius:4px;background:var(--box);border:1px solid var(--line)}
#meter{flex:1;display:flex;justify-content:center;align-items:flex-end;gap:4px;padding-top:6px}
#meter i{width:12px;height:100%;background:var(--well);border-radius:2px;display:flex;align-items:flex-end}#meter span{display:block;width:100%;background:var(--ok);border-radius:2px}
footer{display:flex;justify-content:space-between;gap:12px;align-items:center;min-height:28px;padding:4px 14px;background:var(--bar);border-top:1px solid var(--edge);font-size:12px}
#say{white-space:pre-line}
dialog{background:var(--side);color:var(--ink);border:1px solid var(--line);border-radius:8px;width:min(560px,92vw);padding:16px}
dialog::backdrop{background:#0008}#found{max-height:50vh;overflow:auto;margin-top:10px;display:grid;gap:4px}#found button{text-align:left}
</style></head><body>
<header><div id="title"><h1 id="name">Waiting for the plugin</h1><span class="dim" id="info"></span></div>
<div id="transport">
<button id="pause" aria-label="Pause"></button>
<label class="well"><span class="cap">Tempo</span><input id="bpm" class="mono" type="number" min="20" max="400" aria-label="Tempo"></label>
<button id="auto" title="Each pattern and file plays at its own tempo">Own tempo</button>
<span class="well"><span id="pos" class="mono" aria-label="Bar and beat">1 . 1</span></span>
<span class="well" id="trbox"><span class="cap">Transpose</span><button id="down" aria-label="Transpose down a semitone">−</button><output id="tr" class="mono" aria-live="polite">0</output><button id="up" aria-label="Transpose up a semitone">+</button></span>
<button id="vary" title="Drum grooves: each repeat a little different">Vary</button>
<button id="silent" title="No pattern: only what you play">No pattern</button></div>
<div id="right"><label class="cap" for="midi">MIDI in</label><select id="midi"></select>
<button id="save" title="Keeps the last five minutes of what you heard">Save last 5 min</button><button id="folder">Recordings</button></div></header>
<div class="split">
<aside id="drop"><div style="padding:10px"><input id="q" type="search" placeholder="Search patterns and MIDI files" aria-label="Search patterns and MIDI files"></div>
<div id="browse"><nav id="cats" aria-label="Folders"></nav>
<div id="list"><div class="listhead cap"><span>Name</span><span>BPM</span></div><div id="items" role="list"></div><div id="channels"></div></div></div>
<div class="foot"><span class="dim" id="hint"></span><div><button id="open">Add MIDI files…</button><button id="lib">Show in Finder</button></div>
<input id="file" type="file" accept=".mid,.midi" multiple hidden></div></aside>
<main><section id="notes" aria-label="Notes going in"><div class="head"><b id="what"></b><span class="dim">Notes going in · last 8 s</span></div>
<canvas id="roll" aria-label="Notes of the last eight seconds"></canvas><div id="pads"><span class="dim" id="padname"></span></div></section>
<section id="chainbox" aria-label="Chain"><div class="head"><b>Chain</b><span class="dim">Effects play left to right</span></div><div id="chain"></div></section></main></div>
<footer><span id="say" role="status"></span><span class="dim" id="stats"></span></footer>
<dialog id="pick"><label for="pq" id="pwhat"></label><br><input id="pq" placeholder="Search" style="width:100%;margin-top:8px"><div id="found"></div>
<div style="margin-top:10px"><button id="close">Cancel</button></div></dialog>
)PAGE" R"PAGE(<script>{
const $=i=>document.getElementById(i),el=(t,p={},...k)=>{const e=Object.assign(document.createElement(t),p);e.append(...k);return e};
const T=location.hash.slice(1),get=u=>fetch(u,{headers:{'X-Hotload':T}}),post=(u,b)=>fetch(u,{method:'POST',headers:{'X-Hotload':T},body:b}).catch(()=>{});
const cmd=c=>post('/command',c);
let S={},notes=[],last=-1,drawn='',plugins=null,lost=false;
const DR={36:'kick',38:'snare',39:'clap',42:'hat',46:'open hat',45:'tom',49:'crash',51:'ride'};
const NN=['C','C♯','D','E♭','E','F','F♯','G','A♭','A','B♭','B'],nn=k=>NN[k%12]+(Math.floor(k/12)-1);
const KEYS=[48,55,60,62,64,65,67,69,71,72];
const label=(x,l)=>{x.setAttribute('aria-label',l);return x};
const b=(t,c,l)=>{const x=el('button',{textContent:t,onclick:()=>cmd(c)});return l?label(x,l):x};
const dot=(cls,l,fn)=>label(el('button',{className:'dot'+cls,title:l,onclick:fn||null}),l);
const isDrums=()=>!!(S.plugin?.drums||(S.plugin&&!S.plugin.instrument&&!S.instrument));
const PLAY='<svg width="14" height="14" viewBox="0 0 14 14" aria-hidden="true"><path d="M3 2l9 5-9 5z" fill="currentColor"/></svg>';
const PAUSE='<svg width="14" height="14" viewBox="0 0 14 14" aria-hidden="true"><rect x="2" y="2" width="3.5" height="10" fill="currentColor"/><rect x="8.5" y="2" width="3.5" height="10" fill="currentColor"/></svg>';

// The transport bar.
$('pause').title='Space does the same';$('pause').onclick=()=>cmd(S.paused?'play':'pause');
addEventListener('keydown',e=>{if(e.code!=='Space'||e.repeat||$('pick').open||e.target.matches('input,select,button:focus-visible'))return;e.preventDefault();$('pause').click()});
$('save').onclick=()=>cmd('save');$('folder').onclick=()=>cmd('recordings');
$('auto').onclick=()=>cmd('tempo auto');$('vary').onclick=()=>cmd('vary');$('silent').onclick=()=>cmd('groove none');
$('bpm').onchange=e=>cmd('tempo '+e.target.value);
$('down').onclick=()=>cmd('transpose '+Math.max(-24,(S.transpose||0)-1));$('up').onclick=()=>cmd('transpose '+Math.min(24,(S.transpose||0)+1));
$('midi').onchange=e=>cmd('midi '+e.target.value);
let pk=null;function transport(){
 const p=!!S.paused;if(p!==pk){pk=p;$('pause').innerHTML=p?PLAY:PAUSE;label($('pause'),p?'Play':'Pause');$('pause').classList.toggle('on',!p)}
 if(document.activeElement!==$('bpm')&&S.tempo)$('bpm').value=(+S.tempo).toFixed(2);
 const per=S.beats_per_bar||4,bt=S.beats||0;$('pos').textContent=S.tempo?`${Math.floor(bt/per)+1} . ${Math.floor(bt%per)+1} . ${Math.floor(bt%1*4)+1}`:'–';
 $('auto').classList.toggle('on',!!S.auto_tempo);$('vary').classList.toggle('on',!!S.vary);$('silent').classList.toggle('on',S.pattern==='none');
 const t=S.transpose||0;$('tr').textContent=t>0?'+'+t:t<0?'−'+(-t):'0';$('down').disabled=$('up').disabled=!S.transposes;
 $('trbox').title=S.transposes?'In semitones, for what is not drums':'Drums are not transposed';
 $('name').textContent=S.plugin?.name||'Waiting for the plugin';const T=S.plugin?S.plugin.name+' in juce-hotload':'juce-hotload';if(document.title!==T)document.title=T;
 $('info').textContent=S.plugin?`${S.plugin.format} ${S.plugin.version||''} · ${S.reloads||0} reload${S.reloads===1?'':'s'}`:'';
 $('stats').textContent=S.plugin?`${S.late||0} late blocks · ${S.device||''}`:'';}
let dk='';function devices(){const d=S.midi||[],k=JSON.stringify(d);if(k===dk)return;dk=k;const on=d.filter(x=>x.on);
 const opts=[el('option',{value:'all',textContent:d.length?'All devices':'None found'}),...d.map((x,i)=>el('option',{value:i+1,textContent:x.name})),el('option',{value:'off',textContent:'None'})];
 $('midi').replaceChildren(...opts);$('midi').value=on.length===d.length?'all':on.length===1?String(d.indexOf(on[0])+1):'off'}

// The browser: folders, the genres in the one chosen, then what is in that genre; a search looks in all of them.
// A genre of '' is all of the folder; '◆' is its built-ins, and '·' its files outside any genre.
let tab='',genre='',bk='';const L=()=>S.library||[];
const groupOf=id=>L().find(g=>g.items.some(x=>x.id===id))?.name;
const genreOf=x=>x.genre||(x.builtin?'◆':'·'),genreName=k=>k==='◆'?'Built in':k==='·'?'Other':k;
function genres(g){const k=[...new Set(g.items.map(genreOf))];if(!g.items.some(x=>x.genre))return[];
 return k.sort((a,b)=>(a==='◆'?-1:b==='◆'?1:a==='·'?1:b==='·'?-1:a.localeCompare(b)))}
function browser(){
 if(!L().length)return;
 if(!tab){const g=groupOf(S.playing);if(g){tab=g;const x=L().find(G=>G.name===g).items.find(x=>x.id===S.playing);genre=x?.genre||''}
  else if(S.plugin)tab=isDrums()?'Drums':'Chords';else return}
 const q=$('q').value.trim().toLowerCase(),k=JSON.stringify([L(),tab,genre,S.playing,q]);if(k===bk)return;bk=k;
 const G=L().find(g=>g.name===tab)||L()[0],gs=genres(G);if(genre&&!gs.includes(genre))genre='';
 const playing=list=>list.some(i=>i.id===S.playing)?el('span',{textContent:'▶ ',style:'color:var(--mine);font-size:10px'}):'';
 $('cats').replaceChildren(...L().flatMap(g=>{const on=g.name===tab&&!q;
  const x=el('button',{className:on&&!genre?'sel':'',onclick:()=>{tab=g.name;genre='';$('q').value='';bk=''}},
   playing(g.items),g.name,el('span',{className:'n',textContent:g.items.length}));
  if(on)x.setAttribute('aria-current','true');x.setAttribute('aria-expanded',String(on&&gs.length>0));
  if(!on||!gs.length)return[x];
  return[x,...gs.map(n=>{const its=g.items.filter(i=>genreOf(i)===n);
   const b=el('button',{className:'genre'+(n===genre?' sel':''),onclick:()=>{genre=n;bk=''}},playing(its),genreName(n),el('span',{className:'n',textContent:its.length}));
   if(n===genre)b.setAttribute('aria-current','true');return b})]}));
 const list=q?L().flatMap(g=>g.items.filter(x=>x.name.toLowerCase().includes(q)||(x.about||'').toLowerCase().includes(q)||(x.genre||'').toLowerCase().includes(q))
   .map(x=>({...x,where:g.name+(x.genre?' · '+x.genre:'')})))
  :G.items.filter(x=>!genre||genreOf(x)===genre).map(x=>({...x,where:!genre&&x.genre?x.genre:''}));
 $('items').replaceChildren(...(list.length?list.map(x=>{const on=x.id===S.playing;
  const r=el('button',{className:on?'sel':'',title:x.about||x.name,onclick:()=>cmd(x.builtin?'groove '+x.id:'load '+x.id)},
   el('span',{className:'ic',textContent:on?'▶':x.builtin?'◆':'♪'}),el('span',{className:'nm',textContent:x.name}),
   ...(x.where?[el('span',{className:'g',textContent:x.where})]:[]),el('span',{className:'bpm mono',textContent:x.tempo||''}));
  r.setAttribute('role','listitem');return r}):[el('p',{className:'dim',style:'padding:0 10px',textContent:q?'Nothing matches.':'No MIDI files in '+G.name+' yet: add some, or drop them here.'})]));
 const into=dropInto();
 $('hint').textContent='◆ built in · ♪ MIDI file. Files dropped here go in '+(into||'the MIDI folder')+'.'}
// Where a dropped file goes: the folder chosen, and its genre when one is.
function dropInto(){if(!tab||$('q').value||tab==='Checks'||tab==='Unsorted')return'';return tab+(genre&&genre!=='◆'&&genre!=='·'?'/'+genre:'')}
$('q').oninput=()=>{bk=''};$('lib').onclick=()=>cmd('library');
let ck='';function channels(){const g=S.song||{},k=JSON.stringify(g);if(k===ck)return;ck=k;
 $('channels').replaceChildren(...(g.channels?.length>1?[el('span',{className:'cap',style:'width:100%',textContent:'Channels of '+g.name}),
  ...[0,...g.channels].map(c=>el('button',{textContent:c?c+(c===10?' drums':''):'All',className:c===g.channel?'on':'',onclick:()=>cmd('channel '+(c||'all'))}))]:[]))}
async function send(list){const into=dropInto()?'&group='+encodeURIComponent(dropInto()):'';
 for(const f of list){const r=await fetch('/midi?name='+encodeURIComponent(f.name)+into,{method:'POST',headers:{'X-Hotload':T,'Content-Type':'audio/midi'},body:f}).catch(()=>null);
 if(!r?.ok){note=f.name+' was not loaded: '+(r?await r.text()||'it is too big':'juce-hotload did not answer');noteT=performance.now()}}}
let note='',noteT=-1e9;
$('open').onclick=()=>$('file').click();$('file').onchange=async e=>{await send([...e.target.files]);e.target.value=''};
addEventListener('dragover',e=>e.preventDefault());addEventListener('drop',e=>{e.preventDefault();send([...e.dataTransfer.files])});
)PAGE" R"PAGE(
// The notes going in, and pads to play.
let padsFor=null;function pads(){const d=isDrums();if(d===padsFor)return;padsFor=d;$('padname').textContent=d?'Play a drum':'Play a note';
 $('pads').replaceChildren($('padname'),...(d?Object.keys(DR):KEYS).map(k=>el('button',{textContent:d?DR[k]:nn(+k),onpointerdown:()=>post('/note',k),onkeydown:e=>{if(e.key==='Enter'||e.key===' ')post('/note',k)}})))}
function what(){const id=S.playing||'',g=groupOf(id),t=S.transpose||0;
 const name=S.pattern==='none'?'No pattern: only what you play':id.includes('/')?id.split('/').slice(1).join('/'):id;
 $('what').replaceChildren(name,el('span',{className:'dim',style:'font-weight:400',textContent:(g&&S.pattern!=='none'?' · '+g:'')+(S.transposes&&t?` · transposed ${t>0?'+':'−'}${Math.abs(t)}`:'')}))}

// The chain: the notes (or test signal), an instrument, your plugin, the effects, then out.
function cpu(load,id){const p=Math.round((load||0)*100);return el('div',{className:'cpu',id},'CPU',el('i',{},el('span',{style:`width:${Math.min(100,p)}%`})),el('span',{className:'mono',textContent:p+'%'}))}
function dev(head,kind,detail,body,cls=''){return el('div',{className:'dev '+cls},el('div',{className:'dh'},...head),el('div',{className:'db'},el('small',{className:'dim',textContent:kind}),el('small',{textContent:detail}),...body))}
function chain(){
 const c=$('chain'),key=JSON.stringify([S.plugin,S.source,S.playing,S.pattern,S.instrument?.name,S.instrument?.failed,S.effects?.map(e=>[e.name,e.bypassed,e.failed]),S.device]);
 if(key!==drawn){drawn=key;c.replaceChildren();
  const fx=S.plugin&&!S.plugin.instrument&&S.plugin.inputs>0,I=S.instrument,g=groupOf(S.playing),none=S.pattern==='none';
  const live=S.source==='live',ins=fx&&!I?[el('div',{className:'row'},...[['Pulse','pulse'],['Sine','sine'],['Noise','noise'],['Live in','live']].map(([t,v])=>{const x=b(t,'input '+v,v==='live'?"Hear the sound card's input":'Hear '+v);x.disabled=S.source===v;return x}))]:[];
  c.append(dev([el('b',{textContent:fx&&!I?(live?'Live input':'Test signal'):none?'Your playing':(S.source||'')})],fx&&!I?'Into your effect':g&&!none?'Notes · '+g:'Notes',
   fx&&!I?(live?"The sound card's input":(S.source||'')):none?'MIDI devices and pads':'Loops; choose another on the left',ins));
  if(I)c.append(dev([dot(I.failed?' bad':'',I.failed?I.name+' crashed or hung':I.name+' is on'),el('b',{textContent:I.name})],
   'Instrument · '+(I.format||''),I.failed?'Crashed or hung: silent':'Plays into your effect',[cpu(0,'cpu-i'),
   el('div',{className:'row'},b('Open','instrument open','Open '+I.name),el('button',{textContent:'Change',onclick:()=>pick(1)}),b('Remove','instrument off','Remove '+I.name))],I.failed?'off':''));
  else if(fx)c.append(el('button',{className:'add',textContent:'+ Add instrument',onclick:()=>pick(1)}));
  c.append(dev([el('b',{textContent:S.plugin?.name||'No build yet'})],'Your plugin · '+(S.plugin?.format||''),'Reloads on every build',
   [cpu(0,'cpu-p'),el('div',{className:'row'},b('Open windows','w'))],'mine'));
  (S.effects||[]).forEach((e,i)=>{const n=i+1,act=(e.bypassed?'Turn on ':'Bypass ')+e.name;c.append(dev([dot(e.failed?' bad':e.bypassed?' x':'',act,()=>cmd('bypass '+n)),el('b',{textContent:e.name})],
   'Effect '+n+' · '+(e.format||''),e.failed?'Crashed or hung: skipped':e.bypassed?'Bypassed':'On',
   [cpu(0,'cpu-'+n),el('div',{className:'row'},b('Open','open '+n,'Open '+e.name),b(e.bypassed?'Turn on':'Bypass','bypass '+n,act)),
    el('div',{className:'row'},b('◀',`move ${n} ${n-1}`,'Move '+e.name+' earlier'),b('▶',`move ${n} ${n+1}`,'Move '+e.name+' later'),b('✕','remove '+n,'Remove '+e.name))],
   e.bypassed||e.failed?'off':''));const r=c.lastChild.querySelectorAll('.row')[1].children;r[0].disabled=!i;r[1].disabled=n>=S.effects.length});
  const m=el('div',{id:'meter'},el('i',{},el('span',{id:'lvl'})));m.setAttribute('aria-hidden','true');
  c.append(el('button',{className:'add',textContent:'+ Add effect',onclick:()=>pick(0)}),
   el('div',{className:'out'},el('b',{},'Out'),el('small',{className:'dim',textContent:S.device||'Speakers'}),m))}
 const put=(id,load)=>{const x=$(id);if(x)x.replaceWith(cpu(load,id))};
 put('cpu-p',S.load);if(S.instrument)put('cpu-i',S.instrument.load);(S.effects||[]).forEach((e,i)=>put('cpu-'+(i+1),e.load));
 const db=S.level>0?20*Math.log10(S.level):-60,h=Math.max(0,Math.min(100,(db+60)/60*100));
 if($('lvl')){$('lvl').style.height=h+'%';$('lvl').style.background=db>-0.5?'var(--bad)':db>-6?'var(--mine)':'var(--ok)'}}
let front=0;async function pick(f){front=f;$('pwhat').textContent=f?'Choose an installed instrument to play into your effect':'Add an installed effect';$('pick').showModal();$('pq').value='';$('pq').focus();{const j=await(await get('/plugins')).json();plugins=j.plugins||j}found()}
function found(){const q=$('pq').value.toLowerCase();$('found').replaceChildren(...plugins.filter(p=>(!p.kind||p.kind=='unknown'||p.kind==(front?'instrument':'effect'))&&p.name.toLowerCase().includes(q)).map(p=>
 el('button',{onclick:()=>{cmd(front?'instrument '+p.path:`add ${(S.effects?.length||0)+1} ${p.path}`);$('pick').close()}},p.name+' ',el('small',{className:'dim',textContent:p.format}))))}
$('pq').oninput=()=>plugins&&found();$('close').onclick=()=>$('pick').close();

async function poll(){
 try{const r=await get('/state');S=await r.json();if(lost){last=-1;lost=false;drawn='';bk='';dk='';pk=null}
  const t=performance.now();if(last<0)last=S.notes?.at(-1)?.[0]||0;for(const n of S.notes||[])if(n[0]>last){last=n[0];notes.push({t,key:n[1],v:n[2],live:n[3]})}
  $('say').textContent=performance.now()-noteT<8000?note:S.message||'';transport();devices();browser();channels();pads();what();chain();
 }catch{if(!lost){lost=true;$('say').textContent='juce-hotload has stopped. Start it again to continue.'}}
 setTimeout(poll,60)}
function draw(){const c=$('roll'),w=c.clientWidth,h=c.clientHeight,d=devicePixelRatio||1;if(c.width!==Math.round(w*d)||c.height!==Math.round(h*d)){c.width=Math.round(w*d);c.height=Math.round(h*d)}
 const g=c.getContext('2d'),now=performance.now(),span=8000;g.setTransform(d,0,0,d,0,0);g.clearRect(0,0,w,h);notes=notes.filter(n=>now-n.t<span);
 const seen=notes.map(n=>n.key),lo=Math.min(...seen),hi=Math.max(...seen);
 const keys=padsFor?[...new Set([...Object.keys(DR).map(Number),...seen])].sort((a,b)=>a-b):seen.length?Array.from({length:hi-lo+1},(_,i)=>lo+i):[];
 const rh=h/Math.max(1,keys.length),lab=padsFor?92:52;g.font='11px -apple-system,Helvetica Neue,Arial';g.textBaseline='middle';
 keys.forEach((k,i)=>{const y=h-(i+1)*rh;if(!padsFor&&[1,3,6,8,10].includes(k%12)){g.fillStyle='#1d1e22';g.fillRect(lab,y,w-lab,rh)}
  g.fillStyle='#26282c';g.fillRect(lab,y+rh-1,w-lab,1);if(rh>=11){g.fillStyle='#a3a7ad';g.fillText(padsFor?`${k} ${DR[k]||''}`:nn(k),8,y+rh/2)}});
 g.fillStyle='#2f3236';g.fillRect(lab-1,0,1,h);
 for(const n of notes){const x=w-8-(now-n.t)/span*(w-lab-8),y=h-(keys.indexOf(n.key)+.5)*rh,s=Math.max(3,Math.min(rh*.8,18)*(.45+.55*n.v));
  g.fillStyle=n.live?'#ff8a5c':'#ffd43b';g.fillRect(x-3,y-s/2,6,s)}
 requestAnimationFrame(draw)}
poll();draw();
}</script></body></html>)PAGE";

}   // namespace hotload
