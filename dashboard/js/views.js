// Builds the HTML for each tab and redraws the page.
function spark(a,c){if(a.length<2)return'';var mn=Math.min.apply(0,a),mx=Math.max.apply(0,a),r=(mx-mn)||1;
 var pts=a.map(function(y,i){return(i/(a.length-1)*100).toFixed(1)+','+(26-(y-mn)/r*22).toFixed(1)}).join(' ');
 return'<svg class="sp" viewBox="0 0 100 30" preserveAspectRatio="none"><polyline fill="none" stroke="'+c+'" stroke-width="1.8" stroke-linejoin="round" vector-effect="non-scaling-stroke" points="'+pts+'"/></svg>'}
function tag(s){return'<span class="tag '+s[0]+'">'+s[1]+'</span>'}
// Change from the oldest to the newest reading of the last 10 minutes (EC/turbidity are trend-only).
function trend(a){if(stale()||a.length<2)return['na','ข้อมูลไม่พอ'];var b=a[0],x=a[a.length-1];
 if(!b)return['tr','ติดตามแนวโน้ม'];var d=(x-b)/Math.abs(b)*100;return['tr','แนวโน้ม '+(d>=0?'+':'')+d.toFixed(0)+'% (10 นาที)']}
function bar(val,r,mn,mx,u){var f=function(x){return Math.max(0,Math.min(100,(x-mn)/(mx-mn)*100))};
 return'<div class="bar"><i style="left:'+f(r[0])+'%;width:'+(f(r[1])-f(r[0]))+'%"></i>'+(val==null?'':'<u style="left:calc('+f(val)+'% - 2px)"></u>')+'</div><div class="sc"><span>'+mn+u+'</span><span>ช่วงเหมาะสม '+r[0]+'–'+r[1]+u+'</span><span>'+mx+u+'</span></div>'}
function dash(){var v=S.v,p=P[S.fish],c=checks(),ok=allOk();
 var SRC=function(k){return tag(k=='t'&&L.on?['tr','USB']:['tr','Supabase'])};
 var cards=[['อุณหภูมิน้ำ',fx(v.t,1),'°C',rng('t'),'t','#0FB5C9','ช่วง '+p.t.join('–')+' °C'],
 ['pH',fx(v.p,2),'',rng('p'),'p','#0A6C8A','ช่วง '+p.p.join('–')],
 ['TDS (ค่าการนำไฟฟ้า)',fx(v.tds,0),'ppm',trend(S.h.tds),'tds','#1D6FB8','ใช้ติดตามการเปลี่ยนแปลง ไม่แปลงเป็น GH/KH'],
 ['ความขุ่น (แรงดันเซนเซอร์)',fx(v.tu,2),'V',trend(S.h.tu),'tu','#14996F','ค่าดิบจากเซนเซอร์ ไม่ใช่ NTU ใช้ดูแนวโน้ม']];
 var lv=stale()||v.lv==null?['na','ข้อมูลไม่พอ']:v.lv?['ok','ปกติ']:['bad','ผิดปกติ'];
 var h='<div class="grid">'+cards.map(function(x){return'<div class="card"><div class="lbl">'+x[0]+' '+SRC(x[4])+'</div><div class="big">'+x[1]+'<small>'+x[2]+'</small></div>'+tag(x[3])+spark(S.h[x[4]],x[5])+'<div class="lbl">'+x[6]+'</div></div>'}).join('')+
 '<div class="card"><div class="lbl">ระดับน้ำ (Gateway) '+SRC('lv')+'</div><div class="big" style="font-size:22px">'+(v.lv==null?'—':v.lv?'ต่ำกว่าแนวอันตราย':'ถึงแนวอันตราย')+'</div>'+tag(lv)+'<div class="lbl" style="margin-top:8px">ป้องกันส่วนบนของเซนเซอร์ความขุ่นไม่ให้โดนน้ำ</div></div></div>';
 h+='<div class="g2">'+aiCard()+
 feedCard(c,ok)+'</div>';
 var ms=mealRows();
 h+='<div class="card" style="margin-top:12px"><h3>ประวัติมื้ออาหาร '+tag(['tr','alerts'])+'</h3>'+
 (FD.ok===false?'<div class="note" style="color:var(--bad)">อ่านตาราง alerts ไม่ได้: '+esc(FD.err)+'</div>':FD.ok===null?'<div class="note">กำลังอ่าน…</div>':
  !ms.length?'<div class="note">ยังไม่มีมื้อจาก Gateway (รอเวลาตามตาราง หรือสั่ง meal ที่ console)</div>':
  '<div class="scroll"><table><tr><th>มื้อ</th><th>เวลา</th><th>ที่มา</th><th>สถานะ</th><th>รายละเอียด</th></tr>'+
  ms.slice(0,10).map(function(m){return'<tr><td>'+esc(m.id)+'</td><td>'+whenTxt(m.at)+'</td><td>'+esc(m.src)+'</td><td>'+tag(m.st)+'</td><td class="lbl">'+esc(m.why)+'</td></tr>'}).join('')+'</table></div>')+
 '<div class="note">"จ่ายแล้ว" = Gateway สั่ง servo หมุน 1 ส่วนแล้วเท่านั้น ไม่มีการชั่งน้ำหนัก จึงไม่ยืนยันว่าอาหารออกหรือปลากินแล้ว</div></div>';
 return h}
