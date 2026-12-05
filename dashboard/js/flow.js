// "ตรวจการไหลของข้อมูล" tab: raw newest rows from Supabase, to check that the
// node -> gateway -> Supabase chain is delivering. Ignores config nodeId on purpose,
// so every node that writes to public.readings shows up.
var F={rows:[],ai:null,at:0,ok:null,err:'',busy:false};
var FLOW_ROWS=40,FLOW_LIVE_S=60; // 60 s = same freshness rule as the dashboard
async function flowPull(force){
 if(!CFG||F.busy||(S.tab!='flow'&&!force))return;F.busy=true;
 var u=CFG.supabaseUrl+'/rest/v1/',opt={headers:{apikey:CFG.supabaseKey},cache:'no-store'};
 try{var rs=await Promise.all([
   fetch(u+'readings?select='+COLS+'&order=received_at.desc&limit='+FLOW_ROWS,opt),
   fetch(u+'ai_results?select=created_at,node_id,status,score&order=created_at.desc&limit=1',opt)]);
  if(!rs[0].ok)throw new Error('readings: HTTP '+rs[0].status);
  F.rows=await rs[0].json();F.ai=rs[1].ok?(await rs[1].json())[0]||null:null; // ai_results is optional
  var d=Date.parse(rs[0].headers.get('date')||'');if(!isNaN(d))C.skew=d-Date.now();
  F.at=Date.now();F.ok=true;F.err='';
 }catch(e){F.ok=false;F.err=e.message}
 finally{F.busy=false}
 render()}
function secsAgo(iso){return Math.max(0,Math.round((Date.now()+C.skew-Date.parse(iso))/1000))}
function agoTxt(s){return s<120?s+' วิ':s<7200?Math.floor(s/60)+' นาที':Math.floor(s/3600)+' ชม.'}
// Per node: newest row, rows in the last minute, and seq gaps inside one boot (= lost packets).
function nodeStats(rows){var m={};
 rows.forEach(function(r){var n=m[r.node_id]||(m[r.node_id]={id:r.node_id,last:r,min:0,gaps:0,prev:null});
  if(secsAgo(r.received_at)<=60)n.min++;
  var p=n.prev; // rows are newest first, so p is the next-newer row of this node
  if(p&&p.boot_id==r.boot_id&&p.seq-r.seq>1)n.gaps+=p.seq-r.seq-1;
  n.prev=r});
 return Object.keys(m).map(function(k){return m[k]})}
function flow(){
 if(!CFG)return'<div class="card">ไม่พบ dashboard/config.js</div>';
 var top='<div class="card"><div style="display:flex;flex-wrap:wrap;gap:10px;align-items:center;justify-content:space-between"><div><h3 style="margin:0">ตรวจการไหลของข้อมูล</h3>'+
  '<div class="lbl">'+FLOW_ROWS+' แถวล่าสุดจากตาราง readings ทุก node · อัปเดตทุก 5 วินาที'+(F.at?' · ดึงล่าสุด '+agoTxt(Math.round((Date.now()-F.at)/1000))+'ที่แล้ว':'')+'</div></div>'+
  '<button class="btn pri" onclick="flowPull(true)"'+(F.busy?' disabled':'')+'>ดึงตอนนี้</button></div>'+
  (F.ok===false?'<div class="note" style="color:var(--bad)">อ่าน Supabase ไม่ได้: '+esc(F.err)+'</div>':'')+'</div>';
 if(F.ok===null)return top+'<div class="note">กำลังดึงข้อมูล…</div>';
 if(!F.rows.length)return top+'<div class="note">ตาราง readings ยังว่าง: gateway ยังไม่เคยส่งข้อมูลขึ้น</div>';
 var cards=nodeStats(F.rows).map(function(n){var a=secsAgo(n.last.received_at),live=a<=FLOW_LIVE_S;
  return'<div class="card"><div class="lbl">'+esc(n.id)+'</div><div class="big" style="font-size:22px">'+agoTxt(a)+'<small>ที่แล้ว</small></div>'+
   tag(live?['ok','ข้อมูลกำลังเข้า']:['bad','หยุดส่ง (เกิน '+FLOW_LIVE_S+' วิ)'])+
   '<div class="lbl" style="margin-top:8px">'+n.min+' แถวใน 1 นาทีล่าสุด · boot '+esc(n.last.boot_id)+' · seq '+esc(n.last.seq)+
   (n.gaps?' · <span style="color:var(--warn)">seq หาย '+n.gaps+'</span>':'')+'</div></div>'});
 var ai=F.ai?(function(a){var s=secsAgo(a.created_at);return'<div class="card"><div class="lbl">AI (ai_results) · '+esc(a.node_id)+'</div><div class="big" style="font-size:22px">'+agoTxt(s)+'<small>ที่แล้ว</small></div>'+
   tag(s<120?[a.status=='normal'?'ok':a.status=='anomaly'?'bad':'na',esc(a.status)]:['na','เก่ากว่า 120 วิ'])+'<div class="lbl" style="margin-top:8px">score '+fx(a.score,3)+'</div></div>'})(F.ai):'';
 var hd=['รับเมื่อ','อายุ','node','boot','seq','temp °C','pH','TDS ppm','turbidity V','water_ok'];
 var tb='<div class="card" style="margin-top:12px"><h3>แถวล่าสุด (ค่าดิบ)</h3><div class="scroll"><table><tr>'+hd.map(function(h){return'<th>'+h+'</th>'}).join('')+'</tr>'+
  F.rows.map(function(r){var d=new Date(r.received_at);
   return'<tr><td>'+pad(d.getHours())+':'+pad(d.getMinutes())+':'+pad(d.getSeconds())+'</td><td>'+agoTxt(secsAgo(r.received_at))+'</td><td>'+esc(r.node_id)+'</td><td>'+esc(r.boot_id)+'</td><td>'+esc(r.seq)+'</td>'+
    '<td>'+fx(r.temp_c,2)+'</td><td>'+fx(r.ph,2)+'</td><td>'+fx(r.tds_ppm,0)+'</td><td>'+fx(r.turbidity_v,3)+'</td><td>'+(r.water_ok==null?'—':r.water_ok)+'</td></tr>'}).join('')+
  '</table></div></div>';
 return top+'<div class="grid" style="margin-top:12px">'+cards.join('')+ai+'</div>'+tb}
