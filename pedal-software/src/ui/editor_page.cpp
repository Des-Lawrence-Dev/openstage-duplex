// The preset editor page (served by tools/pedal_edit). One self-contained HTML document, no external files.
#include "ui/editor_api.hpp"

namespace pedal {

const char* editorHtml() {
  return R"HTML(<!doctype html>
<html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Pedal preset editor</title>
<style>
:root{--bg:#0c0f13;--panel:#171c23;--panel2:#212832;--line:#343c48;--text:#e8ecf1;--dim:#7d8693;--accent:#26c6be;--red:#ef5350;--amber:#ffc107;--green:#4cd964}
*{box-sizing:border-box}html,body{height:100%}
body{margin:0;background:var(--bg);color:var(--text);font:14px -apple-system,"Inter",system-ui,sans-serif;display:grid;grid-template-rows:auto 1fr auto;grid-template-columns:200px 1fr 320px}
header{grid-column:1/4;display:flex;gap:8px;align-items:center;padding:8px 12px;background:var(--panel);border-bottom:1px solid var(--line);flex-wrap:wrap}
header b{margin-right:8px}
button,select,input,textarea{font:inherit;color:var(--text);background:var(--panel2);border:1px solid var(--line);border-radius:8px;padding:6px 10px}
button{cursor:pointer}button:hover{border-color:var(--accent)}button.primary{background:var(--accent);color:#06201e;border-color:var(--accent);font-weight:600}
button:disabled{opacity:.4;cursor:default}
#list{background:var(--panel);border-right:1px solid var(--line);overflow:auto;padding:8px}
#list div{padding:7px 10px;border-radius:8px;cursor:pointer;color:var(--dim)}#list div:hover{background:var(--panel2)}#list div.cur{background:var(--panel2);color:var(--text);outline:1px solid var(--accent)}
main{position:relative;overflow:auto;min-width:0}
#tabs{position:sticky;top:0;z-index:2;display:flex;gap:6px;padding:8px;background:var(--bg)}
#tabs button.on{border-color:var(--accent);color:var(--accent)}
#graph{display:block}#json{width:calc(100% - 16px);height:calc(100% - 100px);margin:8px;font:12px ui-monospace,Menlo,monospace;white-space:pre}
aside{background:var(--panel);border-left:1px solid var(--line);overflow:auto;padding:12px}
aside h3{margin:0 0 8px;font-size:15px}aside label{display:block;color:var(--dim);font-size:12px;margin:10px 0 3px}
aside input[type=text],aside textarea{width:100%}aside textarea{font:12px ui-monospace,Menlo,monospace;height:90px}
.prm{display:grid;grid-template-columns:1fr 74px;gap:6px;align-items:center}.prm input[type=range]{width:100%;padding:0}
.prm small{grid-column:1/3;color:var(--dim)}
footer{grid-column:1/4;background:var(--panel);border-top:1px solid var(--line);padding:8px 12px;display:flex;gap:18px;flex-wrap:wrap;align-items:center;min-height:42px}
.chip{padding:3px 10px;border-radius:999px;background:var(--panel2);color:var(--dim)}.chip.ok{color:var(--green)}.chip.bad{color:var(--red)}.chip.warn{color:var(--amber)}
.node rect{fill:var(--panel);stroke:var(--line);stroke-width:1.5}.node.sel rect{stroke:var(--accent);stroke-width:3}.node.byp{opacity:.5}.node.src rect{stroke:#4a7a9a}
.node text{fill:var(--text);pointer-events:none}.node .t{fill:var(--dim);font-size:11px}
.edge{fill:none;stroke:#6b7685;stroke-width:2}.edge.sel{stroke:var(--accent);stroke-width:3}.hit{fill:none;stroke:transparent;stroke-width:14;cursor:pointer}
.err{color:var(--red);white-space:pre-wrap}
.pane{padding:8px 14px 40px}.card{background:var(--panel);border:1px solid var(--line);border-radius:12px;padding:12px;margin:0 0 12px;max-width:900px}
.card h4{margin:0 0 8px;display:flex;gap:8px;align-items:center}.card h4 input{flex:1}
.row{display:flex;gap:8px;align-items:center;margin:4px 0;flex-wrap:wrap}.row>span.k{min-width:150px;color:var(--dim)}
.sub{color:var(--dim);font-size:12px;margin:10px 0 2px}.x{padding:2px 8px}
table.ct{border-collapse:collapse;width:100%;max-width:1100px}table.ct th{text-align:left;color:var(--dim);font-weight:400;font-size:12px;padding:4px}
table.ct td{padding:3px 4px;vertical-align:middle}table.ct input[type=text]{width:100%}table.ct select{max-width:150px}
</style></head><body>
<header>
  <b>Preset editor</b> <a href="/companion/index.html" style="color:#ff9f1c;font-size:12px">Companion: browse the 237-model library, drag &amp; drop &rarr;</a>
  <button id="bNew">New</button><button id="bSave" class="primary">Save</button><button id="bUndo">Undo</button>
  <span style="width:12px"></span>
  <select id="addType"></select><button id="bAdd">Add after selection</button>
  <button id="bConn">Connect</button><button id="bDel">Delete selected</button>
  <span style="flex:1"></span><span class="chip" id="fileName">(unsaved)</span>
  <label style="margin:0;color:var(--dim)">Cartridge <select id="prof"></select></label>
</header>
<div id="list"></div>
<main><div id="tabs"><button id="tG" class="on">Graph</button><button id="tS">Scenes</button><button id="tC">Controls</button><button id="tR">Screen</button><button id="tL">Set-lists</button><button id="tJ">JSON</button></div>
  <svg id="graph"></svg><div id="scenes" class="pane" style="display:none"></div><div id="ctrls" class="pane" style="display:none"></div><div id="scr" class="pane" style="display:none"></div><div id="sls" class="pane" style="display:none"></div><textarea id="json" spellcheck="false" style="display:none"></textarea></main>
<aside id="insp"></aside>
<footer><span class="chip" id="vstate">checking...</span><span id="bud"></span><span id="msg" class="err"></span></footer>
<script>
"use strict";
const $=id=>document.getElementById(id);
let P=null,name="",sel=null,selEdge=-1,connect=false,catalog={},dirty=false,hist=[],timer=null,jsonMode=false;
const NW=150,NH=48,GX=200,GY=78,PAD=24;

async function api(path,opt){const r=await fetch(path,opt);const t=await r.text();try{return JSON.parse(t)}catch(e){return {ok:false,error:t}}}
function esc(s){return String(s).replace(/[&<>"]/g,c=>({"&":"&amp;","<":"&lt;",">":"&gt;",'"':"&quot;"}[c]))}

function normalise(p){
  p.edges=p.edges||[];
  if(p.chains){for(const c of p.chains)for(let i=0;i+1<c.length;i++)p.edges.push({from:c[i],to:c[i+1]});delete p.chains}
  p.nodes=p.nodes||[];
  return p;
}
function snapshot(){hist.push(JSON.stringify(P));if(hist.length>60)hist.shift()}
function changed(){dirty=true;$("fileName").textContent=(name||"(unsaved)")+" *";render();scheduleCheck()}
function edit(fn){snapshot();fn();changed()}

// ---- layout: layer = longest path from a source
function layout(){
  const ids=P.nodes.map(n=>n.id),layer={},inE={};
  ids.forEach(i=>{layer[i]=0;inE[i]=[]});
  P.edges.forEach(e=>{if(inE[e.to])inE[e.to].push(e.from)});
  for(let k=0;k<ids.length+1;k++){let moved=false;
    P.edges.forEach(e=>{if(layer[e.from]!==undefined&&layer[e.to]!==undefined&&layer[e.to]<layer[e.from]+1&&layer[e.from]<ids.length){layer[e.to]=layer[e.from]+1;moved=true}});
    if(!moved)break}
  const rows={},pos={};
  ids.forEach(i=>{const l=layer[i];rows[l]=(rows[l]||0);pos[i]={x:PAD+l*GX,y:PAD+rows[l]*GY};rows[l]++});
  return pos;
}
let tab="graph";
function render(){
  if(!P)return;
  if(tab==="scenes")renderScenes();else if(tab==="controls")renderControls();
  if(tab==="screen"){if(L)renderScreen();return}
  if(tab==="setlists"){if(SL)renderSetlist();return}
  if(tab!=="graph"){inspector();if(jsonMode)$("json").value=JSON.stringify(P,null,2);return}
  const pos=layout();let W=400,H=300;
  Object.values(pos).forEach(p=>{W=Math.max(W,p.x+NW+PAD);H=Math.max(H,p.y+NH+PAD)});
  const g=$("graph");g.setAttribute("width",W);g.setAttribute("height",H);
  let s='<defs><marker id="ar" viewBox="0 0 10 10" refX="9" refY="5" markerWidth="7" markerHeight="7" orient="auto"><path d="M0 0L10 5L0 10z" fill="#6b7685"/></marker></defs>';
  P.edges.forEach((e,i)=>{const a=pos[e.from],b=pos[e.to];if(!a||!b)return;
    const x1=a.x+NW,y1=a.y+NH/2,x2=b.x,y2=b.y+NH/2,dx=Math.max(40,Math.abs(x2-x1)/2);
    const d=`M${x1} ${y1}C${x1+dx} ${y1} ${x2-dx} ${y2} ${x2-2} ${y2}`;
    s+=`<g><path class="edge${i===selEdge?" sel":""}" d="${d}" marker-end="url(#ar)"/><path class="hit" d="${d}" data-e="${i}"/>`;
    if(e.gain_db!==undefined)s+=`<text x="${(x1+x2)/2}" y="${(y1+y2)/2-6}" fill="#7d8693" font-size="11" text-anchor="middle">${e.gain_db} dB</text>`;
    s+='</g>'});
  P.nodes.forEach(n=>{const p=pos[n.id];if(!p)return;
    const isSrc=n.type==="input"||n.type==="host_return";
    s+=`<g class="node${n.id===sel?" sel":""}${n.bypass?" byp":""}${isSrc?" src":""}" data-n="${esc(n.id)}" transform="translate(${p.x},${p.y})" style="cursor:pointer"><rect width="${NW}" height="${NH}" rx="10"/>
    <text x="12" y="21" font-weight="600">${esc(n.id)}</text><text class="t" x="12" y="38">${esc(n.type)}${n.stereo?" · stereo":""}${n.bypass?" · bypassed":""}</text></g>`});
  g.innerHTML=s;
  g.querySelectorAll("[data-n]").forEach(el=>el.onclick=ev=>{ev.stopPropagation();clickNode(el.dataset.n)});
  g.querySelectorAll("[data-e]").forEach(el=>el.onclick=ev=>{ev.stopPropagation();sel=null;selEdge=+el.dataset.e;render();inspector()});
  inspector();
  if(jsonMode)$("json").value=JSON.stringify(P,null,2);
  $("bConn").style.borderColor=connect?"var(--accent)":"";
}
function clickNode(id){
  if(connect&&sel&&sel!==id){
    if(!P.edges.some(e=>e.from===sel&&e.to===id))edit(()=>P.edges.push({from:sel,to:id}));
    connect=false;sel=id;render();return}
  sel=id;selEdge=-1;render();
}
$("graph").onclick=()=>{sel=null;selEdge=-1;connect=false;render()};

// ---- inspector
function nodeById(id){return P.nodes.find(n=>n.id===id)}
function inspector(){
  const el=$("insp");
  if(tab==="screen"&&L)return screenInspector();
  if(tab==="setlists"){el.innerHTML="<h3>Set-lists</h3><p style='color:var(--dim)'>An ordered list of presets for a gig. Each song can start on a particular scene and show a label on the screen. Bind next_preset, prev_preset or goto_preset to a footswitch, knob or screen button to move through it.</p>";return}
  if(!P){el.innerHTML="<p style='color:var(--dim)'>Open or create a preset.</p>";return}
  if(selEdge>=0&&P.edges[selEdge]){const e=P.edges[selEdge];
    el.innerHTML=`<h3>Connection</h3><p>${esc(e.from)} → ${esc(e.to)}</p><label>Gain on this connection (dB)</label><input id="eg" type="text" value="${e.gain_db??""}" placeholder="0"><p><button id="ed">Remove connection</button></p>`;
    $("eg").onchange=ev=>edit(()=>{const v=parseFloat(ev.target.value);if(isNaN(v))delete e.gain_db;else e.gain_db=v});
    $("ed").onclick=()=>edit(()=>{P.edges.splice(selEdge,1);selEdge=-1});return}
  const n=sel&&nodeById(sel);
  if(!n){el.innerHTML=`<h3>${esc(P.name||"(unnamed)")}</h3><label>Preset name</label><input id="pn" type="text" value="${esc(P.name||"")}">
    <p style="color:var(--dim)">${P.nodes.length} nodes, ${P.edges.length} connections, ${(P.scenes||[]).length} scenes, ${(P.controls||[]).length} controls.<br>Click a node to edit it. Scenes and Controls have their own tabs.</p>`;
    $("pn").onchange=ev=>edit(()=>{P.name=ev.target.value});return}
  const cat=catalog[n.type]||{params:[]};
  let h=`<h3>${esc(n.id)} <span style="color:var(--dim);font-weight:400">${esc(n.type)}</span></h3>
  <label>Id</label><input id="ni" type="text" value="${esc(n.id)}">
  <label><input id="nb" type="checkbox" ${n.bypass?"checked":""}> Bypassed at load</label>
  <label><input id="ns" type="checkbox" ${n.stereo?"checked":""}> Stereo (left/right pair)</label>`;
  if(cat.params.length)h+="<label>Parameters</label>";
  for(const p of cat.params){const v=(n.params&&n.params[p.name]!==undefined)?n.params[p.name]:p.def;const step=(p.max-p.min)/400;
    h+=`<div class="prm"><span>${esc(p.name)}</span><input type="text" data-pn="${p.name}" value="${+(+v).toFixed(3)}"><input type="range" data-pr="${p.name}" min="${p.min}" max="${p.max}" step="${step}" value="${v}" style="grid-column:1/3"><small>${p.min} … ${p.max}, default ${p.def}</small></div>`}
  h+=`<label>Config (JSON)</label><textarea id="nc" spellcheck="false">${esc(JSON.stringify(n.config||{},null,2))}</textarea><div id="ce" class="err"></div>
  <p><button id="nd">Delete node</button></p>`;
  el.innerHTML=h;
  $("ni").onchange=ev=>rename(n,ev.target.value.trim());
  $("nb").onchange=ev=>edit(()=>{if(ev.target.checked)n.bypass=true;else delete n.bypass});
  $("ns").onchange=ev=>edit(()=>{if(ev.target.checked)n.stereo=true;else delete n.stereo});
  const setP=(k,v)=>{if(isNaN(v))return;n.params=n.params||{};n.params[k]=v};
  el.querySelectorAll("[data-pn]").forEach(i=>i.onchange=ev=>edit(()=>setP(i.dataset.pn,parseFloat(ev.target.value))));
  el.querySelectorAll("[data-pr]").forEach(i=>{i.onpointerdown=snapshot;i.oninput=ev=>{setP(i.dataset.pr,parseFloat(ev.target.value));
    el.querySelector(`[data-pn="${i.dataset.pr}"]`).value=+(+ev.target.value).toFixed(3);dirty=true;scheduleCheck()}});
  $("nc").onchange=ev=>{try{const c=JSON.parse(ev.target.value);edit(()=>{if(Object.keys(c).length)n.config=c;else delete n.config});$("ce").textContent=""}catch(e){$("ce").textContent="Not valid JSON: "+e.message}};
  $("nd").onclick=deleteSel;
}
function rename(n,to){
  if(!to||to===n.id||to.includes(".")){if(to&&to.includes("."))$("msg").textContent="Node ids cannot contain '.'";render();return}
  if(nodeById(to)){$("msg").textContent="Id '"+to+"' is already used";render();return}
  const old=n.id;
  edit(()=>{n.id=to;P.edges.forEach(e=>{if(e.from===old)e.from=to;if(e.to===old)e.to=to});
    (P.scenes||[]).forEach(s=>{if(s.params){for(const k of Object.keys(s.params))if(k.startsWith(old+".")){s.params[to+k.slice(old.length)]=s.params[k];delete s.params[k]}}
      if(s.bypass&&old in s.bypass){s.bypass[to]=s.bypass[old];delete s.bypass[old]}});
    (P.controls||[]).forEach(c=>{if(c.target===old)c.target=to;else if(c.target&&c.target.startsWith(old+"."))c.target=to+c.target.slice(old.length)});
    sel=to});
}
function uniqueId(type){let i=1;while(nodeById(type+i))i++;return type+i}
function addNode(){
  const type=$("addType").value,c=catalog[type];if(!c)return;
  edit(()=>{const n={id:uniqueId(type),type};if(c.config&&Object.keys(c.config).length)n.config=JSON.parse(JSON.stringify(c.config));
    const outs=sel?P.edges.filter(e=>e.from===sel):[];
    P.nodes.push(n);
    if(sel){if(outs.length===1){const t=outs[0].to;outs[0].to=n.id;P.edges.push({from:n.id,to:t})}else P.edges.push({from:sel,to:n.id})}
    sel=n.id;selEdge=-1});
}
function deleteSel(){
  if(selEdge>=0){edit(()=>{P.edges.splice(selEdge,1);selEdge=-1});return}
  if(!sel)return;const id=sel;
  edit(()=>{const ins=P.edges.filter(e=>e.to===id),outs=P.edges.filter(e=>e.from===id);
    P.nodes=P.nodes.filter(n=>n.id!==id);P.edges=P.edges.filter(e=>e.from!==id&&e.to!==id);
    if(ins.length===1&&outs.length===1)P.edges.push({from:ins[0].from,to:outs[0].to});sel=null});
}

// ---- scenes
function paramRefs(){const r=[];P.nodes.forEach(n=>((catalog[n.type]||{params:[]}).params).forEach(p=>r.push(n.id+"."+p.name)));return r}
function paramSpec(ref){const [id,pn]=ref.split(".");const n=nodeById(id);if(!n)return null;return ((catalog[n.type]||{params:[]}).params).find(p=>p.name===pn)||null}
function curVal(ref){const [id,pn]=ref.split(".");const n=nodeById(id),sp=paramSpec(ref);return n&&n.params&&n.params[pn]!==undefined?n.params[pn]:(sp?sp.def:0)}
function opts(list,sel,blank){return (blank?`<option value="">${blank}</option>`:"")+list.map(v=>`<option${v===sel?" selected":""}>${esc(v)}</option>`).join("")}
function renderScenes(){
  const el=$("scenes");P.scenes=P.scenes||[];
  let h=`<div class="row"><button id="scAdd" class="primary">Add scene</button><span style="color:var(--dim)">Default scene</span><select id="scDef">${P.scenes.map((s,i)=>`<option value="${i}"${(P.default_scene||0)===i?" selected":""}>${esc(s.name||"scene "+(i+1))}</option>`).join("")}</select></div>
  <p style="color:var(--dim);max-width:760px">A scene sets parameters and bypass states in one go. Anything any scene touches goes back to the preset's own value in scenes that do not mention it.</p>`;
  P.scenes.forEach((sc,i)=>{
    const byp=Object.keys(sc.bypass||{}),prm=Object.keys(sc.params||{});
    const freeN=P.nodes.map(n=>n.id).filter(id=>!byp.includes(id)),freeP=paramRefs().filter(r=>!prm.includes(r));
    h+=`<div class="card"><h4><input type="text" data-sn="${i}" value="${esc(sc.name||"")}" placeholder="Scene name">
      <button data-su="${i}" title="Move up" ${i?"":"disabled"}>↑</button><button data-sd="${i}" title="Move down" ${i<P.scenes.length-1?"":"disabled"}>↓</button><button data-sc="${i}">Duplicate</button><button data-sx="${i}">Delete</button></h4>
      <div class="sub">Bypass</div>`;
    byp.forEach(id=>{h+=`<div class="row"><span class="k">${esc(id)}${nodeById(id)?"":" <b class='err'>(missing)</b>"}</span><select data-sb="${i}|${esc(id)}"><option value="0"${sc.bypass[id]?"":" selected"}>Active</option><option value="1"${sc.bypass[id]?" selected":""}>Bypassed</option></select><button class="x" data-sbx="${i}|${esc(id)}">×</button></div>`});
    h+=`<div class="row"><select data-sba="${i}"><option value="">+ add a node...</option>${freeN.map(n=>`<option>${esc(n)}</option>`).join("")}</select></div><div class="sub">Parameters</div>`;
    prm.forEach(ref=>{const sp=paramSpec(ref);h+=`<div class="row"><span class="k">${esc(ref)}${sp?"":" <b class='err'>(missing)</b>"}</span><input type="text" style="width:90px" data-sp="${i}|${esc(ref)}" value="${+(+sc.params[ref]).toFixed(3)}">${sp?`<small style="color:var(--dim)">${sp.min} … ${sp.max}</small>`:""}<button class="x" data-spx="${i}|${esc(ref)}">×</button></div>`});
    h+=`<div class="row"><select data-spa="${i}"><option value="">+ add a parameter...</option>${freeP.map(n=>`<option>${esc(n)}</option>`).join("")}</select></div></div>`});
  el.innerHTML=h;
  const sc=i=>P.scenes[i],sp2=v=>v.split("|");
  $("scAdd").onclick=()=>edit(()=>P.scenes.push({name:"Scene "+(P.scenes.length+1)}));
  $("scDef").onchange=ev=>edit(()=>{const v=+ev.target.value;if(v)P.default_scene=v;else delete P.default_scene});
  el.querySelectorAll("[data-sn]").forEach(i=>i.onchange=ev=>edit(()=>{const old=sc(+i.dataset.sn).name,to=ev.target.value;sc(+i.dataset.sn).name=to;
    (P.controls||[]).forEach(c=>{if(c.action==="scene"&&c.target===old)c.target=to})}));
  el.querySelectorAll("[data-su]").forEach(b=>b.onclick=()=>edit(()=>{const i=+b.dataset.su;[P.scenes[i-1],P.scenes[i]]=[P.scenes[i],P.scenes[i-1]];if((P.default_scene||0)===i)P.default_scene=i-1;else if((P.default_scene||0)===i-1)P.default_scene=i}));
  el.querySelectorAll("[data-sd]").forEach(b=>b.onclick=()=>edit(()=>{const i=+b.dataset.sd;[P.scenes[i+1],P.scenes[i]]=[P.scenes[i],P.scenes[i+1]];if((P.default_scene||0)===i)P.default_scene=i+1;else if((P.default_scene||0)===i+1)P.default_scene=i}));
  el.querySelectorAll("[data-sc]").forEach(b=>b.onclick=()=>edit(()=>{const c=JSON.parse(JSON.stringify(sc(+b.dataset.sc)));c.name=(c.name||"Scene")+" copy";P.scenes.splice(+b.dataset.sc+1,0,c)}));
  el.querySelectorAll("[data-sx]").forEach(b=>b.onclick=()=>edit(()=>{const i=+b.dataset.sx;P.scenes.splice(i,1);if((P.default_scene||0)>=P.scenes.length)delete P.default_scene}));
  el.querySelectorAll("[data-sb]").forEach(x=>x.onchange=ev=>edit(()=>{const [i,id]=sp2(x.dataset.sb);sc(+i).bypass[id]=ev.target.value==="1"}));
  el.querySelectorAll("[data-sbx]").forEach(x=>x.onclick=()=>edit(()=>{const [i,id]=sp2(x.dataset.sbx);delete sc(+i).bypass[id];if(!Object.keys(sc(+i).bypass).length)delete sc(+i).bypass}));
  el.querySelectorAll("[data-sba]").forEach(x=>x.onchange=ev=>{if(!ev.target.value)return;edit(()=>{const s=sc(+x.dataset.sba);s.bypass=s.bypass||{};s.bypass[ev.target.value]=true})});
  el.querySelectorAll("[data-sp]").forEach(x=>x.onchange=ev=>edit(()=>{const [i,ref]=sp2(x.dataset.sp);const v=parseFloat(ev.target.value);if(!isNaN(v))sc(+i).params[ref]=v}));
  el.querySelectorAll("[data-spx]").forEach(x=>x.onclick=()=>edit(()=>{const [i,ref]=sp2(x.dataset.spx);delete sc(+i).params[ref];if(!Object.keys(sc(+i).params).length)delete sc(+i).params}));
  el.querySelectorAll("[data-spa]").forEach(x=>x.onchange=ev=>{if(!ev.target.value)return;edit(()=>{const s=sc(+x.dataset.spa);s.params=s.params||{};s.params[ev.target.value]=+(+curVal(ev.target.value)).toFixed(4)})});
}

// ---- controls
const SOURCES=["fs1","fs2","fs3","fs4","fs5","fs6","fs7","fs8","fs9","fs10","knob1","knob2","knob3","knob4","exp1","exp2"];
const ACTIONS=["toggle_bypass","set_bypass","scene","next_scene","prev_scene","param","param_nudge","tap_tempo","host","mode","next_preset","prev_preset","goto_preset","midi"];
const COLORS=["","red","orange","amber","yellow","green","teal","cyan","blue","purple","pink","white","grey"];
function renderControls(){
  const el=$("ctrls");P.controls=P.controls||[];
  const nodes=P.nodes.map(n=>n.id),scenes=(P.scenes||[]).map(s=>s.name),refs=paramRefs();
  let h=`<div class="row"><button id="cAdd" class="primary">Add control</button><span style="color:var(--dim)">Footswitches (fs), knobs and expression pedals. A footswitch can have separate press, release, tap and hold actions.</span></div>
  <table class="ct"><tr><th>Source</th><th>When</th><th>Action</th><th>Target</th><th>Extra</th><th>Strip label</th><th>Colour</th><th></th></tr>`;
  P.controls.forEach((c,i)=>{
    const isSw=(c.source||"").startsWith("fs"),a=c.action;
    let tgt="";
    if(a==="toggle_bypass"||a==="set_bypass"||a==="tap_tempo")tgt=`<select data-ct="${i}">${opts(nodes,c.target,"-")}</select>`;
    else if(a==="scene")tgt=`<select data-ct="${i}">${opts(scenes,c.target,"-")}</select>`;
    else if(a==="param"||a==="param_nudge")tgt=`<select data-ct="${i}">${opts(refs,c.target,"-")}</select>`;
    else if(a==="mode")tgt=`<select data-ct="${i}">${opts(["standalone","interface","hybrid"],c.target,"-")}</select>`;
    let ex="";
    if(a==="set_bypass")ex=`<select data-cv="${i}"><option value="1"${(c.value??1)?" selected":""}>bypass</option><option value="0"${(c.value??1)?"":" selected"}>activate</option></select>`;
    else if(a==="param_nudge")ex=`step <input type="text" style="width:60px" data-cs="${i}" value="${c.step??0.02}">`;
    else if(a==="host"||a==="midi")ex=`<input type="text" data-cm="${i}" value="${esc(JSON.stringify(c.message||{}))}" title="${a==="midi"?"MIDI message, e.g. {\"type\":\"pc\",\"program\":5}":"JSON message sent to the host"}">`;
    h+=`<tr><td><select data-cf="source|${i}">${opts(SOURCES,c.source)}</select></td>
      <td>${isSw?`<select data-cf="on|${i}">${opts(["press","release","tap","hold"],c.on||"press")}</select>`:""}</td>
      <td><select data-cf="action|${i}">${opts(ACTIONS,a)}</select></td><td>${tgt}</td><td>${ex}</td>
      <td><input type="text" data-cl="${i}" value="${esc(c.label||"")}"></td><td><select data-cf="color|${i}">${opts(COLORS,c.color||"","(none)")}</select></td>
      <td><button class="x" data-cx="${i}">×</button></td></tr>`});
  h+="</table>";el.innerHTML=h;
  const C=i=>P.controls[i];
  $("cAdd").onclick=()=>edit(()=>{const used=new Set(P.controls.map(c=>c.source));P.controls.push({source:SOURCES.find(s=>!used.has(s))||"fs1",action:"toggle_bypass",target:nodes[0]||""})});
  el.querySelectorAll("[data-cf]").forEach(x=>x.onchange=ev=>edit(()=>{const [k,i]=x.dataset.cf.split("|"),c=C(+i),v=ev.target.value;
    if(k==="action"){const keep={source:c.source,on:c.on,label:c.label,color:c.color};for(const key of Object.keys(c))delete c[key];Object.assign(c,keep);c.action=v;if(!keep.on)delete c.on;
      if(v==="host")c.message={t:"transport",op:"toggle_play"};if(v==="midi")c.message={type:"pc",program:0};if(v==="mode")c.target="hybrid"}
    else if(k==="on"){if(v==="press")delete c.on;else c.on=v}
    else if(k==="source"){c.source=v;if(!v.startsWith("fs"))delete c.on}
    else if(v==="")delete c[k];else c[k]=v}));
  el.querySelectorAll("[data-ct]").forEach(x=>x.onchange=ev=>edit(()=>{const c=C(+x.dataset.ct);if(ev.target.value)c.target=ev.target.value;else delete c.target}));
  el.querySelectorAll("[data-cv]").forEach(x=>x.onchange=ev=>edit(()=>{C(+x.dataset.cv).value=+ev.target.value}));
  el.querySelectorAll("[data-cs]").forEach(x=>x.onchange=ev=>edit(()=>{const v=parseFloat(ev.target.value);if(!isNaN(v))C(+x.dataset.cs).step=v}));
  el.querySelectorAll("[data-cm]").forEach(x=>x.onchange=ev=>{try{const m=JSON.parse(ev.target.value);edit(()=>{C(+x.dataset.cm).message=m});$("msg").textContent=""}catch(e){$("msg").textContent="Host message is not valid JSON: "+e.message}});
  el.querySelectorAll("[data-cl]").forEach(x=>x.onchange=ev=>edit(()=>{const c=C(+x.dataset.cl);if(ev.target.value)c.label=ev.target.value;else delete c.label}));
  el.querySelectorAll("[data-cx]").forEach(x=>x.onclick=()=>edit(()=>{P.controls.splice(+x.dataset.cx,1)}));
}

// ---- screen designer
let L=null,lname="",ldirty=false,lhist=[],curPage=0,selW=-1,sRel="../screens/",sDefault="",sFiles=[],prevTimer=null,prevSeq=0;
const WTYPES=["label","status","meter","knob","button","scene_list","transport","tracks","strips","nav","list","param_grid","bar","info","tuner"];
const WDEF={label:{text:"{scene.name}",size:"lg"},status:{},meter:{bind:["meter.out.main_l","meter.out.main_r"],label:"OUT"},knob:{bind:"param.amp.in_db",label:"Knob"},button:{label:"Button",on_tap:{action:"next_scene"}},scene_list:{},transport:{},tracks:{},strips:{switches:10},nav:{items:[{label:"Perform",page:"perform"}]},list:{id:"list1",bind:"preset.scenes",row:"{n}. {item}",on_select:{action:"scene",target:"{item}"}},param_grid:{node_key:"ui.node",cols:4},bar:{bind:"cpu.load_pct",label:"CPU",range:[0,100],unit:"%"},info:{rows:[["Preset","{preset.name}"]]},tuner:{}};
const SIZES=["sm","md","lg","xl"],ALIGNS=["left","center","right"];
function lsnap(){lhist.push(JSON.stringify(L));if(lhist.length>60)lhist.shift()}
function ledit(fn){lsnap();fn();ldirty=true;renderScreen();schedulePreview()}
function pg(){return L&&L.pages[curPage]}
function gridOf(p){const g=p.grid||{};return {cols:g.cols||12,rows:g.rows||6,gap:g.gap===undefined?8:g.gap}}
async function screenInit(){
  const r=await api("/api/screens");sFiles=r.screens||[];sRel=r.rel||"../screens/";sDefault=r.default||"";
  if(!L){const want=P&&P.screen?P.screen.split("/").pop():"";
    if(want&&sFiles.includes(want))await openLayout(want,true);else if(sFiles.length)await openLayout(sFiles[0],true);else newLayout(true)}
  renderScreen();schedulePreview();
}
async function openLayout(f,quiet){
  if(!quiet&&ldirty&&!confirm("Discard unsaved layout changes?"))return;
  const r=await api("/api/screen?name="+encodeURIComponent(f));
  if(r.ok===false){$("msg").textContent=r.error;return}
  L=r;lname=f;ldirty=false;lhist=[];curPage=0;selW=-1;renderScreen();schedulePreview()}
function newLayout(quiet){
  if(!quiet&&ldirty&&!confirm("Discard unsaved layout changes?"))return;
  L=JSON.parse(sDefault);L.name="New screen";lname="";ldirty=true;lhist=[];curPage=0;selW=-1;renderScreen();schedulePreview()}
function wlabel(w,i){const t=w.type;const x=w.text||w.label||(Array.isArray(w.bind)?w.bind[0]:w.bind)||"";return `${i+1}. ${t}${x?" — "+String(x).slice(0,22):""}`}
function renderScreen(){
  const el=$("scr");if(!L){el.innerHTML="<p>Loading...</p>";return}
  if(curPage>=L.pages.length)curPage=L.pages.length-1;
  const p=pg(),g=gridOf(p);p.widgets=p.widgets||[];
  const assigned=P&&P.screen===sRel+lname;
  let h=`<div class="row"><select id="sFile"><option value="">(unsaved layout)</option>${sFiles.map(f=>`<option${f===lname?" selected":""}>${esc(f)}</option>`).join("")}</select>
    <button id="sNew">New</button><button id="sSave" class="primary">Save layout</button><button id="sUndo">Undo</button>
    <button id="sAssign"${!P||!lname||assigned?" disabled":""}>${assigned?"Used by this preset":"Use for this preset"}</button>
    <span class="chip" id="sState">${ldirty?"unsaved":"saved"}</span><span id="sErr" class="err"></span></div>
  <div class="row"><span class="k" style="min-width:0">Name</span><input type="text" id="sName" value="${esc(L.name||"")}" style="width:180px">
    <span class="k" style="min-width:0">Size</span><input type="text" id="sW" style="width:60px" value="${L.size?L.size[0]:1024}">×<input type="text" id="sH" style="width:60px" value="${L.size?L.size[1]:600}">
    <span class="k" style="min-width:0">Page</span><select id="sPage">${L.pages.map((q,i)=>`<option value="${i}"${i===curPage?" selected":""}>${esc(q.id)}</option>`).join("")}</select>
    <button id="pAdd">+</button><button id="pDel"${L.pages.length<2?" disabled":""}>−</button><button id="pRen">Rename</button>
    <span class="k" style="min-width:0">Grid</span><input type="text" id="gC" style="width:42px" value="${g.cols}">×<input type="text" id="gR" style="width:42px" value="${g.rows}"> gap <input type="text" id="gG" style="width:42px" value="${g.gap}"></div>
  <div class="row"><span class="k" style="min-width:0">Preview with</span><select id="sScene"><option value="0">(first scene)</option>${((P&&P.scenes)||[]).map((s,i)=>`<option value="${i+1}">${esc(s.name)}</option>`).join("")}</select>
    <label style="margin:0"><input type="checkbox" id="sDemo" checked> fake host (transport, tracks)</label>
    <span style="color:var(--dim)">Preview shows the saved preset ${name?esc(name):"(none open)"} played briefly. Click a widget to edit it.</span></div>
  <div style="display:flex;gap:14px;align-items:flex-start;flex-wrap:wrap">
   <div id="sStage" style="position:relative;flex:0 1 760px;min-width:320px;background:#000;border:1px solid var(--line)"><img id="sImg" style="display:block;width:100%" alt=""><div id="sOv" style="position:absolute;inset:0"></div></div>
   <div style="flex:1;min-width:200px;max-width:300px"><div class="row"><select id="wType">${WTYPES.map(t=>`<option>${t}</option>`).join("")}</select><button id="wAdd">Add widget</button></div>
    <div id="wList">${p.widgets.map((w,i)=>`<div data-w="${i}" style="padding:5px 8px;border-radius:6px;cursor:pointer;${i===selW?"background:var(--panel2);outline:1px solid var(--accent)":"color:var(--dim)"}">${esc(wlabel(w,i))}</div>`).join("")}</div></div></div>`;
  el.innerHTML=h;
  const keepPrev=$("sImg");if(window._lastPrev)keepPrev.src=window._lastPrev;
  $("sScene").value=window._sScene||"0";$("sDemo").checked=window._sDemo!==false;
  $("sFile").onchange=ev=>{if(ev.target.value)openLayout(ev.target.value);else newLayout()};
  $("sNew").onclick=()=>newLayout();$("sUndo").onclick=()=>{if(!lhist.length)return;L=JSON.parse(lhist.pop());selW=-1;ldirty=true;renderScreen();schedulePreview()};
  $("sSave").onclick=saveLayout;
  $("sAssign").onclick=()=>edit(()=>{P.screen=sRel+lname});
  $("sName").onchange=ev=>ledit(()=>{L.name=ev.target.value});
  const sz=()=>ledit(()=>{const w=parseInt($("sW").value),h=parseInt($("sH").value);if(w>=64&&h>=64&&w<=4096&&h<=4096)L.size=[w,h]});$("sW").onchange=sz;$("sH").onchange=sz;
  $("sPage").onchange=ev=>{curPage=+ev.target.value;selW=-1;renderScreen();schedulePreview()};
  $("pAdd").onclick=()=>ledit(()=>{let n=L.pages.length+1,id="page"+n;while(L.pages.some(q=>q.id===id))id="page"+(++n);L.pages.push({id,grid:{cols:12,rows:6,gap:8},widgets:[{type:"status",at:[0,0,12,1]}]});curPage=L.pages.length-1;selW=-1});
  $("pDel").onclick=()=>{if(confirm("Delete page "+p.id+"?"))ledit(()=>{L.pages.splice(curPage,1);curPage=0;selW=-1})};
  $("pRen").onclick=()=>{const v=prompt("Page id (buttons that switch page refer to it)",p.id);if(v&&/^[A-Za-z0-9_-]+$/.test(v)&&!L.pages.some(q=>q!==p&&q.id===v))ledit(()=>{const old=p.id;p.id=v;for(const q of L.pages)for(const w of q.widgets||[])if(w.on_tap&&w.on_tap.action==="page"&&w.on_tap.target===old)w.on_tap.target=v})};
  const gr=()=>ledit(()=>{const c=parseInt($("gC").value),r=parseInt($("gR").value),gp=parseInt($("gG").value);if(c>=1&&r>=1&&c<=48&&r<=48&&gp>=0&&gp<=64)p.grid={cols:c,rows:r,gap:gp}});$("gC").onchange=gr;$("gR").onchange=gr;$("gG").onchange=gr;
  $("sScene").onchange=ev=>{window._sScene=ev.target.value;schedulePreview()};$("sDemo").onchange=ev=>{window._sDemo=ev.target.checked;schedulePreview()};
  $("wAdd").onclick=()=>ledit(()=>{const t=$("wType").value,w=Object.assign({type:t,at:[0,0,Math.min(4,g.cols),Math.min(2,g.rows)]},JSON.parse(JSON.stringify(WDEF[t])));p.widgets.push(w);selW=p.widgets.length-1});
  el.querySelectorAll("[data-w]").forEach(x=>x.onclick=()=>{selW=+x.dataset.w;renderScreen()});
  drawOverlay();inspector();
}
function drawOverlay(){
  const ov=$("sOv"),img=$("sImg");if(!ov||!L)return;
  const p=pg(),g=gridOf(p),W=L.size?L.size[0]:1024,H=L.size?L.size[1]:600;
  const cw=(W-g.gap*(g.cols+1))/g.cols,rh=(H-g.gap*(g.rows+1))/g.rows;
  let s="";
  (p.widgets||[]).forEach((w,i)=>{const a=w.at||[0,0,1,1];
    const x=g.gap+a[0]*(cw+g.gap),y=g.gap+a[1]*(rh+g.gap),ww=a[2]*cw+(a[2]-1)*g.gap,hh=a[3]*rh+(a[3]-1)*g.gap;
    s+=`<div data-o="${i}" style="position:absolute;left:${x/W*100}%;top:${y/H*100}%;width:${ww/W*100}%;height:${hh/H*100}%;border:${i===selW?"2px solid var(--accent)":"1px dashed rgba(255,255,255,.25)"};background:${i===selW?"rgba(38,198,190,.12)":"transparent"};cursor:pointer"></div>`});
  ov.innerHTML=s;
  ov.querySelectorAll("[data-o]").forEach(x=>x.onclick=()=>{selW=+x.dataset.o;renderScreen()});
}
function schedulePreview(){clearTimeout(prevTimer);prevTimer=setTimeout(preview,250)}
async function preview(){
  if(!L||tab!=="screen")return;
  const seq=++prevSeq,p=pg();
  const url="/api/screen/render?preset="+encodeURIComponent(name||"")+"&scene="+(window._sScene||"0")+"&page="+encodeURIComponent(p.id)+(window._sDemo!==false?"&demo=1":"");
  try{
    const r=await fetch(url,{method:"POST",headers:{"Content-Type":"application/json"},body:JSON.stringify(L)});
    if(seq!==prevSeq)return;
    if((r.headers.get("content-type")||"").startsWith("image/")){
      const b=await r.blob();if(window._lastPrev)URL.revokeObjectURL(window._lastPrev);window._lastPrev=URL.createObjectURL(b);
      const img=$("sImg");if(img)img.src=window._lastPrev;if($("sErr"))$("sErr").textContent="";drawOverlay()}
    else{const t=await r.text();let m=t;try{m=JSON.parse(t).error||t}catch(e){}if($("sErr"))$("sErr").textContent=m}
  }catch(e){if($("sErr"))$("sErr").textContent="Preview failed: "+e.message}
}
async function saveLayout(){
  let f=lname||prompt("Layout file name (letters, digits, _ . -), e.g. my_screen.json",(L.name||"screen").toLowerCase().replace(/[^a-z0-9]+/g,"_")+".json");
  if(!f)return;if(!f.endsWith(".json"))f+=".json";
  const r=await api("/api/screen/save?name="+encodeURIComponent(f),{method:"POST",headers:{"Content-Type":"application/json"},body:JSON.stringify(L,null,2)});
  if(r.saved){lname=f;ldirty=false;if(!sFiles.includes(f)){sFiles.push(f);sFiles.sort()}$("msg").textContent="";renderScreen()}else{$("sErr")&&($("sErr").textContent=r.error||"Save failed");$("msg").textContent=r.error||"Save failed"}
}
function screenInspector(){
  const el=$("insp"),p=pg(),w=p&&p.widgets[selW];
  if(!w){el.innerHTML=`<h3>${esc(L?L.name:"Screen")}</h3><p style="color:var(--dim)">Click a widget in the preview or the list to edit it. Widgets sit on a grid: <i>at</i> is [column, row, width, height] in cells.</p><p style="color:var(--dim)">Buttons can switch page, so a page can be a "backing track" view or a settings view.</p>`;return}
  const a=w.at||[0,0,1,1],g=gridOf(p);
  const txt=(k,lab,ph)=>`<label>${lab}</label><input type="text" data-k="${k}" value="${esc(w[k]===undefined?"":w[k])}" placeholder="${ph||""}">`;
  const sel=(k,lab,list,blank)=>`<label>${lab}</label><select data-k="${k}">${opts(list,w[k]||"",blank||"(default)")}</select>`;
  let h=`<h3>${esc(w.type)}</h3><label>Position: column, row, width, height</label><div class="row">${[0,1,2,3].map(i=>`<input type="text" data-a="${i}" style="width:54px" value="${a[i]}">`).join("")}</div>`;
  const t=w.type;
  if(t==="label")h+=txt("text","Text (templates like {scene.name})")+sel("size","Size",SIZES)+sel("color","Colour",COLORS,"(default)")+sel("align","Align",ALIGNS);
  if(t==="meter")h+=txt("bind","State key(s), comma separated","meter.out.main_l, meter.out.main_r")+txt("label","Label")+`<label>Range (dB low, high)</label><div class="row"><input type="text" data-r="0" style="width:60px" value="${(w.range||[-60,0])[0]}"><input type="text" data-r="1" style="width:60px" value="${(w.range||[-60,0])[1]}"></div>`;
  if(t==="knob")h+=txt("bind","Parameter key","param.amp.in_db")+txt("label","Label")+txt("unit","Unit",' dB')+txt("decimals","Decimals")+sel("color","Colour",COLORS,"(default)");
  if(t==="button"){const ot=w.on_tap||{};
    h+=txt("label","Label")+txt("lit","Lit when (condition)","!node.drive.bypass")+sel("color","Colour",COLORS,"(default)")+sel("size","Size",SIZES)
     +`<label>When tapped</label><select data-t="action">${opts(ACTIONS.concat(["page"]),ot.action||"","(nothing)")}</select>`
     +`<label>Target</label><input type="text" data-t="target" list="tgtList" value="${esc(ot.target||"")}">`
     +`<datalist id="tgtList">${[...(P?P.nodes.map(n=>n.id):[]),...((P&&P.scenes)||[]).map(s=>s.name),...L.pages.map(q=>q.id)].map(x=>`<option value="${esc(x)}">`).join("")}</datalist>`
     +`<label>Other fields (JSON, e.g. value)</label><input type="text" data-t="extra" value="${esc(JSON.stringify(Object.fromEntries(Object.entries(ot).filter(([k])=>k!=="action"&&k!=="target"))))}">`
     +`<label>When held (long press)</label><select data-h="action">${opts(ACTIONS.concat(["page"]),(w.on_hold||{}).action||"","(nothing)")}</select>`
     +`<label>Held: target</label><input type="text" data-h="target" list="tgtList" value="${esc((w.on_hold||{}).target||"")}">`}
  if(t==="strips")h+=`<label>Switches shown (1-10)</label><input type="text" data-k="switches" value="${w.switches||10}">`;
  h+=txt("visible","Visible when (condition, optional)","scene.name == 'Lead'");
  h+=`<p><button id="wDup">Duplicate</button> <button id="wDel">Delete widget</button></p><p><button id="wUp">Move earlier</button> <button id="wDn">Move later</button></p>`;
  el.innerHTML=h;
  const num=new Set(["decimals","switches"]);
  el.querySelectorAll("[data-a]").forEach(x=>x.onchange=ev=>ledit(()=>{const v=parseInt(ev.target.value);if(!isNaN(v)&&v>=0){const at=(w.at||[0,0,1,1]).slice();at[+x.dataset.a]=(+x.dataset.a>=2?Math.max(1,v):v);w.at=at}}));
  el.querySelectorAll("[data-k]").forEach(x=>x.onchange=ev=>ledit(()=>{const k=x.dataset.k;let v=ev.target.value;
    if(v===""){delete w[k];return}
    if(num.has(k)){v=parseInt(v);if(isNaN(v)){delete w[k];return}}
    else if(k==="bind"&&t==="meter"){const l=v.split(",").map(s=>s.trim()).filter(Boolean);v=l.length===1?l[0]:l}
    w[k]=v}));
  el.querySelectorAll("[data-r]").forEach(x=>x.onchange=ev=>ledit(()=>{const r=(w.range||[-60,0]).slice(),v=parseFloat(ev.target.value);if(!isNaN(v)){r[+x.dataset.r]=v;w.range=r}}));
  el.querySelectorAll("[data-t]").forEach(x=>x.onchange=ev=>{try{ledit(()=>{const o=Object.assign({},w.on_tap||{});const k=x.dataset.t,v=ev.target.value;
    if(k==="extra"){const e=v.trim()?JSON.parse(v):{};for(const key of Object.keys(o))if(key!=="action"&&key!=="target")delete o[key];Object.assign(o,e)}
    else if(v==="")delete o[k];else o[k]=v;
    if(o.action)w.on_tap=o;else delete w.on_tap});$("msg").textContent=""}catch(e){$("msg").textContent="Not valid JSON: "+e.message}});
  el.querySelectorAll("[data-h]").forEach(x=>x.onchange=ev=>ledit(()=>{const o=Object.assign({},w.on_hold||{}),k=x.dataset.h,v=ev.target.value;
    if(v==="")delete o[k];else o[k]=v;if(o.action)w.on_hold=o;else delete w.on_hold}));
  $("wDel").onclick=()=>ledit(()=>{p.widgets.splice(selW,1);selW=-1});
  $("wDup").onclick=()=>ledit(()=>{const c=JSON.parse(JSON.stringify(w));c.at=[Math.min(g.cols-1,a[0]+1),Math.min(g.rows-1,a[1]+1),a[2],a[3]];p.widgets.push(c);selW=p.widgets.length-1});
  $("wUp").onclick=()=>{if(selW>0)ledit(()=>{[p.widgets[selW-1],p.widgets[selW]]=[p.widgets[selW],p.widgets[selW-1]];selW--})};
  $("wDn").onclick=()=>{if(selW<p.widgets.length-1)ledit(()=>{[p.widgets[selW+1],p.widgets[selW]]=[p.widgets[selW],p.widgets[selW+1]];selW++})};
}

// ---- set-lists
let SL=null,slname="",sldirty=false,slhist=[],slFiles=[],lib=[],slCheck=null,slTimer=null,slSeq=0;
function slsnap(){slhist.push(JSON.stringify(SL));if(slhist.length>60)slhist.shift()}
function sledit(fn){slsnap();fn();sldirty=true;renderSetlist();scheduleSlCheck()}
async function setlistInit(){
  const r=await api("/api/setlists");slFiles=r.setlists||[];
  const l=await api("/api/library");lib=l.presets||[];
  if(!SL){if(slFiles.length)await openSetlist(slFiles[0],true);else newSetlist(true)}
  renderSetlist();scheduleSlCheck();
}
async function openSetlist(f,quiet){
  if(!quiet&&sldirty&&!confirm("Discard unsaved set-list changes?"))return;
  const r=await api("/api/setlist?name="+encodeURIComponent(f));
  if(r.ok===false){$("msg").textContent=r.error;return}
  SL=r;SL.items=SL.items||[];slname=f;sldirty=false;slhist=[];renderSetlist();scheduleSlCheck()}
function newSetlist(quiet){
  if(!quiet&&sldirty&&!confirm("Discard unsaved set-list changes?"))return;
  SL={version:1,name:"New set-list",items:lib.filter(p=>p.parses).slice(0,1).map(p=>({preset:p.file}))};slname="";sldirty=true;slhist=[];renderSetlist();scheduleSlCheck()}
function scheduleSlCheck(){clearTimeout(slTimer);slTimer=setTimeout(slRunCheck,400)}
async function slRunCheck(){
  if(!SL||tab!=="setlists")return;
  const seq=++slSeq;
  const r=await api("/api/setlist/check",{method:"POST",headers:{"Content-Type":"application/json"},body:JSON.stringify(SL)});
  if(seq!==slSeq)return;slCheck=r;renderSetlist(true);
}
function renderSetlist(keepFocus){
  const el=$("sls");if(!SL){el.innerHTML="<p>Loading...</p>";return}
  const act=document.activeElement;if(keepFocus&&act&&el.contains(act)&&/INPUT|SELECT/.test(act.tagName))return slStatusOnly();
  const rows=SL.items.map((it,i)=>{
    const p=lib.find(x=>x.file===it.preset),scenes=p?p.scenes:[];
    return `<tr><td>${i+1}</td><td><select data-sp="${i}">${lib.filter(x=>x.parses||x.file===it.preset).map(x=>`<option value="${esc(x.file)}"${x.file===it.preset?" selected":""}>${esc(x.name)}  (${esc(x.file)})</option>`).join("")}${p?"":`<option value="${esc(it.preset)}" selected>${esc(it.preset)} (missing)</option>`}</select></td>
      <td><select data-ss="${i}">${opts(scenes,it.scene||"","(preset's own)")}</select></td>
      <td><input type="text" data-sl="${i}" value="${esc(it.label||"")}" placeholder="shown on screen"></td>
      <td><span data-st="${i}"></span></td>
      <td><button class="x" data-su="${i}"${i?"":" disabled"}>↑</button><button class="x" data-sd="${i}"${i<SL.items.length-1?"":" disabled"}>↓</button><button class="x" data-sx="${i}">×</button></td></tr>`}).join("");
  el.innerHTML=`<div class="row"><select id="slFile"><option value="">(unsaved set-list)</option>${slFiles.map(f=>`<option${f===slname?" selected":""}>${esc(f)}</option>`).join("")}</select>
    <button id="slNew">New</button><button id="slSave" class="primary">Save set-list</button><button id="slUndo">Undo</button>
    <span class="chip" id="slState">${sldirty?"unsaved":"saved"}</span><span id="slMsg" class="err"></span></div>
   <div class="row"><span class="k" style="min-width:0">Name</span><input type="text" id="slName" value="${esc(SL.name||"")}" style="width:240px"></div>
   <table class="ct"><tr><th>#</th><th>Preset</th><th>Starting scene</th><th>Label</th><th>Check</th><th></th></tr>${rows}</table>
   <div class="row"><select id="slAdd">${lib.filter(x=>x.parses).map(x=>`<option value="${esc(x.file)}">${esc(x.name)}  (${esc(x.file)})</option>`).join("")}</select><button id="slAddB">Add song</button>
    <span style="color:var(--dim)">Songs are checked by really loading them. next_preset / prev_preset skip a song that will not load; goto_preset refuses it.</span></div>`;
  $("slFile").onchange=ev=>{if(ev.target.value)openSetlist(ev.target.value);else newSetlist()};
  $("slNew").onclick=()=>newSetlist();$("slSave").onclick=saveSetlist;
  $("slUndo").onclick=()=>{if(!slhist.length)return;SL=JSON.parse(slhist.pop());sldirty=true;renderSetlist();scheduleSlCheck()};
  $("slName").onchange=ev=>sledit(()=>{SL.name=ev.target.value});
  $("slAddB").onclick=()=>{const f=$("slAdd").value;if(f)sledit(()=>{SL.items.push({preset:f})})};
  el.querySelectorAll("[data-sp]").forEach(x=>x.onchange=ev=>sledit(()=>{const it=SL.items[+x.dataset.sp];it.preset=ev.target.value;delete it.scene}));
  el.querySelectorAll("[data-ss]").forEach(x=>x.onchange=ev=>sledit(()=>{const it=SL.items[+x.dataset.ss];if(ev.target.value)it.scene=ev.target.value;else delete it.scene}));
  el.querySelectorAll("[data-sl]").forEach(x=>x.onchange=ev=>sledit(()=>{const it=SL.items[+x.dataset.sl];if(ev.target.value)it.label=ev.target.value;else delete it.label}));
  el.querySelectorAll("[data-su]").forEach(x=>x.onclick=()=>sledit(()=>{const i=+x.dataset.su;[SL.items[i-1],SL.items[i]]=[SL.items[i],SL.items[i-1]]}));
  el.querySelectorAll("[data-sd]").forEach(x=>x.onclick=()=>sledit(()=>{const i=+x.dataset.sd;[SL.items[i+1],SL.items[i]]=[SL.items[i],SL.items[i+1]]}));
  el.querySelectorAll("[data-sx]").forEach(x=>x.onclick=()=>sledit(()=>{SL.items.splice(+x.dataset.sx,1)}));
  slStatusOnly();
}
function slStatusOnly(){
  const el=$("sls");if(!el||!SL)return;
  const r=slCheck;
  el.querySelectorAll("[data-st]").forEach(s=>{const i=+s.dataset.st,c=r&&r.items&&r.items[i];
    if(!r||!r.items){s.textContent="";return}
    if(c&&c.checked===false){s.textContent="not checked";s.style.color="var(--dim)";return}
    s.textContent=c&&c.ok?"✓ loads":"✗ "+(c?c.problem:"");s.style.color=c&&c.ok?"var(--green)":"var(--red)"});
  const m=$("slMsg");if(m)m.textContent=r&&r.ok===false?r.error:"";
  const st=$("slState");if(st)st.textContent=sldirty?"unsaved":"saved";
}
async function saveSetlist(){
  let f=slname||prompt("Set-list file name (letters, digits, _ . -), e.g. gig.json",(SL.name||"setlist").toLowerCase().replace(/[^a-z0-9]+/g,"_")+".json");
  if(!f)return;if(!f.endsWith(".json"))f+=".json";
  const r=await api("/api/setlist/save?name="+encodeURIComponent(f),{method:"POST",headers:{"Content-Type":"application/json"},body:JSON.stringify(SL,null,2)});
  if(r.saved){slname=f;sldirty=false;if(!slFiles.includes(f)){slFiles.push(f);slFiles.sort()}$("msg").textContent="";renderSetlist()}else{$("msg").textContent=r.error||"Save failed"}
}

// ---- validation and budget
function scheduleCheck(){clearTimeout(timer);$("vstate").className="chip";$("vstate").textContent="checking...";timer=setTimeout(check,350)}
async function check(){
  if(!P)return;
  const r=await api("/api/check?profile="+encodeURIComponent($("prof").value),{method:"POST",headers:{"Content-Type":"application/json"},body:JSON.stringify(P)});
  const v=$("vstate");
  if(r.ok){v.className="chip ok";v.textContent="Loads OK"}else{v.className="chip bad";v.textContent="Problem"}
  $("msg").textContent=r.ok?"":(r.error||"");
  let b="";
  if(r.budget){const x=r.budget,c=p=>p>90?"bad":p>70?"warn":"ok";
    b=`<span class="chip ${c(x.gate_pct)}">Compute ${x.live_pct.toFixed(0)}% now · ${x.scene_peak_pct.toFixed(0)}% peak scene · ${x.worst_pct.toFixed(0)}% all on</span><span class="chip ${c(x.ram_pct)}">Memory ${x.ram_mb.toFixed(1)} MB (${x.ram_pct.toFixed(1)}%)</span>`;
    if(!x.ok)b+=`<span class="chip bad">${esc(x.problems[0]||"over budget")}</span>`}
  if(r.warnings&&r.warnings.length)b+=`<span class="chip warn" title="${esc(r.warnings.join("\n"))}">${r.warnings.length} warning${r.warnings.length>1?"s":""}</span>`;
  $("bud").innerHTML=b;
}

// ---- files
async function loadList(){const r=await api("/api/presets");const l=$("list");l.innerHTML="";
  (r.presets||[]).forEach(f=>{const d=document.createElement("div");d.textContent=f.replace(/\.json$/,"");d.className=f===name?"cur":"";d.onclick=()=>openFile(f);l.appendChild(d)})}
async function openFile(f){
  if(dirty&&!confirm("Discard unsaved changes?"))return;
  const r=await api("/api/preset?name="+encodeURIComponent(f));
  if(r.ok===false){$("msg").textContent=r.error;return}
  P=normalise(r);name=f;sel=null;selEdge=-1;hist=[];dirty=false;$("fileName").textContent=name;loadList();render();check()}
$("bNew").onclick=()=>{if(dirty&&!confirm("Discard unsaved changes?"))return;
  P={version:1,name:"New preset",nodes:[{id:"in",type:"input",config:{bus:"in1"}},{id:"out",type:"output",config:{bus:"main_l"}}],edges:[{from:"in",to:"out"}]};
  name="";sel=null;hist=[];dirty=true;$("fileName").textContent="(unsaved) *";loadList();render();check()};
$("bSave").onclick=async()=>{
  if(!P)return;
  let f=name||prompt("File name (letters, digits, _ . -), e.g. my_preset.json",(P.name||"preset").toLowerCase().replace(/[^a-z0-9]+/g,"_")+".json");
  if(!f)return;if(!f.endsWith(".json"))f+=".json";
  let r=await api("/api/save?name="+encodeURIComponent(f),{method:"POST",headers:{"Content-Type":"application/json"},body:JSON.stringify(P,null,2)});
  if(!r.saved&&r.parsed&&!r.ok&&confirm("This preset does not load:\n\n"+r.error+"\n\nSave it anyway as a work in progress?"))
    r=await api("/api/save?name="+encodeURIComponent(f)+"&force=1",{method:"POST",headers:{"Content-Type":"application/json"},body:JSON.stringify(P,null,2)});
  if(r.saved){name=f;dirty=false;$("fileName").textContent=name;$("msg").textContent="";loadList()}else $("msg").textContent=r.error||"Save failed"};
$("bUndo").onclick=undo;function undo(){if(!hist.length)return;P=JSON.parse(hist.pop());sel=null;selEdge=-1;dirty=true;render();scheduleCheck()}
document.onkeydown=e=>{if((e.metaKey||e.ctrlKey)&&e.key==="z"&&!/INPUT|TEXTAREA/.test(document.activeElement.tagName)){e.preventDefault();undo()}
  if((e.key==="Delete"||e.key==="Backspace")&&!/INPUT|TEXTAREA|SELECT/.test(document.activeElement.tagName)){e.preventDefault();deleteSel()}};
$("bAdd").onclick=addNode;$("bDel").onclick=deleteSel;$("bConn").onclick=()=>{if(sel){connect=!connect;render()}else $("msg").textContent="Select the source node first, then Connect, then click the target."};
$("prof").onchange=check;
function showTab(t){
  if(jsonMode)applyJson();
  tab=t;jsonMode=t==="json";
  $("graph").style.display=t==="graph"?"":"none";$("scenes").style.display=t==="scenes"?"":"none";$("ctrls").style.display=t==="controls"?"":"none";$("scr").style.display=t==="screen"?"":"none";$("sls").style.display=t==="setlists"?"":"none";$("json").style.display=jsonMode?"":"none";
  for(const [id,n] of [["tG","graph"],["tS","scenes"],["tC","controls"],["tR","screen"],["tL","setlists"],["tJ","json"]])$(id).className=n===t?"on":"";
  if(jsonMode)$("json").value=JSON.stringify(P,null,2);
  if(t==="screen"){if(!L)screenInit();else{renderScreen();schedulePreview()}return}
  if(t==="setlists"){inspector();setlistInit();return}
  render();
}
$("tG").onclick=()=>showTab("graph");$("tS").onclick=()=>showTab("scenes");$("tC").onclick=()=>showTab("controls");$("tR").onclick=()=>showTab("screen");$("tL").onclick=()=>showTab("setlists");$("tJ").onclick=()=>showTab("json");
function applyJson(){try{const p=normalise(JSON.parse($("json").value));if(JSON.stringify(p)!==JSON.stringify(P)){snapshot();P=p;changed()}}catch(e){$("msg").textContent="JSON not applied: "+e.message}}
$("json").onchange=applyJson;

(async()=>{
  const c=await api("/api/catalog");(c.nodes||[]).forEach(n=>{catalog[n.type]=n;const o=document.createElement("option");o.textContent=n.type;$("addType").appendChild(o)});
  const pr=await api("/api/profiles");(pr.profiles||[]).forEach(p=>{const o=document.createElement("option");o.textContent=p.name;o.title=p.description;$("prof").appendChild(o)});
  $("prof").value=pr.default;
  await loadList();inspector();$("vstate").textContent="no preset open";
  const first=document.querySelector("#list div");if(first)first.click();
})();
</script></body></html>)HTML";
}

}  // namespace pedal
