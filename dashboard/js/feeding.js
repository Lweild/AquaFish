// Feeding: the gateway's pre-meal checks re-done on this page (preview only: the gateway decides),
// plus the real feeding state and meal history from its alerts. AI comes from ai_results (supabase.js).
var TURBIDITY_MIN_V=2.0; // same rule as TURBIDITY_MIN_V in src/gateway/meal.cpp
function inR(x,r){return x>=r[0]&&x<=r[1]}
function stale(){return S.v.age>60}
function rng(k){var p=P[S.fish],v=S.v;if(stale())return['na','ข้อมูลไม่พอ'];if(k=='t'&&tLost())return['na','ไม่มีค่าจากเซนเซอร์'];if(v[k]==null)return['na','ไม่มีค่า'];return inR(v[k],k=='t'?p.t:p.p)?['ok','เข้าเกณฑ์ที่วัดได้']:['bad','นอกเกณฑ์']}
function checks(){var p=P[S.fish],v=S.v;var r=[rng('t'),rng('p')];
 return[{n:'ข้อมูลสด (ไม่เกิน 60 วินาที)',ok:!stale(),d:ageTxt()},
 {n:'ค่าอยู่ในช่วงโปรไฟล์'+p.n,ok:r[0][0]=='ok'&&r[1][0]=='ok',d:'อุณหภูมิ: '+r[0][1]+' · pH: '+r[1][1]},
 {n:'ระดับน้ำต่ำกว่าแนวอันตรายของเซนเซอร์ความขุ่น',ok:!stale()&&v.lv===true,d:v.lv==null?'ไม่มีค่า':v.lv?'น้ำยังไม่ถึงส่วนบนของเซนเซอร์':'น้ำถึงแนวอันตราย เซนเซอร์ความขุ่นเสี่ยงโดนน้ำ'},
 {n:'น้ำไม่ขุ่นมาก (ความขุ่นอย่างน้อย '+TURBIDITY_MIN_V.toFixed(1)+' V)',ok:!stale()&&v.tu!=null&&v.tu>=TURBIDITY_MIN_V,d:v.tu==null?'ไม่มีค่า':'ตอนนี้ '+fx(v.tu,2)+' V'+(v.tu<TURBIDITY_MIN_V?' (ต่ำกว่า = ขุ่นมาก)':'')},
 aiCheck()]}
function aiCheck(){var a=aiState(),r=A.row;
 return{n:'AI Anomaly Detection พร้อมและปกติ',ok:a.k=='ok',
  d:a.t+(r&&r.score!=null?' · คะแนน '+fx(r.score,3)+' (เกณฑ์ '+fx(r.thr,3)+')':'')+(r?' · ผลเมื่อ '+aiAge()+' วินาทีที่แล้ว':'')}}
function allOk(){return checks().every(function(c){return c.ok})}
// ---- Real feeding state, from the gateway's alerts rows (FD.rows, newest first) ----
// Paused = the newest event that changes the pause says so. resume and a served meal mean
// "enabled"; stop, a skipped / failed / cut-off meal and "restarted, still paused" mean
// "paused". A meal skipped only because of maintenance mode does not pause (control.cpp).
function feedState(){var rows=FD.rows,m=null,p=null;
 for(var i=0;i<rows.length;i++){var r=rows[i];
  if(r.kind=='maintenance'){if(!m)m=r;continue}
  if(p||r.kind=='meal_missed'||(r.kind=='meal_skipped'&&/maintenance mode/.test(r.detail||'')))continue;
  p=r}
 return{maint:!!m&&/ON/.test(m.title),pause:!p?null:(p.kind=='resume'||p.kind=='meal_done')?false:true,ev:p}}
var MEAL_ST={meal_done:['ok','จ่ายแล้ว'],meal_skipped:['bad','พักมื้อ'],meal_missed:['warn','พลาดเวลา'],meal_interrupted:['bad','ถูกตัดกลางคัน'],meal_error:['bad','ขัดข้อง']};
// One row per meal: "Meal #12 skipped" + detail "scheduled 08:00 meal · <why>".
function mealRows(){return FD.rows.filter(function(r){return MEAL_ST[r.kind]}).map(function(r){
 var id=/#(\d+)/.exec(r.title),d=r.detail||'',k=d.indexOf(' meal · ');
 return{id:id?'#'+id[1]:'—',at:r.created_at,src:k>0?d.slice(0,k):'—',why:k>0?d.slice(k+8):d,st:MEAL_ST[r.kind]}})}
// Runs every second: ages the newest reading and the AI result (an old AI row turns "not ready").
function tick(){var v=S.v;
 if(L.on&&L.t!==null)v.t=L.t;
 v.age=age();aiEvents();
 if(S.tab=='dash'||!(document.activeElement&&document.activeElement.tagName=='INPUT'))render();}
