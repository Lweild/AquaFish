// Reads sensor rows from Supabase every 5 s (read-only, publishable key).
// ---- Live readings from Supabase (read-only) ----
// The gateway INSERTs into public.readings as its own user; RLS lets anyone holding the
// publishable key only SELECT. Polls every 5 s; a failed poll keeps the last values, so
// the data simply ages past 60 s and every check falls back to "ข้อมูลไม่พอ".
var C={ok:null,at:0,skew:0,busy:false}; // at = newest received_at (ms); skew = server clock - browser clock
var COLS='received_at,node_id,boot_id,seq,temp_c,ph,tds_ppm,turbidity_v,food_g,water_ok';
var HISTORY_MS=10*60*1000;
async function pull(){
 if(!CFG||C.busy)return;C.busy=true;
 // Newest row ever (for the age), plus history from the last 10 minutes only: a plain
 // "last 30 rows" would mix in hours-old rows, e.g. from before a reboot, into the trends.
 var since=new Date(Date.now()+C.skew-HISTORY_MS).toISOString();
 var base=CFG.supabaseUrl+'/rest/v1/readings?select='+COLS+(CFG.nodeId?'&node_id=eq.'+encodeURIComponent(CFG.nodeId):'')+'&order=received_at.desc';
 var q=base+'&received_at=gte.'+encodeURIComponent(since)+'&limit=120',q1=base+'&limit=1';
 var ac=new AbortController(),to=setTimeout(function(){ac.abort()},8000);
 try{var opt={headers:{apikey:CFG.supabaseKey},signal:ac.signal,cache:'no-store'};
  var rs=await Promise.all([fetch(q,opt),fetch(q1,opt)]);
  rs.forEach(function(r){if(!r.ok)throw new Error('HTTP '+r.status)});
  var rows=await rs[0].json(),last=await rs[1].json(),d=Date.parse(rs[0].headers.get('date')||'');
  if(!isNaN(d))C.skew=d-Date.now(); // judge age by the server's clock, not the laptop's
  apply(rows.reverse(),last[0]);
  if(C.ok===false)add('ok','เชื่อมต่อ Supabase อีกครั้ง','อ่านตาราง readings ได้ตามปกติ');
  C.ok=true;
 }catch(e){if(C.ok!==false)add('bad','อ่านข้อมูลจาก Supabase ไม่ได้',e.name=='AbortError'?'หมดเวลา 8 วินาที':e.message);C.ok=false}
 finally{clearTimeout(to);C.busy=false}
 tick()}
function col(rows,k){return rows.map(function(r){return r[k]}).filter(function(x){return x!=null})}
function apply(rows,n){ // rows: last 10 min, oldest first; n: newest row ever (may be older)
 S.h.t=col(rows,'temp_c');S.h.p=col(rows,'ph');S.h.tds=col(rows,'tds_ppm');S.h.tu=col(rows,'turbidity_v');
 if(!n)return;var v=S.v;
 C.at=Date.parse(n.received_at);v.node=n.node_id;
 if(!L.on)v.t=n.temp_c;v.p=n.ph;v.tds=n.tds_ppm;v.tu=n.turbidity_v;v.m=n.food_g;v.lv=n.water_ok}
function age(){return C.at?Math.max(0,Math.round((Date.now()+C.skew-C.at)/1000)):Infinity}
function ageTxt(){var a=S.v.age;if(a===Infinity)return'ยังไม่มีข้อมูล';
 return'ข้อมูลล่าสุด '+(a<120?a+' วินาที':a<7200?Math.floor(a/60)+' นาที':Math.floor(a/3600)+' ชั่วโมง')+'ที่แล้ว'}
