# NovelReader8266

ตัวอ่านนิยายอย่างเดียวบน NodeMCU (ESP8266) + จอ SSD1306 128x64 + ปุ่ม 4 ปุ่ม (ต่อบน breadboard)
ใช้นิยายชุดเดียวกับ PocketGadget Reader (repo นิยาย branch `pages` - ดู [NovelReader](../NovelReader))

| อุปกรณ์ | NodeMCU |
|---|---|
| จอ | SDA→D2, SCL→D1, VCC→3V3, GND→G |
| ปุ่ม (อีกขาลง GND) | `<` D5, `>` D6, OK D7, BACK D3 (อย่ากดค้างตอนเสียบไฟ) |

- Board: NodeMCU 1.0 (ESP-12E) · Flash Size: **4MB (FS:2MB OTA:~1019KB)**
- Library: Adafruit SSD1306 + GFX · `secrets.h` จาก `secrets.h.example` (ค่าเดียวกับ PocketGadget)
- เมนูเรื่อง: Continue / Sync / Display (ความสว่าง 1-100%, เวลาดับจอ) / Screen off / ตอน · อ่าน: `<` `>` ค้าง = รัว
- HTTPS ด้วย BearSSL ต้องรับ buffer 16KB (GitHub ไม่รองรับ MFLN) - RAM ESP8266 พอดีๆ ถ้า Sync ขึ้น
  error ติดลบให้ดู `heap` ใน Serial

สถานะ: ยังไม่ได้ compile/ทดสอบ (2026-12-05)
