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
function dash(){var v=S.v,p=P[S.fish],c=checks(),ok=allOk(),an=!stale()&&v.ai>=TH;
 var SIM=' '+tag(['na','จำลอง']),SRC=function(k){return tag(k=='t'&&L.on?['tr','USB']:['tr','Supabase'])};
 var cards=[['อุณหภูมิน้ำ',fx(v.t,1),'°C',rng('t'),'t','#0FB5C9','ช่วง '+p.t.join('–')+' °C'],
 ['pH',fx(v.p,2),'',rng('p'),'p','#0A6C8A','ช่วง '+p.p.join('–')],
 ['TDS (ค่าการนำไฟฟ้า)',fx(v.tds,0),'ppm',trend(S.h.tds),'tds','#1D6FB8','ใช้ติดตามการเปลี่ยนแปลง ไม่แปลงเป็น GH/KH'],
 ['ความขุ่น (แรงดันเซนเซอร์)',fx(v.tu,2),'V',trend(S.h.tu),'tu','#14996F','ค่าดิบจากเซนเซอร์ ไม่ใช่ NTU ใช้ดูแนวโน้ม']];
 var lv=stale()||v.lv==null?['na','ข้อมูลไม่พอ']:v.lv?['ok','ปกติ']:['bad','ผิดปกติ'];
 var fd=stale()||v.m==null?['na','ข้อมูลไม่พอ']:v.m>=10?['ok','เพียงพอ']:['warn','ใกล้หมด'];
 var h='<div class="grid">'+cards.map(function(x){return'<div class="card"><div class="lbl">'+x[0]+' '+SRC(x[4])+'</div><div class="big">'+x[1]+'<small>'+x[2]+'</small></div>'+tag(x[3])+spark(S.h[x[4]],x[5])+'<div class="lbl">'+x[6]+'</div></div>'}).join('')+
 '<div class="card"><div class="lbl">ระดับน้ำ (Gateway) '+SRC('lv')+'</div><div class="big" style="font-size:22px">'+(v.lv==null?'—':v.lv?'ถึงจุดกำหนด':'ต่ำกว่าจุดกำหนด')+'</div>'+tag(lv)+'<div class="lbl" style="margin-top:8px">SEN0204 ติดนอกผนังถัง</div></div>'+
 '<div class="card"><div class="lbl">อาหารในถังจ่าย '+SRC('m')+'</div><div class="big">'+fx(v.m,0)+'<small>g</small></div>'+tag(fd)+'<div class="lbl" style="margin-top:8px">Load cell + HX711</div></div></div>';
 h+='<div class="g2"><div class="card"><h3>AI Anomaly Detection'+SIM+'</h3><div class="lbl">Isolation Forest บน Laptop · ค่าปัจจุบัน + สถิติย้อนหลัง 10 นาที (อุณหภูมิ, pH, EC, ความขุ่น)</div>'+
 '<div style="display:flex;align-items:center;gap:12px;margin-top:8px"><div class="big">'+v.ai.toFixed(2)+'</div>'+(stale()?tag(['na','AI ไม่พร้อม']):an?tag(['bad','พบความผิดปกติ']):tag(['ok','ปกติ']))+'</div>'+
 '<div class="bar"><i style="left:0;width:'+(v.ai*100)+'%;background:'+(an?'var(--bad)':'var(--aqua)')+'"></i><u style="left:'+TH*100+'%"></u></div><div class="sc"><span>0</span><span>เกณฑ์ที่ตรึงหลัง validation '+TH.toFixed(2)+'</span><span>1</span></div>'+
 '<div class="note">เมื่อพบความผิดปกติ ระบบจะพักการจ่ายและแจ้งผู้ดูแล</div></div>'+
 '<div class="card"><h3>การจ่ายอาหาร'+SIM+'</h3>'+(S.paused?tag(['bad','พักการจ่าย'])+' <span class="lbl">'+S.reason+'</span>':ok?tag(['ok','พร้อมจ่ายมื้อถัดไป'])+' <span class="lbl">18:00 · 1 ส่วน</span>':tag(['warn','จะพักมื้อหากถึงเวลาตอนนี้']))+
 '<div style="margin-top:6px">'+c.map(function(x){return'<div class="chk"><span style="color:var(--'+(x.ok?'ok':'bad')+')">'+(x.ok?'✓':'✕')+'</span><div>'+x.n+'<div class="lbl">'+x.d+'</div></div></div>'}).join('')+'</div>'+
 '<div style="display:flex;gap:8px;margin-top:10px;flex-wrap:wrap"><button class="btn pri" onclick="meal()">จำลองถึงเวลามื้อ</button><button class="btn" onclick="resume()" '+(S.paused&&ok?'':'disabled')+'>ผู้ดูแลยืนยันเปิดจ่ายอัตโนมัติ</button></div></div></div>';
 h+='<div class="card" style="margin-top:12px"><h3>ประวัติมื้ออาหาร'+SIM+'</h3><div class="scroll"><table><tr><th>meal_id</th><th>เวลา</th><th>มวลก่อน (g)</th><th>มวลหลัง (g)</th><th>ลดลง (g)</th><th>สถานะ</th></tr>'+
 S.meals.slice(0,6).map(function(m){return'<tr><td>'+m.id+'</td><td>'+m.time+'</td><td>'+fx(m.b,1)+'</td><td>'+fx(m.a,1)+'</td><td>'+(m.b==null?'—':(m.b-m.a).toFixed(1))+'</td><td>'+tag(m.s=='จ่ายแล้ว'?['ok','จ่ายแล้ว']:['bad','พักมื้อ'])+'</td></tr>'}).join('')+'</table></div></div>';
 return h}
