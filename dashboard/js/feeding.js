// Feeding rules: profile checks, the 4 pre-meal checks, pause/resume. AI comes from ai_results (supabase.js).
function inR(x,r){return x>=r[0]&&x<=r[1]}
function stale(){return S.v.age>60}
function rng(k){var p=P[S.fish],v=S.v;if(stale())return['na','ข้อมูลไม่พอ'];if(k=='t'&&tLost())return['na','ไม่มีค่าจากเซนเซอร์'];if(v[k]==null)return['na','ไม่มีค่า'];return inR(v[k],k=='t'?p.t:p.p)?['ok','เข้าเกณฑ์ที่วัดได้']:['bad','นอกเกณฑ์']}
function checks(){var p=P[S.fish],v=S.v;var r=[rng('t'),rng('p')];
 return[{n:'ข้อมูลสด (ไม่เกิน 60 วินาที)',ok:!stale(),d:ageTxt()},
 {n:'ค่าอยู่ในช่วงโปรไฟล์'+p.n,ok:r[0][0]=='ok'&&r[1][0]=='ok',d:'อุณหภูมิ: '+r[0][1]+' · pH: '+r[1][1]},
 {n:'ระดับน้ำต่ำกว่าแนวอันตรายของเซนเซอร์ความขุ่น',ok:!stale()&&v.lv===true,d:v.lv==null?'ไม่มีค่า':v.lv?'น้ำยังไม่ถึงส่วนบนของเซนเซอร์':'น้ำถึงแนวอันตราย เซนเซอร์ความขุ่นเสี่ยงโดนน้ำ'},
 aiCheck()]}
function aiCheck(){var a=aiState(),r=A.row;
 return{n:'AI Anomaly Detection พร้อมและปกติ',ok:a.k=='ok',
  d:a.t+(r&&r.score!=null?' · คะแนน '+fx(r.score,3)+' (เกณฑ์ '+fx(r.thr,3)+')':'')+(r?' · ผลเมื่อ '+aiAge()+' วินาทีที่แล้ว':'')}}
function allOk(){return checks().every(function(c){return c.ok})}
function resume(){if(!allOk())return;S.paused=false;S.reason='';add('tr','ผู้ดูแลเปิดการจ่ายอัตโนมัติอีกครั้ง','ตรวจเงื่อนไขทุกข้อผ่านแล้ว');render()}
function meal(){var id='M-'+pad(++S.mc).padStart(4,'0');var t=pad(new Date().getHours())+':'+pad(new Date().getMinutes());
 var bad=checks().filter(function(c){return!c.ok}).map(function(c){return c.n});
 if(S.paused||bad.length){var why=S.paused&&!bad.length?'ถูกพักไว้ รอผู้ดูแลยืนยัน':bad.join(', ');S.paused=true;S.reason=why;
  S.meals.unshift({id:id,time:t,s:'พักมื้อ'});add('bad','พักมื้อ '+id,'เหตุผล: '+why+' · ต้องตรวจสอบก่อนเปิดจ่ายอัตโนมัติอีกครั้ง')}
 else{S.meals.unshift({id:id,time:t,s:'จ่ายแล้ว'});add('ok','สั่งจ่ายอาหาร '+id,'Servo หมุนช่องตวง 1 ส่วน (ไม่มีการชั่งน้ำหนัก จึงยืนยันได้แค่ว่าสั่งจ่ายแล้ว ไม่ยืนยันว่าอาหารออกหรือปลากินแล้ว)')}
 render()}
// Runs every second: ages the newest reading and the AI result (an old AI row turns "not ready").
function tick(){var v=S.v;
 if(L.on&&L.t!==null)v.t=L.t;
 v.age=age();aiEvents();
 if(S.tab=='dash'||!(document.activeElement&&document.activeElement.tagName=='INPUT'))render();}
