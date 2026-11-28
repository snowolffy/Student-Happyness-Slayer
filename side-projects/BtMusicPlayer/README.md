# BtMusicPlayer

เล่นเพลง MP3 ที่ฝังไว้ใน flash ของบอร์ด Friend Robot HiFi 1.1 (ESP32-D0WDQ6) ออกหูฟัง Bluetooth
เลือกหูฟังและควบคุมผ่านจอ OLED + ปุ่ม 4 ปุ่ม

## ติดตั้ง

1. Library แบบ zip (Sketch → Include Library → Add .ZIP Library...):
   - [ESP32-A2DP](https://github.com/pschatzmann/ESP32-A2DP)
   - [arduino-libhelix](https://github.com/pschatzmann/arduino-libhelix)
2. Library Manager: **Adafruit SSD1306** (กด Install All ให้ลง Adafruit GFX/BusIO ด้วย)
3. Tools → Partition Scheme → **Custom**
   - ESP32 core จะใช้ `partitions.csv` ในโฟลเดอร์นี้เอง (app 3.94MB แทน 3MB ของ Huge APP)
   - ต้องเลือก Custom เพราะ IDE เช็คขนาดโปรแกรมจากเมนู ถ้าเลือก Huge APP จะยังติดเพดาน 3MB
   - ตรวจว่าได้ผล: Serial ตอนบูตต้องขึ้น `free for sketch: 4128768`
   - ถ้าเมนูไม่มี Custom: ใช้ Huge APP ได้ แต่ที่ใส่เพลงจะน้อยลง ~960KB

## ปุ่ม

| หน้า | `<` / `>` | OK | BACK สั้น |
|---|---|---|---|
| เลือกอุปกรณ์ | เลื่อน | ต่อ | – |
| กำลังต่อ | – | – | ยกเลิก |
| เล่นเพลง | กดสั้น = เพลงก่อน/ถัดไป (`<` หลังเล่นเกิน 3 วิ = กลับต้นเพลง) · **กดค้าง = กรอ** | เล่น/หยุด | เมนู |
| เมนู | เลื่อน | เลือก | กลับหน้าเล่นเพลง |
| รายชื่อเพลง | เลื่อน | เล่นเพลงนั้น | กลับเมนู |
| ปรับเสียง | เบา/ดัง (ทีละ 5%) | เสร็จ | เสร็จ |

**กรอเพลง:** กด `<` / `>` ค้างเกิน 0.4 วิ จอจะโชว์ `<<` / `>>` กับเวลาที่จะไป (10 เท่า, ค้างเกิน 2 วิ เร่งเป็น 50 เท่า)
ปล่อยปุ่มแล้วกระโดดไปตรงนั้น · ใช้ได้กับ MP3 แบบ CBR (bitrate คงที่ - ไฟล์จากเว็บแปลง/`song2h.py` เป็นแบบนี้)

**BACK ค้าง 1 วิ** ในหน้าเล่นเพลง/เมนูทุกหน้า = รีสตาร์ทไปเลือกอุปกรณ์ใหม่ (หรือเลือก Change device ในเมนู)

เมนูมี: Song list, Volume, Mode (กด OK วน **Repeat all → Repeat one → Shuffle**), Change device
บนจอหน้าเล่นเพลงจะขึ้น `[1]` = Repeat one, `[S]` = Shuffle · โหมดสุ่มกด `<` ย้อนไปเพลงที่ฟังเมื่อกี้ได้ (จำ 16 เพลงล่าสุด)

## เพิ่มเพลง

เพลงต้องเป็น MP3 **44100, 22050 หรือ 11025 Hz** (22050/11025 บอร์ดขยายเป็น 44100 เองตอนเล่น) ดูวิธีใน `songs.h`

| ตั้งค่า | ~ขนาดต่อนาที | หมายเหตุ |
|---|---|---|
| 44100 Hz / 64 kbps mono | 480KB | คุณภาพดี |
| 44100 Hz / 48 kbps mono | 360KB | ยังดี |
| 22050 Hz / 32 kbps mono | 240KB | เสียงแหลมหายบ้าง ดีกว่า 44100/32 |
| 22050 Hz / 24 kbps mono | 180KB | ทึบขึ้น ยังฟังเป็นเพลงได้ |

- เว็บ: แปลงที่ online-audio-converter.com แล้วทำ .h ที่
  https://notisrac.github.io/FileToCArray/ (Treat as binary, uint8_t/byte, const)
- เครื่องที่มี ffmpeg: `python tools/song2h.py เพลง.mp3 song1 --rate 22050 --kbps 32` (ตัด ID3/รูปปกออกให้)

ไฟล์ `song<เลข>.h` ถูก gitignore ไว้ (เพลงจริงใหญ่และอาจมีลิขสิทธิ์) · `demo_jingle.h` (44.1k) กับ
`demo_jingle_22k.h` (22.05k) เป็นทำนองทดสอบที่สร้างขึ้นเอง ลบออกได้เมื่อไม่ต้องการ

## สถานะ (2026-11-28)

ทดสอบบนบอร์ดจริงแล้ว (Friend Robot HiFi 1.1 + หูฟัง H9, ESP32 core 3.3.7):
- ต่อหูฟังผ่านหน้าเลือกบนจอได้, เพลงจริง 4:10 (44100/48 kbps) เล่นลื่น, สลับเพลงได้
- partition Custom ได้ app 4128768 bytes, เพลง 22050 Hz เล่นความเร็ว/ระดับเสียงถูกต้อง
- เมนู / Song list / Mode (Repeat all, Repeat one, Shuffle) ใช้งานได้
- RAM ว่างหลังต่อหูฟังราว 46KB - ตัวถอด MP3 ต้องจองครั้งเดียวตอนบูตเท่านั้น (ดู ReusableMp3Decoder)

ข้อสังเกต: บูตครั้งแรกหลังเสียบไฟบางครั้งขึ้น `flash read err, 1000` แล้วรีสตาร์ทตัวเองจนบูตผ่าน (ไฟ/flash
ตอนเพิ่งจ่ายไฟ ไม่ใช่โค้ด) · `No core dump partition found!` ตอนบูตเป็นเรื่องปกติของ partitions.csv นี้
