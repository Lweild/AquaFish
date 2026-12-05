// Start-up: hook up the fish selector and start the timers. Loaded last.
$('#fish').onchange=function(e){S.fish=e.target.value;add('tr','เปลี่ยนโปรไฟล์เป็น'+P[S.fish].n,'ใช้ช่วงอุณหภูมิและ pH ของ'+P[S.fish].n);render()};
if(!CFG)add('bad','ไม่พบการตั้งค่า Supabase','สร้าง dashboard/config.js จาก config.example.js');
render();pull();setInterval(pull,5000);setInterval(flowPull,5000);setInterval(tick,1000);
