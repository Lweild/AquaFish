// Fish profiles, constants, shared state S and small helpers. Loaded first.
var $=function(s){return document.querySelector(s)};
var CFG=window.AQUAFISH_CONFIG||null;
var P={betta:{n:'ปลากัด',en:'Betta',t:[24,30],p:[6.0,7.5],tip:'เลี้ยงทีละตัว ไม่ประเมินการเลี้ยงรวม'},guppy:{n:'ปลาหางนกยูง',en:'Guppy',t:[22,28],p:[6.8,7.8],tip:'ประเมินทีละชนิด ไม่ประเมินการเลี้ยงรวม'}};
var pad=function(n){return String(n).padStart(2,'0')};
var hm=function(){var d=new Date();return pad(d.getHours())+':'+pad(d.getMinutes())+':'+pad(d.getSeconds())};
var fx=function(x,d){return x==null?'—':Number(x).toFixed(d)};
var esc=function(s){return String(s).replace(/[&<>"']/g,function(c){return'&#'+c.charCodeAt(0)+';'})};
// v = newest reading. null means "no value" (column empty or nothing received yet).
var S={tab:'dash',fish:'betta',paused:false,reason:'',mc:2,
 v:{t:null,p:null,tds:null,tu:null,lv:null,age:Infinity,node:''},h:{t:[],p:[],tds:[],tu:[]},
 alerts:[], // events seen by this page only (connection, AI changes, simulated meals); cloud alerts are AL.rows
 meals:[{id:'M-0001',time:'08:00',s:'จ่ายแล้ว'},{id:'M-0002',time:'18:00 (เมื่อวาน)',s:'จ่ายแล้ว'}],
 tests:[]};
function add(sev,t,m){S.alerts.unshift({sev:sev,t:t,m:m,time:hm()});S.alerts=S.alerts.slice(0,30)}
