# RemoteLockKnob

Firmware ESP32 + จอ OLED SSD1306 128x64 (I2C) แยกเป็นโปรเจคอิสระจาก OnionProcOparetor
ไม่อยู่ใน .NET solution, ไม่ผ่าน MSI, และกติกา WP/roadmap ของโปรเจคหลักไม่ครอบคลุมโฟลเดอร์นี้

## ทำอะไรได้

- ปุ่ม `<` / `>` เลือก LOCK / UNLOCK แล้วกด OK เพื่อยิงคำสั่งไปหา RemoteBridge ผ่าน Tailscale Funnel
  (จุดเดียวที่ยังเชื่อมกับโปรเจคหลัก ผ่าน HTTPS เท่านั้น ไม่มีโค้ดร่วมกัน)
- WiFi หลายเครือข่ายพร้อม fallback และ auto-reconnect, กด BACK เข้าเมนู WiFi ได้ตลอด
- เมนู Others: เกม Fisch, มินิเกม (board / arcade / casual), tamagotchi

## ฮาร์ดแวร์

| ขา | หน้าที่ |
|---|---|
| GPIO13 | `<` |
| GPIO14 | `>` |
| GPIO25 | BACK / เมนู WiFi |
| GPIO4 | buzzer (active buzzer TMB12A05) |
| GPIO36 | OK / ยืนยัน (input-only ไม่มี pull-up ในตัว ต้องมี pull-up ภายนอก) |

ห้ามใช้ GPIO12 เพราะเป็น strapping pin และทดสอบแล้วว่าทำให้บอร์ดบูตไม่ติด

## Build

1. ลง library `Adafruit SSD1306` และ `Adafruit GFX Library`
2. copy `secrets.h.example` เป็น `secrets.h` แล้วใส่ค่าจริง (`secrets.h` ถูก gitignore)
3. เปิด `RemoteLockKnob.ino` ใน Arduino IDE (ชื่อโฟลเดอร์ต้องตรงกับชื่อ .ino) แล้ว upload

แผนผังไฟล์: `RemoteLockKnob.ino` = ตัวหลัก (ปุ่ม/จอ/WiFi/RemoteBridge), `others_*.h` = เมนูและมินิเกม,
`fisch_*.h` + `gif_fisch_loading.h` = เกม Fisch, `pet_sprites.h` = sprite ของ tamagotchi
