# PocketGadget

Gadget บนบอร์ด Friend Robot HiFi 1.1 (ESP32-D0WDQ6, จอ OLED SSD1306 128x64, ปุ่ม `<` 13, `>` 14, BACK 25, OK 36,
buzzer 4) - ของเล่นจาก [RemoteLockKnob](../RemoteLockKnob) (ตัดรีโมทล็อกห้อง/WiFi/TLS และ Tamagotchi ออก)
+ รีโมทไฟ [RfidLamp](../RfidLamp) ผ่าน ESP-NOW + ระบบพักจอ

ไม่มี Bluetooth/MP3 แล้ว (ดู [BtMusicPlayer](../BtMusicPlayer) - พักไว้ บอร์ดนี้จอทับเสาอากาศ สัญญาณ BT ไปไม่ถึง)

## ติดตั้ง

- Library: **Adafruit SSD1306** + **Adafruit GFX** (Library Manager) - ไม่ต้องลงอะไรเพิ่ม
- Board: ESP32 Dev Module (esp32 core 3.3.x) · Partition Scheme: **Custom** (ใช้ `partitions.csv`:
  โปรแกรม 1.875MB + ที่เก็บนิยาย ~2MB) · เปลี่ยนบอร์ดไปมาแล้ว IDE มักรีเซ็ตกลับ Default ต้องตั้งใหม่
- `secrets.h` (ไม่บังคับ): copy จาก `secrets.h.example`
  - `LAMP_SECRET` ให้ตรงกับ RfidLamp (ไม่มี = โหมด Lamp ใช้รหัสตัวอย่าง จอขึ้น `no secrets`)
  - WiFi + GitHub token + repo นิยาย สำหรับ Reader (ไม่มี = Sync ไม่ได้ แต่อ่านของที่ Sync ไว้แล้วได้)
- คะแนนเกมใช้ NVS ชื่อเดิมของ RemoteLockKnob → flash ทับแล้วคะแนนเดิมยังอยู่

## หน้าจอ

ทุกหน้าใช้รูปแบบเดียวกัน: หัวเรื่อง + เส้นคั่น + แถบไฮไลต์ (`<` `>` เลื่อน, OK เลือก, BACK กลับ)
รายการยาวเกินจอมีเลขตำแหน่งมุมขวาบน (เช่น `3/16`) และลูกศรบอกว่ายังเลื่อนได้

| หน้า | รายละเอียด |
|---|---|
| **Home** | Games, Reader, Lamp, WiFi, Display, Screen off (Fisch ตัดออก 2026-12-03) |
| **Games** | Mini Dino, Pong, Flappy Block · Tic-Tac-Toe, Lights Out, Wire Connect · Draw mode, Slot Machine, Dice Roll, Rock Paper Scissors, Magic 8-Ball, DVD Bounce, Game of Life, GIF Player · Settings (จำตำแหน่งล่าสุด) |
| **Games > Settings** | Sound / Slot anim (โชว์ On/Off ในบรรทัด), ล้างคะแนน Dino/Pong/Flappy, Reset Slot credits, Clear drawing, Device Stats |
| **ยืนยัน** | ทุกคำสั่งล้างข้อมูล: โชว์สิ่งที่จะหาย (เช่น `High score: 1250`) · OK = ใช่, BACK = ไม่ |
| **Device Stats** | 5 หน้า: Lamp (MAC เครื่องนี้ + channel ไฟ), Session, High Scores, System, Library |
| **Reader** | ชื่อเรื่อง + Continue (อ่านต่อจากที่ค้าง) / Sync / รายชื่อตอน · อ่าน: `<` `>` เปลี่ยนหน้า (ข้ามตอนเอง), **กดค้าง = เลื่อนรัว** (10 หน้า/วิ, ค้างเกิน 2 วิ 50 หน้า/วิ, หยุดที่ขอบตอน), OK โชว์ตอน/หน้า, BACK กลับ · ดู [NovelReader](../NovelReader) |
| **WiFi** | `+ Scan & add` → เลือกวง → พิมพ์รหัส (`<` `>` เลือกตัวอักษร ค้าง = รัว, **`<` + `>` พร้อมกัน = กระโดดกลุ่ม abc → 123 → ABC → #+=**, OK ใส่, OK ค้าง = เสร็จ, BACK ลบ, BACK ค้าง = ยกเลิก) → ต่อได้จริงถึงบันทึก (5 วง) · OK ที่วงที่บันทึก = ลืม · ตอนต่อเน็ตจะสแกนแล้วลองเฉพาะวงที่อยู่ใกล้ เรียงตามสัญญาณ |
| **Lamp** | หลอดไฟ + ON/OFF · OK สลับ, `<` ปิด, `>` เปิด, BACK กลับ · หาไฟเองทุก channel |
| **Display** | Brightness: แถบเลื่อน 1-100% (`<` `>` ทีละ 5% ค้าง = รัว, เห็นผลทันที - 1% = มืดสุดที่จอทำได้) · Screen off: 15s/30s/1 min/5 min/Never (จำข้ามการรีสตาร์ท) |

**พักจอ:** ไม่ได้แตะเกินเวลาที่ตั้ง = ดับจอ (ทุกหน้า รวมระหว่างเล่นเกม) · จอดับอยู่กดปุ่มแรก = แค่ปลุกจอ
ไม่ทำคำสั่ง · Home > Screen off = ดับทันที

## โครงไฟล์

- `PocketGadget.ino` - Home, Display, พักจอ (ฝังใน `Button::isPressed` ที่ทุกเกมเรียก), drawList/confirmScreen
- `reader.h` - Reader: Sync จาก GitHub API (`github_ca.h` = root CA ของ GitHub) เก็บใน LittleFS อ่านออฟไลน์
- `lamp_remote.h` - โหมด Lamp (เปิดวิทยุตอนเข้า ปิดตอนออก) · `lamp_protocol.h` มี 3 สำเนา (ที่นี่, BtMusicPlayer, RfidLamp)
- `others_menu.h` - เมนู Games/Settings/Stats/Draw/GIF (ดัดแปลงจาก RemoteLockKnob)
- `wifi_setup.h` - ตั้ง WiFi บนบอร์ด + gadgetConnectWifi (ใช้ทั้ง Reader)
- `others_games_*.h` - เกม (copy จาก RemoteLockKnob ไม่ได้แก้) · Fisch ตัดออกแล้ว (ยังอยู่ใน RemoteLockKnob)

## สถานะ

ยังไม่ได้ compile และยังไม่ได้ทดสอบบนบอร์ด (2026-12-02)
