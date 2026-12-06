// Start-up: start the timers. Loaded last.
if(!CFG)add('bad','ไม่พบการตั้งค่า Supabase','สร้าง dashboard/config.js จาก config.example.js');
render();pull();setInterval(pull,5000);setInterval(flowPull,5000);setInterval(tick,1000);
