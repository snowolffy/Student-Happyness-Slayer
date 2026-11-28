# BtMusicPlayer

เล่นเพลง MP3 ที่ฝังไว้ใน flash ของบอร์ด Friend Robot HiFi 1.1 (ESP32-D0WDQ6) ออกหูฟัง Bluetooth
เลือกหูฟังและควบคุมผ่านจอ OLED + ปุ่ม 4 ปุ่ม

## ติดตั้ง

1. Library แบบ zip (Sketch → Include Library → Add .ZIP Library...):
   - [ESP32-A2DP](https://github.com/pschatzmann/ESP32-A2DP)
   - [arduino-libhelix](https://github.com/pschatzmann/arduino-libhelix)
2. Library Manager: **Adafruit SSD1306** (กด Install All ให้ลง Adafruit GFX/BusIO ด้วย)
3. Tools → Partition Scheme → **Huge APP (3MB No OTA/1MB SPIFFS)**

## ปุ่ม

| หน้า | `<` / `>` | OK | BACK |
|---|---|---|---|
| เลือกอุปกรณ์ | เลื่อน | ต่อ | – |
| กำลังต่อ | – | – | ยกเลิก |
| เล่นเพลง | เพลงก่อน/ถัดไป (`<` หลังเล่นเกิน 3 วิ = กลับต้นเพลง) | เล่น/หยุด | สั้น = ปรับเสียง, ค้าง 1 วิ = เลือกอุปกรณ์ใหม่ |
| ปรับเสียง | เบา/ดัง | ออก | ออก |

เพลงจบแล้วเล่นเพลงถัดไปเอง วนกลับเพลงแรกเมื่อจบเพลงสุดท้าย

## เพิ่มเพลง

เพลงต้องเป็น **MP3 44100 Hz** (แนะนำ mono 64 kbps ≈ 480KB/นาที) ดูวิธีใน `songs.h`

- เว็บ: แปลงที่ online-audio-converter.com (64 kbps, 44100 Hz, mono) แล้วทำ .h ที่
  https://notisrac.github.io/FileToCArray/ (Treat as binary, uint8_t, const)
- เครื่องที่มี ffmpeg: `python tools/song2h.py เพลง.mp3 song1` (ตัด ID3/รูปปกออกให้ ประหยัดที่)

`demo_jingle.h` เป็นทำนองทดสอบ 6 วินาทีที่สร้างขึ้นเอง ลบออกได้เมื่อมีเพลงจริงแล้ว
