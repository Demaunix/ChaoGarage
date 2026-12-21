"use strict";
const $ = id => document.getElementById(id);
const token = document.querySelector('meta[name="session-token"]').content;
let step = 1, maxStep = 1, kind = "file", busy = false, hasBuild = false;
let changes = [], pickerTarget = "", pickerMode = "", pickerFolder = "", pickerParent = "", browseSequence = 0, memberSequence = 0;
const value = id => $(id).value.trim();
const setText = (id, text) => { $(id).textContent = text; };
function element(tag, text, cls) {
  const node = document.createElement(tag);
  if (text !== undefined) node.textContent = text;
  if (cls) node.className = cls;
  return node;
}
function report(message = "", error = false) {
  const status = $("status");
  status.textContent = message;
  status.hidden = !message;
  status.classList.toggle("error", error);
  if (message && error) status.scrollIntoView({block:"nearest", behavior:"smooth"});
}
async function request(endpoint, data) {
  const response = await fetch("/api/" + endpoint, {
    method:"POST",
    headers:{"Content-Type":"application/json", "X-ChaoGarage-Token": token},
    body:JSON.stringify(data)
  });
  const result = await response.json();
  if (!response.ok) throw new Error(result.error || "Request failed");
  return result;
}
function showStep(number) {
  if (busy || number > maxStep) return;
  step = number;
  for (let n = 1; n <= 3; n++) $("page"+n).hidden = n !== step;
  document.querySelectorAll(".step").forEach(button => {
    const n = Number(button.dataset.step);
    button.disabled = n > maxStep;
    button.classList.toggle("current", n === step);
    button.classList.toggle("complete", n < step);
    if (n === step) button.setAttribute("aria-current","step");
    else button.removeAttribute("aria-current");
  });
  if (number === 3) updateReview();
  report();
  window.scrollTo({top:0,behavior:"instant"});
}
function invalidateBuild() {
  hasBuild = false;
  $("result").hidden = true;
  $("build").disabled = false;
}
$("name").addEventListener("input", () => {
  if (!$("id").dataset.manual) $("id").value = value("name").toLowerCase().replace(/[^a-z0-9]+/g,"-").replace(/^-+|-+$/g,"");
});
$("id").addEventListener("input", () => {$("id").dataset.manual = "true";});
document.querySelectorAll("#page1 input").forEach(input => input.addEventListener("input", invalidateBuild));
document.querySelectorAll('input[name="runtime-type"]').forEach(radio => radio.addEventListener("change", () => {
  $("custom-path").hidden = !$("custom").checked;
  invalidateBuild();
}));
function projectData() {
  return {name:value("name"),id:value("id"),version:value("version"),game:value("game"),workspace:value("workspace"),
          runtime:$("custom").checked ? value("runtime") : "",changes};
}
function validateProject() {
  const d = projectData();
  if (!/^[A-Za-z0-9][A-Za-z0-9 ._()&+\-]{0,79}$/.test(d.name)) throw new Error("Enter a short ASCII mod name (letters, numbers, spaces and simple punctuation).");
  if (!/^[a-z0-9]+(?:-[a-z0-9]+)*$/.test(d.id)) throw new Error("Enter a unique lowercase mod ID, using hyphens between words.");
  if (!/^(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)$/.test(d.version)) throw new Error("Enter a three-part version, for example 1.0.0.");
  if (!d.game || !d.workspace) throw new Error("Choose the game folder and a separate workspace.");
  if ($("custom").checked && !d.runtime) throw new Error("Select your runtime DLL.");
}
$("next1").onclick = () => {
  try {validateProject(); maxStep = Math.max(maxStep,2); showStep(2);}
  catch(error){report(error.message,true);}
};
$("next2").onclick = () => {
  try {validateProject();maxStep = 3;showStep(3);}
  catch(error){report(error.message,true);}
};
document.querySelectorAll(".step,.back").forEach(button => button.addEventListener("click",() => showStep(Number(button.dataset.step))));
document.querySelectorAll("[data-kind]").forEach(button => button.addEventListener("click", () => {
  kind = button.dataset.kind;
  document.querySelectorAll("[data-kind]").forEach(b => {
    b.classList.toggle("selected", b === button);
    b.setAttribute("aria-pressed", b === button ? "true" : "false");
  });
  $("member-options").hidden = kind === "file";
  $("extract").hidden = kind !== "replace";
  $("stock-label").textContent = kind === "file" ? "Original game file" : "Original XPAC archive";
  $("members-panel").hidden = true;
  memberSequence++;
}));
$("stock").addEventListener("input",() => {$("members-panel").hidden=true; memberSequence++;});
async function findMembers(reset) {
  if (reset) $("member-search").value="";
  if (!value("stock")) {report("Select an original XPAC archive first.",true);return;}
  const seq = ++memberSequence;
  report("Reading archive member table…");
  try {
    const result = await request("members",{game:value("game"),stock:value("stock"),query:value("member-search")});
    if(seq !== memberSequence) return;
    $("members-panel").hidden=false;
    setText("member-count",result.total > result.entries.length ? "Showing " + result.entries.length + " of " + result.total + " matching keys. Narrow the search." : result.total + " matching keys");
    $("members").replaceChildren();
    for(const [key,size] of result.entries){
      const row=element("button",undefined,"member-row");
      row.type="button";
      row.append(element("b",key),element("span",size.toLocaleString()+" bytes"));
      row.disabled=kind==="add";
      row.onclick=()=>{$("key").value=key;report("Selected "+key);};
      $("members").append(row);
    }
    report(kind==="add" ? "Existing keys are shown for reference. Enter a new, unused key." : "");
  }catch(error){if(seq===memberSequence)report(error.message,true);}
}
$("list-members").onclick=()=>findMembers(true);
$("search-members").onclick=()=>findMembers(false);
$("member-search").addEventListener("keydown",event=>{if(event.key==="Enter")findMembers(false);});
$("extract").onclick=async()=>{
  if (!/^[0-9a-fA-F]{8}$/.test(value("key"))) {report("Select an existing eight-digit hexadecimal member key.",true);return;}
  $("extract").disabled=true;
  report("Extracting to workspace…");
  try {
    const result=await request("extract",{game:value("game"),workspace:value("workspace"),stock:value("stock"),key:value("key")});
    report("Extracted to "+result.output+". Edit a copy before adding it as a replacement.");
  }catch(error){report(error.message,true);}
  finally{$("extract").disabled=false;}
};
function renderQueue(){
  setText("queue-count",changes.length);
  $("empty-queue").hidden=changes.length>0;
  $("clear-queue").disabled=!changes.length;
  $("queue").replaceChildren();
  changes.forEach((change,index)=>{
    const row=element("div",undefined,"change-row");
    const badge=element("span",change.type==="file"?"FILE":change.type.toUpperCase(),"change-badge");
    const info=element("div",undefined,"change-info");
    info.append(element("b",change.stock+(change.key?" · "+change.key:"")),element("small",change.edited));
    const remove=element("button","Remove","text-button remove");
    remove.type="button";remove.onclick=()=>{changes.splice(index,1);renderQueue();invalidateBuild();};
    row.append(badge,info,remove);$("queue").append(row);
  });
}
$("add-change").onclick=()=>{
  try {
    if (!value("stock")||!value("edited"))throw new Error("Choose both the original game file and edited asset.");
    if(kind!=="file"&&!/^[0-9a-fA-F]{8}$/.test(value("key")))throw new Error("Enter the eight-digit XPAC member key.");
    const change={type:kind,stock:value("stock"),edited:value("edited")};
    if(kind!=="file")change.key=value("key").toUpperCase();
    const canonical=p=>p.replace(/\\/g,"/").toLowerCase();
    if(changes.some(c=>canonical(c.stock)===canonical(change.stock)&&(c.type==="file"||change.type==="file"||c.key===change.key)))
      throw new Error("This file or member already has a queued change.");
    changes.push(change);renderQueue();invalidateBuild();$("edited").value="";report("Change added.");
  }catch(error){report(error.message,true);}
};
$("clear-queue").onclick=()=>{changes=[];renderQueue();invalidateBuild();report("Changes cleared.");};
function updateReview(){
  const d=projectData();
  for(const key of ["name","id","version","game","workspace"])setText("review-"+key,d[key]);
  setText("review-runtime",d.runtime||"Bundled asset-only runtime");
  setText("review-count",changes.length===0?"0 · Empty test mod":String(changes.length));
}
function setBusy(value){
  busy=value;
  $("build").disabled=value||hasBuild;
  $("build").textContent=value?"Generating package…":"Generate mod package";
  document.querySelectorAll(".step,.back").forEach(b=>b.disabled=value||Number(b.dataset.step)>maxStep);
}
$("build").onclick=async()=>{
  if(busy||hasBuild)return;
  try{validateProject();}catch(error){report(error.message,true);return;}
  setBusy(true);report("Building package, hashing selected assets and original game files. Large archives can take time.");
  try{
    const result=await request("build",projectData());
    $("result-project").value=result.project;
    $("result-package").value=result.package;
    $("result").hidden=false;hasBuild=true;
    report("Build finished. Your package is ready for validation.");
    $("result").scrollIntoView({block:"nearest",behavior:"smooth"});
  }catch(error){report(error.message,true);}
  finally{setBusy(false);}
};
$("copy-path").onclick=async()=>{
  try{await navigator.clipboard.writeText(value("result-package"));report("Package path copied.");}
  catch(error){$("result-package").select();report("Select and copy the highlighted path manually.");}
};
function parentOf(path){
  const trimmed=path.replace(/[\\/]+$/,"");
  const i=Math.max(trimmed.lastIndexOf("/"),trimmed.lastIndexOf("\\"));
  return i<0?"":trimmed.slice(0,i+1);
}
async function browse(folder){
  const seq=++browseSequence;
  setText("picker-error","");$("picker-entries").replaceChildren(element("p","Loading…","help"));
  $("picker-use").disabled=true;
  try {
    const result=await request("browse",{folder,mode:pickerMode});
    if(seq!==browseSequence)return;
    pickerFolder=result.folder;pickerParent=result.parent;$("picker-path").value=pickerFolder;
    $("picker-up").disabled=!pickerParent;
    $("picker-use").disabled=pickerMode!=="folder";
    $("picker-entries").replaceChildren();
    if(!result.entries.length)$("picker-entries").append(element("p","No matching items in this folder.","help"));
    if(result.limited)$("picker-entries").append(element("p","Folder listing is limited to 5,000 entries. Enter a more specific path.","help"));
    for(const entry of result.entries){
      const row=element("button",undefined,"picker-entry");row.type="button";
      row.append(element("span",entry.directory?"DIR":"FILE"),element("div",entry.name));
      row.onclick=()=>entry.directory?browse(entry.path):choose(entry.path);
      $("picker-entries").append(row);
    }
  }catch(error){if(seq===browseSequence){$("picker-entries").replaceChildren();setText("picker-error",error.message);}}
}
function choose(path){
  $(pickerTarget).value=path;$(pickerTarget).dispatchEvent(new Event("input"));$("picker").close();browseSequence++;
}
document.querySelectorAll(".browse").forEach(button=>button.onclick=()=>{
  pickerTarget=button.dataset.target;pickerMode=button.dataset.mode;
  setText("picker-title",pickerMode==="folder"?"Select a folder":"Select a file");
  $("picker-use").hidden=pickerMode!=="folder";
  let start=value(pickerTarget);
  if(pickerMode==="file"&&start)start=parentOf(start);
  if(!start&&pickerTarget==="stock") start=value("game");
  if(!start&&(pickerTarget==="edited"||pickerTarget==="runtime"))start=value("workspace");
  $("picker-path").value=start;
  $("picker").showModal();
  browse(start);
});
$("picker-go").onclick=()=>browse(value("picker-path"));
$("picker-path").addEventListener("keydown",event=>{if(event.key==="Enter")browse(value("picker-path"));});
$("picker-up").onclick=()=>browse(pickerParent);
$("picker-home").onclick=()=>browse("");
$("picker-use").onclick=()=>choose(pickerFolder);
$("picker-close").onclick=$("picker-cancel").onclick=()=>{$("picker").close();browseSequence++;};
$("picker").addEventListener("close",()=>browseSequence++);
renderQueue();
