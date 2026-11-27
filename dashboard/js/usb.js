// Reads live water temperature from a board over USB (Web Serial).
// ---- Live data from the board over USB (Web Serial, Chrome/Edge only) ----
// Reads the lines the firmware prints, e.g. "temp: 27.31 C".
var L={on:false,stop:false,rd:null,t:null,tAt:0,err:false};
function tLost(){return L.on&&(L.err||L.t===null||Date.now()-L.tAt>10000)}
function onLine(s){var m=/temp:\s*(-?\d+(?:\.\d+)?)\s*C/.exec(s);
 if(m){L.t=parseFloat(m[1]);L.tAt=Date.now();L.err=false;return}
 if(/probe not found/.test(s)){if(!L.err)add('bad','ไม่พบโพรบอุณหภูมิ','DS18B20 ไม่ตอบสนอง ตรวจสายและตัวต้านทาน pull-up');L.err=true}}
async function usb(){
 if(L.on){L.stop=true;try{await L.rd.cancel()}catch(e){}return}
 if(!('serial' in navigator)){alert('เบราว์เซอร์นี้ไม่รองรับ Web Serial กรุณาเปิดด้วย Chrome หรือ Edge บนคอมพิวเตอร์');return}
 var port;try{port=await navigator.serial.requestPort()}catch(e){return}
 try{await port.open({baudRate:115200})}catch(e){alert('เปิดพอร์ตไม่ได้ ปิด Serial Monitor ก่อนแล้วลองใหม่\n'+e.message);return}
 L.on=true;L.stop=false;L.t=null;L.tAt=Date.now();L.err=false;
 add('tr','เชื่อมต่อบอร์ดผ่าน USB','อ่านอุณหภูมิจริงจาก DS18B20 ที่ 115200 baud');render();
 var dec=new TextDecoder(),buf='';
 try{L.rd=port.readable.getReader();
  while(!L.stop){var r=await L.rd.read();if(r.done)break;buf+=dec.decode(r.value,{stream:true});var a=buf.split('\n');buf=a.pop();a.forEach(onLine)}
 }catch(e){add('bad','การเชื่อมต่อ USB หลุด',e.message)}
 try{L.rd.releaseLock();await port.close()}catch(e){}
 L.on=false;add('tr','ตัดการเชื่อมต่อบอร์ด','อุณหภูมิกลับไปใช้ค่าจาก Supabase');pull()}