function prof(){var v=S.v,p=P[S.fish],rt=rng('t'),rp=rng('p');
 var h='<div class="g2"><div class="card"><h3>โปรไฟล์: '+p.n+' ('+p.en+')</h3><div class="lbl">'+p.tip+'</div>'+
 '<div style="margin-top:12px"><b>อุณหภูมิ</b> '+tag(rt)+bar(v.t,p.t,18,36,'°C')+'</div><div style="margin-top:18px"><b>pH</b> '+tag(rp)+bar(v.p,p.p,5,9,'')+'</div>'+
 '<div class="note">ช่วงค่าในหน้านี้เป็นตัวอย่างสำหรับจำลอง ระบบจริงใช้ช่วงอุณหภูมิและ pH จากเอกสาร OATA พร้อมแหล่งอ้างอิงและรุ่นข้อมูล</div></div>'+
 '<div class="card"><h3>ขอบเขตการแปลผล</h3>'+
 '<div class="chk"><span style="color:var(--ok)">✓</span><div>เทียบอุณหภูมิและ pH กับโปรไฟล์ที่เลือก<div class="lbl">แสดง เข้าเกณฑ์ที่วัดได้ / นอกเกณฑ์ / ข้อมูลไม่พอ</div></div></div>'+
 '<div class="chk"><span style="color:var(--tr)">~</span><div>EC และความขุ่นใช้ติดตามแนวโน้ม<div class="lbl">ไม่แปลง EC เป็น GH/KH</div></div></div>'+
 '<div class="chk"><span style="color:var(--bad)">✕</span><div>ไม่ได้วัดแอมโมเนีย ไนไตรต์ ออกซิเจนละลายน้ำ<div class="lbl">จึงไม่รับรองว่าปลาอยู่รอดหรือน้ำปลอดภัย</div></div></div></div></div>';
 h+='<div class="card" style="margin-top:12px"><h3>ผลชุดทดสอบ (กรอกเอง)</h3><div class="lbl">แยกจากค่าที่วัดอัตโนมัติ ใช้ประกอบการตรวจสอบเท่านั้น</div>'+
 '<div class="grid" style="margin-top:10px;align-items:end"><div><div class="lbl">แอมโมเนีย (ppm)</div><input id="tn" type="number" step="0.01" placeholder="0.00"></div><div><div class="lbl">ไนไตรต์ (ppm)</div><input id="tt" type="number" step="0.01" placeholder="0.00"></div><button class="btn pri" onclick="addT()">บันทึกพร้อมเวลา</button></div>'+
 (S.tests.length?'<div class="scroll"><table style="margin-top:10px"><tr><th>เวลา</th><th>แอมโมเนีย</th><th>ไนไตรต์</th><th>แหล่งที่มา</th></tr>'+S.tests.map(function(t){return'<tr><td>'+t.time+'</td><td>'+t.a+'</td><td>'+t.n+'</td><td>'+tag(['na','กรอกด้วยมือ'])+'</td></tr>'}).join('')+'</table></div>':'<div class="note">ยังไม่มีผลทดสอบ กรอกค่าด้านบนเพื่อบันทึก</div>')+'</div>';
 return h}