// Real feeding state from the gateway's alerts + this page's preview of the meal checks.
function feedCard(c,ok){var f=feedState(),e=f.ev,st;
 if(FD.ok===false)st=tag(['na','อ่านสถานะไม่ได้'])+' <span class="lbl">'+esc(FD.err)+'</span>';
 else if(f.maint)st=tag(['bad','โหมดบำรุงรักษา'])+' <span class="lbl">หยุดจ่ายอาหารระหว่างอัปเดตเฟิร์มแวร์</span>';
 else if(f.pause===null)st=tag(['na','ยังไม่ทราบสถานะ'])+' <span class="lbl">ยังไม่มีแจ้งเตือนเรื่องการจ่ายจาก Gateway</span>';
 else st=f.pause?tag(['bad','พักการจ่าย'])+' <span class="lbl">'+esc(e.title)+' · '+whenTxt(e.created_at)+'</span>':
  tag(['ok','เปิดจ่ายอัตโนมัติ'])+' <span class="lbl">'+esc(e.title)+' · '+whenTxt(e.created_at)+'</span>';
 return'<div class="card"><h3>การจ่ายอาหาร '+tag(['tr','alerts'])+'</h3>'+st+
 '<div class="lbl" style="margin-top:10px">ถ้าถึงมื้อตอนนี้ (ประเมินบนหน้านี้จากข้อมูลล่าสุด · Gateway ตรวจเองอีกครั้งตอนถึงมื้อ): '+
  (ok?tag(['ok','ผ่านทุกข้อ']):tag(['warn','จะพักมื้อ']))+'</div>'+
 '<div style="margin-top:6px">'+c.map(function(x){return'<div class="chk"><span style="color:var(--'+(x.ok?'ok':'bad')+')">'+(x.ok?'✓':'✕')+'</span><div>'+x.n+'<div class="lbl">'+x.d+'</div></div></div>'}).join('')+'</div>'+
 '<div class="note">สั่งงานที่ console ของ Gateway: <b>meal</b> จ่ายมื้อพร้อมตรวจ · <b>resume</b> เปิดจ่ายอีกครั้ง · <b>sched 08:00 18:00</b> ตั้งเวลา</div></div>'}
// Newest ai_results row. Score = Isolation Forest anomaly score (higher = stranger); above thr = anomaly.
function aiCard(){var r=A.row,a=aiState(),sc=r&&r.score!=null?Math.max(0,Math.min(1,r.score)):null,th=r&&r.thr!=null?r.thr:null;
 var st=a.k=='ok'?['ok','ปกติ']:a.k=='bad'?['bad','พบความผิดปกติ']:['na','AI ไม่พร้อม'];
 return'<div class="card"><h3>AI Anomaly Detection '+tag(['tr','ai_results'])+'</h3>'+
 '<div class="lbl">Isolation Forest '+(r&&/-esp32$/.test(r.model||'')?'บนบอร์ด Gateway (ESP32, E7)':'บน Laptop (ai/predict.py)')+' · การเปลี่ยนแปลงใน 10 นาทีของอุณหภูมิ, pH, EC (ความขุ่นใช้กฎต่ำกว่า 2.0 V)'+(r?' · '+esc(r.node_id)+' · โมเดล '+esc(r.model):'')+'</div>'+
 '<div style="display:flex;align-items:center;gap:12px;margin-top:8px"><div class="big">'+fx(r&&r.score,3)+'</div>'+tag(st)+'</div>'+
 (a.k=='ok'||a.k=='bad'?'':'<div class="lbl">'+esc(a.t)+'</div>')+
 '<div class="bar"><i style="left:0;width:'+(sc==null?0:sc*100)+'%;background:'+(a.k=='bad'?'var(--bad)':'var(--aqua)')+'"></i>'+(th==null?'':'<u style="left:calc('+th*100+'% - 2px)"></u>')+'</div>'+
 '<div class="sc"><span>0</span><span>เกณฑ์จาก validation '+fx(th,3)+'</span><span>1</span></div>'+
 '<div class="lbl" style="margin-top:6px">'+(r?'นาทีที่ให้คะแนน '+new Date(r.minute).toLocaleTimeString('th-TH',{hour:'2-digit',minute:'2-digit'})+' · ผลเมื่อ '+aiAge()+' วินาทีที่แล้ว (ใช้ได้ไม่เกิน '+AI_MAX_AGE_S+' วินาที)':'ยังไม่มีแถวในตาราง ai_results')+'</div>'+
 '<div class="note">เมื่อพบความผิดปกติหรือ AI ไม่พร้อม ระบบจะพักการจ่ายและแจ้งผู้ดูแล</div></div>'}
