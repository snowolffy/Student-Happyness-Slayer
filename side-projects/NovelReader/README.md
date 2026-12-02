# NovelReader

อ่านนิยายที่เขียนเองบน PocketGadget (ESP32 + OLED 128x64) - นิยายอยู่ใน GitHub repo ส่วนตัว

```
คุณเขียน chapters/01.txt ──push──► repo นิยาย (private)
                                     │ GitHub Actions: วาดทุกหน้าเป็นภาพ 128x64 (Noto Sans Thai)
                                     ▼
                                   branch "pages" (index.bin + chNNN.bin + preview/*.png)
                                     │ PocketGadget > Reader > Sync (WiFi + token อ่านอย่างเดียว)
                                     ▼
                                   LittleFS บนบอร์ด → อ่านออฟไลน์ จำหน้าที่อ่านค้าง
```

ทำไมวาดเป็นภาพ: ESP32 ไม่มีฟอนต์ไทย และสระ/วรรณยุกต์ต้องซ้อนให้ถูก (ปั้น ตั้ง กั๊ก) - วาดบนเครื่องที่มี
libraqm + ตัดคำด้วย pythainlp ได้ถูกต้อง 100% บอร์ดแค่แสดงภาพ

- `novel-repo-template/` - copy ทั้งโฟลเดอร์ไปเป็น repo นิยายใหม่ (ดู README ในนั้น)
- ฝั่งบอร์ด: `../PocketGadget/reader.h`

หน้าละ 4 บรรทัด ~87 ตัวอักษรต่อหน้า (Noto Sans Thai 13px ขาวดำล้วน - เปลี่ยนได้ใน `render.conf`) ·
ที่เก็บบนบอร์ด ~2000 หน้า (~170,000 ตัวอักษร)

เลือกฟอนต์ (2026-12-02): เทียบบนจอ 128x64 จริง - Loma (มีหัว), Sarabun (มีหัว ต้อง 16px ได้แค่ 3 บรรทัด),
ฟอนต์ไม่มีหัว 9 ตัว → Noto Sans Thai 13px ได้ 4 บรรทัดและ ม/น ชัด (IBM Plex Sans Thai 11px ได้ตัวอักษรมากกว่า
แต่ ม ดูเป็น บ ที่ขนาดนี้ แก้ด้วยวิธีวาดไม่ได้)

## สถานะ (2026-12-02)

- ทดสอบแล้ว: `render_pages.py` วาดตัวอย่างไทยปนอังกฤษ/URL/คำยาก ได้ถูกต้อง (Linux, Pillow+raqm), อ่าน .bin
  กลับแบบเดียวกับ drawBitmap ได้ภาพเดิม
- ยังไม่ได้ทดสอบ: GitHub Actions workflow (ยังไม่ได้รันบน GitHub), reader.h บนบอร์ด (ยังไม่ได้ compile)