function addT(){var a=$('#tn').value,n=$('#tt').value;if(a===''&&n==='')return;S.tests.unshift({time:hm(),a:a||'-',n:n||'-'});render()}
function alr(){var a=S.alerts,l=a[0];
 var h='<div class="g2" style="margin-top:0"><div><h3 style="margin:0 0 8px">รายการแจ้งเตือน</h3>'+a.map(function(x){return'<div class="al '+x.sev+'"><div><h4>'+x.t+'</h4><p>'+x.m+'</p></div><time>'+x.time+'</time></div>'}).join('')+'</div>'+
 '<div><h3 style="margin:0 0 8px">ตัวอย่างข้อความ Discord</h3><div class="dc"><b>AquaFish Bot</b> <span style="opacity:.6">วันนี้ '+l.time+'</span><div style="margin-top:6px"><b>'+l.t+'</b></div><div>'+l.m+'</div><div style="margin-top:6px;opacity:.7">ชนิดปลา: '+P[S.fish].n+' · '+ageTxt()+' ·ดูรายละเอียดที่ Dashboard</div></div>'+
 '<div class="note">แจ้งเตือนเมื่อ: ค่านอกเกณฑ์ · AI พบความผิดปกติ · ข้อมูลเก่า/เซนเซอร์หลุด · อาหารใกล้หมด · พักหรือจ่ายมื้อ</div></div></div>';
 return h}
function render(){
 $('#usb').textContent=L.on?'ตัดการเชื่อมต่อ':'เชื่อมต่อบอร์ด (USB)';
 $('#foot').textContent=!CFG?'ไม่พบ dashboard/config.js: คัดลอก config.example.js แล้วใส่ URL และ publishable key':
  'ค่าเซนเซอร์อ่านจาก Supabase (ตาราง readings)'+(L.on?' ยกเว้นอุณหภูมิที่อ่านผ่าน USB':'')+' · AI มื้ออาหาร และแจ้งเตือนยังเป็นการจำลอง';
 var src=!CFG?'ไม่ได้ตั้งค่า Supabase':C.ok===false?'Supabase ออฟไลน์':C.ok?'Supabase'+(S.v.node?' · '+S.v.node:''):'กำลังเชื่อมต่อ Supabase';
 $('#conn').textContent=(L.on?'USB + ':'')+src+' · '+ageTxt();$('#dot').className='dot'+(stale()?' off':'');
 var nb=S.alerts.filter(function(a){return a.sev=='bad'||a.sev=='warn'}).length;
 $('#nav').innerHTML=[['dash','Dashboard'],['prof','Fish Profile'],['alr','แจ้งเตือน']].map(function(t){return'<button class="'+(S.tab==t[0]?'on':'')+'" onclick="S.tab=\''+t[0]+'\';render()">'+t[1]+(t[0]=='alr'&&nb?'<b>'+nb+'</b>':'')+'</button>'}).join('');
 $('#scs').innerHTML=Object.keys(SC).map(function(k){return'<button class="'+(S.sc==k?'on':'')+'" onclick="setSc(\''+k+'\')">'+SC[k]+'</button>'}).join(' ');
 $('#main').innerHTML=S.tab=='dash'?dash():S.tab=='prof'?prof():alr()}