function prof(){var v=S.v,p=P[S.fish],rt=rng('t'),rp=rng('p');
 var h='<div class="g2"><div class="card"><h3>โปรไฟล์: '+p.n+' ('+p.en+')</h3><div class="lbl">'+p.tip+'</div>'+
 '<div style="margin-top:12px"><b>อุณหภูมิ</b> '+tag(rt)+bar(v.t,p.t,18,36,'°C')+'</div><div style="margin-top:18px"><b>pH</b> '+tag(rp)+bar(v.p,p.p,5,9,'')+'</div>'+
 '<div class="note">ช่วงเดียวกับที่ Gateway ใช้ตรวจก่อนจ่ายอาหาร (src/gateway/meal.cpp)</div></div>'+
 '<div class="card"><h3>ขอบเขตการแปลผล</h3>'+
 '<div class="chk"><span style="color:var(--ok)">✓</span><div>เทียบอุณหภูมิและ pH กับโปรไฟล์ที่เลือก<div class="lbl">แสดง เข้าเกณฑ์ที่วัดได้ / นอกเกณฑ์ / ข้อมูลไม่พอ</div></div></div>'+
 '<div class="chk"><span style="color:var(--tr)">~</span><div>EC และความขุ่นใช้ติดตามแนวโน้ม<div class="lbl">ไม่แปลง EC เป็น GH/KH</div></div></div>'+
 '<div class="chk"><span style="color:var(--bad)">✕</span><div>ไม่ได้วัดแอมโมเนีย ไนไตรต์ ออกซิเจนละลายน้ำ<div class="lbl">จึงไม่รับรองว่าปลาอยู่รอดหรือน้ำปลอดภัย</div></div></div></div></div>';
 h+='<div class="card" style="margin-top:12px"><h3>ผลชุดทดสอบ (กรอกเอง)</h3><div class="lbl">แยกจากค่าที่วัดอัตโนมัติ ใช้ประกอบการตรวจสอบเท่านั้น</div>'+
 '<div class="grid" style="margin-top:10px;align-items:end"><div><div class="lbl">แอมโมเนีย (ppm)</div><input id="tn" type="number" step="0.01" placeholder="0.00"></div><div><div class="lbl">ไนไตรต์ (ppm)</div><input id="tt" type="number" step="0.01" placeholder="0.00"></div><button class="btn pri" onclick="addT()">บันทึกพร้อมเวลา</button></div>'+
 (S.tests.length?'<div class="scroll"><table style="margin-top:10px"><tr><th>เวลา</th><th>แอมโมเนีย</th><th>ไนไตรต์</th><th>แหล่งที่มา</th></tr>'+S.tests.map(function(t){return'<tr><td>'+t.time+'</td><td>'+t.a+'</td><td>'+t.n+'</td><td>'+tag(['na','กรอกด้วยมือ'])+'</td></tr>'}).join('')+'</table></div>':'<div class="note">ยังไม่มีผลทดสอบ กรอกค่าด้านบนเพื่อบันทึก</div>')+'</div>';
 return h}
function addT(){var a=$('#tn').value,n=$('#tt').value;if(a===''&&n==='')return;S.tests.unshift({time:hm(),a:a||'-',n:n||'-'});render()}
var SEV={critical:['bad','วิกฤต'],warn:['warn','เตือน'],info:['tr','ข้อมูล']};
function whenTxt(iso){var d=new Date(iso),t=pad(d.getHours())+':'+pad(d.getMinutes())+':'+pad(d.getSeconds());
 return d.toDateString()==new Date().toDateString()?t:d.toLocaleDateString('th-TH',{day:'numeric',month:'short'})+' '+t}
