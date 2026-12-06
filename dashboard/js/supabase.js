// Reads sensor rows from Supabase every 5 s (read-only, publishable key).
// ---- Live readings from Supabase (read-only) ----
// The gateway INSERTs into public.readings as its own user; RLS lets anyone holding the
// publishable key only SELECT. Polls every 5 s; a failed poll keeps the last values, so
// the data simply ages past 60 s and every check falls back to "ข้อมูลไม่พอ".
var C={ok:null,at:0,skew:0,busy:false}; // at = newest measured_at (ms): when the sensor read it, so rows re-sent after a gateway outage show their real age; skew = server clock - browser clock
var COLS='measured_at,received_at,node_id,boot_id,seq,temp_c,ph,tds_ppm,turbidity_v,water_ok';
var HISTORY_MS=10*60*1000;
async function pull(){
 if(!CFG||C.busy)return;C.busy=true;
 // Newest row ever (for the age), plus history from the last 10 minutes only: a plain
 // "last 30 rows" would mix in hours-old rows, e.g. from before a reboot, into the trends.
 var since=new Date(Date.now()+C.skew-HISTORY_MS).toISOString();
 var base=CFG.supabaseUrl+'/rest/v1/readings?select='+COLS+(CFG.nodeId?'&node_id=eq.'+encodeURIComponent(CFG.nodeId):'')+'&order=measured_at.desc';
 var q=base+'&measured_at=gte.'+encodeURIComponent(since)+'&limit=120',q1=base+'&limit=1';
 var ac=new AbortController(),to=setTimeout(function(){ac.abort()},8000);
 var opt={headers:{apikey:CFG.supabaseKey},signal:ac.signal,cache:'no-store'};
 var aiP=Promise.all([pullAi(opt),pullAlerts(opt),pullFeed(opt)]); // in parallel; their errors never count as "Supabase offline"
 try{
  var rs=await Promise.all([fetch(q,opt),fetch(q1,opt)]);
  rs.forEach(function(r){if(!r.ok)throw new Error('HTTP '+r.status)});
  var rows=await rs[0].json(),last=await rs[1].json(),d=Date.parse(rs[0].headers.get('date')||'');
  if(!isNaN(d))C.skew=d-Date.now(); // judge age by the server's clock, not the laptop's
  apply(rows.reverse(),last[0]);
  if(C.ok===false)add('ok','เชื่อมต่อ Supabase อีกครั้ง','อ่านตาราง readings ได้ตามปกติ');
  C.ok=true;
 }catch(e){if(C.ok!==false)add('bad','อ่านข้อมูลจาก Supabase ไม่ได้',e.name=='AbortError'?'หมดเวลา 8 วินาที':e.message);C.ok=false}
 finally{await aiP;clearTimeout(to);C.busy=false}
 tick()}
// ---- Caretaker alerts (public.alerts): the gateway inserts them, a database trigger posts
// each one to Discord (supabase/alerts.sql). All nodes: node_id null = gateway / whole tank.
var AL={rows:[],ok:null,err:''},ALERT_ROWS=30;
async function pullAlerts(opt){
 var u=CFG.supabaseUrl+'/rest/v1/alerts?select=id,created_at,node_id,kind,severity,title,detail,discord_req&order=created_at.desc&limit='+ALERT_ROWS;
 try{var r=await fetch(u,opt);if(!r.ok)throw new Error('HTTP '+r.status);AL.rows=await r.json();AL.ok=true;AL.err=''}
 catch(e){AL.ok=false;AL.err=e.name=='AbortError'?'หมดเวลา 8 วินาที':e.message}}
// ---- Feeding (real): the gateway reports every meal, stop, resume, restart and maintenance
// change as an alerts row (control.cpp). Fetched apart from the 30 newest alerts, so water
// level alerts can't push the meal history out. State + history are worked out in feeding.js.
var FD={rows:[],ok:null,err:''},FEED_KINDS='meal_done,meal_skipped,meal_missed,meal_error,meal_interrupted,stop,resume,gateway_restart,maintenance';
async function pullFeed(opt){
 var u=CFG.supabaseUrl+'/rest/v1/alerts?select=created_at,kind,severity,title,detail&kind=in.('+FEED_KINDS+')&order=created_at.desc&limit=60';
 try{var r=await fetch(u,opt);if(!r.ok)throw new Error('HTTP '+r.status);FD.rows=await r.json();FD.ok=true;FD.err=''}
 catch(e){FD.ok=false;FD.err=e.name=='AbortError'?'หมดเวลา 8 วินาที':e.message}}
