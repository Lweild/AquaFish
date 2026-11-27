// Feeding rules: profile checks, the 5 pre-meal checks, pause/resume, simulated AI.
function inR(x,r){return x>=r[0]&&x<=r[1]}
function stale(){return S.v.age>60}
function rng(k){var p=P[S.fish],v=S.v;if(stale())return['na','ข้อมูลไม่พอ'];if(k=='t'&&tLost())return['na','ไม่มีค่าจากเซนเซอร์'];if(v[k]==null)return['na','ไม่มีค่า'];return inR(v[k],k=='t'?p.t:p.p)?['ok','เข้าเกณฑ์ที่วัดได้']:['bad','นอกเกณฑ์']}
function checks(){var p=P[S.fish],v=S.v;var r=[rng('t'),rng('p')];
 return[{n:'ข้อมูลสด (ไม่เกิน 60 วินาที)',ok:!stale(),d:ageTxt()},
 {n:'ค่าอยู่ในช่วงโปรไฟล์'+p.n,ok:r[0][0]=='ok'&&r[1][0]=='ok',d:'อุณหภูมิ: '+r[0][1]+' · pH: '+r[1][1]},
 {n:'ระดับน้ำถึงจุดกำหนด',ok:!stale()&&v.lv===true,d:v.lv==null?'ไม่มีค่า':v.lv?'เซนเซอร์ SEN0204 ตรวจพบน้ำ':'น้ำต่ำกว่าจุดกำหนด'},
 {n:'อาหารคงเหลือในถังจ่าย',ok:!stale()&&v.m!=null&&v.m>=10,d:v.m==null?'ไม่มีค่า':v.m.toFixed(1)+' g (ขั้นต่ำ 10 g)'},
 {n:'AI Anomaly Detection พร้อมและปกติ',ok:!stale()&&v.ai<TH,d:stale()?'AI ไม่พร้อม (ไม่มีข้อมูลล่าสุด)':'คะแนน '+v.ai.toFixed(2)+' (เกณฑ์ '+TH.toFixed(2)+')'}]}
function allOk(){return checks().every(function(c){return c.ok})}
function setSc(k){if(k==S.sc)return;S.sc=k;
 var m={ai:['bad','AI พบความผิดปกติ — พักการจ่าย (จำลอง)','Isolation Forest คะแนนเกินเกณฑ์'],
 normal:['ok','AI กลับสู่ภาวะปกติ (จำลอง)','ผู้ดูแลยังต้องยืนยันเปิดการจ่ายอัตโนมัติหากถูกพักไว้']}[k];
 add(m[0],m[1],m[2]);
 if(k=='ai'){S.paused=true;S.reason='AI พบความผิดปกติ'}
 render();}
function resume(){if(!allOk())return;S.paused=false;S.reason='';add('tr','ผู้ดูแลเปิดการจ่ายอัตโนมัติอีกครั้ง','ตรวจเงื่อนไขทั้ง 5 ข้อผ่านแล้ว');render()}
function meal(){var id='M-'+pad(++S.mc).padStart(4,'0');var v=S.v;var t=pad(new Date().getHours())+':'+pad(new Date().getMinutes());
 var bad=checks().filter(function(c){return!c.ok}).map(function(c){return c.n});
 if(S.paused||bad.length){var why=S.paused&&!bad.length?'ถูกพักไว้ รอผู้ดูแลยืนยัน':bad.join(', ');S.paused=true;S.reason=why;
  S.meals.unshift({id:id,time:t,b:v.m,a:v.m,s:'พักมื้อ'});add('bad','พักมื้อ '+id,'เหตุผล: '+why+' · ต้องตรวจสอบก่อนเปิดจ่ายอัตโนมัติอีกครั้ง')}
 else{var d=2+Math.random()*.3,b=v.m;S.meals.unshift({id:id,time:t,b:b,a:b-d,s:'จ่ายแล้ว'});add('ok','จ่ายอาหารสำเร็จ '+id,'มวลลดลง '+d.toFixed(1)+' g (แสดงว่าอาหารออกจากถังจ่าย ไม่ยืนยันว่าปลากินแล้ว)')}
 render()}
// Runs every second: ages the newest reading and moves the (still simulated) AI score.
function tick(){var v=S.v,tg=S.sc=='ai'?.82:.28;
 v.ai=Math.max(.05,Math.min(.97,v.ai+(tg-v.ai)*.3+(Math.random()-.5)*.02));
 if(L.on&&L.t!==null)v.t=L.t;
 v.age=age();
 if(S.tab=='dash'||!(document.activeElement&&document.activeElement.tagName=='INPUT'))render();}