function alr(){var a=S.alerts,l=AL.rows[0];
 var cloud=!CFG?'<div class="note">ไม่พบ dashboard/config.js</div>':AL.ok===false?'<div class="note" style="color:var(--bad)">อ่านตาราง alerts ไม่ได้: '+esc(AL.err)+'</div>':
  AL.ok===null?'<div class="note">กำลังอ่านตาราง alerts…</div>':!AL.rows.length?'<div class="note">ยังไม่มีแจ้งเตือนจาก Gateway</div>':
  AL.rows.map(function(x){var s=SEV[x.severity]||SEV.warn;
   return'<div class="al '+s[0]+'"><div><h4>'+esc(x.title)+'</h4><p>'+(x.detail?esc(x.detail)+'<br>':'')+tag(s)+' '+esc(x.node_id||'gateway')+' · '+esc(x.kind)+' · '+
    (x.discord_req!=null?'ส่ง Discord แล้ว':'ยังไม่ได้ส่ง Discord')+'</p></div><time>'+whenTxt(x.created_at)+'</time></div>'}).join('');
 var h='<div class="g2" style="margin-top:0"><div><h3 style="margin:0 0 8px">แจ้งเตือนจากระบบ '+tag(['tr','alerts'])+'</h3>'+cloud+'</div>'+
 '<div><h3 style="margin:0 0 8px">ข้อความ Discord ล่าสุด</h3>'+(l?'<div class="dc"><b>AquaFish</b> <span style="opacity:.6">'+whenTxt(l.created_at)+'</span><div style="margin-top:6px"><b>'+esc(l.title)+'</b></div><div>'+esc(l.detail||'')+'</div><div style="margin-top:6px;opacity:.7">'+esc((l.node_id||'gateway')+' · '+l.kind+' · '+l.severity)+'</div></div>'+
  (l.discord_req==null?'<div class="note">แถวนี้ยังไม่ได้ส่ง Discord (ไม่พบ webhook ใน Vault หรือส่งไม่สำเร็จ)</div>':''):'<div class="note">ยังไม่มีข้อความ</div>')+
 '<div class="note">แจ้งเตือนเมื่อ: พักหรือจ่ายมื้อไม่สำเร็จ (พร้อมเหตุผล) · AI พบความผิดปกติหรือไม่พร้อม · กดหยุด · เข้าโหมดบำรุงรักษา · ข้อมูลเก่า/เซนเซอร์หลุด · น้ำถึงแนวอันตรายของเซนเซอร์ความขุ่น</div>'+
 '<h3 style="margin:16px 0 8px">เหตุการณ์บนหน้านี้</h3>'+(a.length?a.map(function(x){return'<div class="al '+x.sev+'"><div><h4>'+x.t+'</h4><p>'+x.m+'</p></div><time>'+x.time+'</time></div>'}).join(''):'<div class="note">ยังไม่มีเหตุการณ์</div>')+
 '</div></div>';
 return h}
function render(){
 $('#usb').textContent=L.on?'ตัดการเชื่อมต่อ':'เชื่อมต่อบอร์ด (USB)';
 $('#foot').textContent=!CFG?'ไม่พบ dashboard/config.js: คัดลอก config.example.js แล้วใส่ URL และ publishable key':
  'ค่าเซนเซอร์อ่านจาก Supabase (ตาราง readings)'+(L.on?' ยกเว้นอุณหภูมิที่อ่านผ่าน USB':'')+' · ผล AI จากตาราง ai_results · แจ้งเตือนและมื้ออาหารจากตาราง alerts';
 var src=!CFG?'ไม่ได้ตั้งค่า Supabase':C.ok===false?'Supabase ออฟไลน์':C.ok?'Supabase'+(S.v.node?' · '+S.v.node:''):'กำลังเชื่อมต่อ Supabase';
 $('#conn').textContent=(L.on?'USB + ':'')+src+' · '+ageTxt();$('#dot').className='dot'+(stale()?' off':'');
 var day=Date.now()+C.skew-864e5; // badge: warn/critical cloud alerts of the last 24 h + this page's bad/warn events
 var nb=AL.rows.filter(function(a){return a.severity!='info'&&Date.parse(a.created_at)>day}).length+S.alerts.filter(function(a){return a.sev=='bad'||a.sev=='warn'}).length;
 $('#nav').innerHTML=[['dash','Dashboard'],['prof','Fish Profile'],['alr','แจ้งเตือน'],['flow','ตรวจข้อมูล']].map(function(t){return'<button class="'+(S.tab==t[0]?'on':'')+'" onclick="S.tab=\''+t[0]+'\';render();flowPull()">'+t[1]+(t[0]=='alr'&&nb?'<b>'+nb+'</b>':'')+'</button>'}).join('');
 $('#main').innerHTML=S.tab=='dash'?dash():S.tab=='prof'?prof():S.tab=='flow'?flow():alr()}