// ---- AI results: one row per node per completed minute, from the gateway's on-board model
// (model "...-esp32", E7) and/or the laptop backup (ai/predict.py). Newest row wins. ----
// Same rule as the gateway's meal check: usable only if the newest row of the node is
// 'normal' and at most 120 s old. If predict.py stops, the row just ages out.
var A={row:null,ok:null,err:'',last:''},AI_MAX_AGE_S=120;
async function pullAi(opt){
 var u=CFG.supabaseUrl+'/rest/v1/ai_results?select=created_at,node_id,minute,status,score,thr,data_age_s,model'+
  (CFG.nodeId?'&node_id=eq.'+encodeURIComponent(CFG.nodeId):'')+'&order=created_at.desc&limit=1';
 try{var r=await fetch(u,opt);if(!r.ok)throw new Error('HTTP '+r.status);A.row=(await r.json())[0]||null;A.ok=true;A.err=''}
 catch(e){A.ok=false;A.err=e.name=='AbortError'?'หมดเวลา 8 วินาที':e.message}}
function aiAge(){return A.row?Math.max(0,Math.round((Date.now()+C.skew-Date.parse(A.row.created_at))/1000)):Infinity}
// k: ok = may feed, bad = anomaly, na = AI not ready (any reason). t: short Thai reason.
function aiState(){var r=A.row,a=aiAge();
 if(!CFG||(A.ok===null&&!r))return{k:'na',t:'กำลังอ่านผล AI'};
 if(!r)return{k:'na',t:A.ok===false?'อ่านตาราง ai_results ไม่ได้ ('+A.err+')':'ยังไม่มีผล AI (Gateway ยังเก็บข้อมูลไม่ครบ 8 นาที หรือ predict.py ยังไม่ได้รัน)'};
 if(a>AI_MAX_AGE_S)return{k:'na',t:'ผล AI เก่ากว่า '+AI_MAX_AGE_S+' วินาที (Gateway หรือ predict.py หยุดส่งผล?)'};
 if(r.status=='anomaly')return{k:'bad',t:'พบความผิดปกติ'};
 if(r.status=='normal')return{k:'ok',t:'ปกติ'};
 return{k:'na',t:'AI ไม่พร้อม (ข้อมูลเซนเซอร์ไม่พอหรือเก่า)'}}
// Alerts on changes only. An anomaly pauses feeding until the caretaker re-enables it.
function aiEvents(){var s=aiState(),p=A.last;if(s.k==p||(s.k=='na'&&!A.row&&A.ok===null))return;A.last=s.k;
 if(s.k=='bad'){add('bad','AI พบความผิดปกติ','Isolation Forest คะแนน '+fx(A.row.score,3)+' เกินเกณฑ์ '+fx(A.row.thr,3)+' · '+A.row.node_id+' · ถ้าถึงมื้อตอนนี้ Gateway จะพักมื้อ')}
 else if(!p)return; // first result after page load: no alert unless it is an anomaly
 else if(s.k=='ok')add('ok','AI กลับสู่ภาวะปกติ',p=='bad'?'ผู้ดูแลยังต้องยืนยันเปิดการจ่ายอัตโนมัติ':'ได้ผล AI ล่าสุดแล้ว');
 else add('warn','AI ไม่พร้อม',s.t+' · มื้อถัดไปจะถูกพัก')}
function col(rows,k){return rows.map(function(r){return r[k]}).filter(function(x){return x!=null})}
function apply(rows,n){ // rows: last 10 min, oldest first; n: newest row ever (may be older)
 S.h.t=col(rows,'temp_c');S.h.p=col(rows,'ph');S.h.tds=col(rows,'tds_ppm');S.h.tu=col(rows,'turbidity_v');
 if(!n)return;var v=S.v;
 C.at=Date.parse(n.measured_at);v.node=n.node_id;
 if(!L.on)v.t=n.temp_c;v.p=n.ph;v.tds=n.tds_ppm;v.tu=n.turbidity_v;v.lv=n.water_ok} // water_ok: true = below the turbidity sensor's danger line
function age(){return C.at?Math.max(0,Math.round((Date.now()+C.skew-C.at)/1000)):Infinity}
function ageTxt(){var a=S.v.age;if(a===Infinity)return'ยังไม่มีข้อมูล';
 return'ข้อมูลล่าสุด '+(a<120?a+' วินาที':a<7200?Math.floor(a/60)+' นาที':Math.floor(a/3600)+' ชั่วโมง')+'ที่แล้ว'}
