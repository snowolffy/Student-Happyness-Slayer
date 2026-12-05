# นิยายของฉัน (สำหรับ PocketGadget Reader)

repo นี้เก็บนิยาย - push แล้ว GitHub Actions วาดเป็นหน้าภาพ 128x64 ให้บอร์ด ESP32 ดาวน์โหลดไปอ่าน

## หลายเรื่อง

- เรื่องที่ 1 = `chapters/` + `book.txt` ที่ root (แบบเดิม)
- เรื่องถัดไป: สร้างโฟลเดอร์ `books/<ชื่ออังกฤษ>/` ข้างในมี `book.txt` (ชื่อเรื่อง) + `chapters/01.md`, ...
  เรียงตามชื่อโฟลเดอร์ · บนบอร์ด Reader จะขึ้นรายชื่อเรื่องก่อน (มีเรื่องเดียวเข้าเรื่องนั้นเลย)

## เขียนนิยาย

- 1 ตอน = 1 ไฟล์ใน `chapters/` ตั้งชื่อให้เรียงลำดับได้: `01.md`, `02.md`, ... (เกิน 99 ตอนใช้ `001.md`)
  ใช้ `.md` หรือ `.txt` ก็ได้ ปนกันได้
- **บรรทัดแรก = ชื่อตอน** (`.md` ใส่ `# ` นำหน้าได้) ที่เหลือคือเนื้อหา · เว้นบรรทัดว่าง = ขึ้นย่อหน้าใหม่
- `.md` รองรับ: `**ตัวหนา**`, `*ตัวเอียง*` (บนจอเป็นตัวปกติ - ไทยไม่มีตัวเอียง), `> ข้อความ` = กล่องแชท/ข้อความ
  (เส้นซ้าย + ย่อหน้าเข้า), `* * *` หรือ `---` = ตัดฉาก, ขึ้นบรรทัดใหม่ในย่อหน้า = ขึ้นบรรทัดใหม่จริง
- emoji / kaomoji ใช้ได้ (😀 🔥 ❤ ★ ♪ `(╯°□°)╯︵ ┻━┻` `ಠ_ಠ` `¯\_(ツ)_/¯`) - บนจอเป็นขาวดำ, emoji เล็กมาก
  บางตัวรายละเอียดหาย (😭 🙏) · ตัวที่ฟอนต์หลักไม่มีจะหยิบจาก Noto Emoji / Unifont (ตั้งได้ที่ `fallback` ใน render.conf)
- ชื่อเรื่อง: บรรทัดแรกของ `book.txt`
- บันทึกเป็น UTF-8 (Notepad / VS Code ปกติเป็นอยู่แล้ว)

push แล้วรอ ~1 นาที (ดูที่แท็บ **Actions**) → กด **Sync** ในเมนู Reader บนบอร์ด

ดูตัวอย่างหน้าก่อนโหลดลงบอร์ด: branch `pages` โฟลเดอร์ `preview/` (ภาพ PNG ทุกหน้า)

## ครั้งแรก

1. สร้าง repo ใหม่บน GitHub แบบ **Private** แล้วอัปโหลดไฟล์ทั้งหมดในโฟลเดอร์นี้ (รวม `.github/`)
2. push ครั้งแรกจะรัน Actions ให้เอง (หรือแท็บ Actions → Render pages → **Run workflow**) → จะได้ branch `pages`
   (ไม่ต้องตั้ง Workflow permissions - workflow ขอสิทธิ์เขียนเองใน `permissions:` ทดสอบแล้ว 2026-12-02)
3. สร้าง token ให้บอร์ด (อ่านอย่างเดียว เฉพาะ repo นี้):
   Settings (ของบัญชี) → Developer settings → Personal access tokens → **Fine-grained tokens** → Generate new token
   - Repository access: **Only select repositories** → เลือก repo นี้
   - Permissions → Repository permissions → **Contents: Read-only**
   - ใส่ token ใน `secrets.h` ของ PocketGadget (ไม่ต้องส่งให้ใคร)

## ลองวาดบนคอมเอง (ไม่บังคับ)

```bash
pip install pillow pythainlp
python tools/render_pages.py --preview
```
ได้ภาพเหมือนบน GitHub ทุกอย่าง (ใช้ฟอนต์ใน `fonts/` ตัวเดียวกัน) - Pillow บน Windows ต้องมี libraqm ถ้าไม่มีสคริปต์จะบอก

## เปลี่ยนฟอนต์ / ขนาด

แก้ `render.conf` แล้ว push (วาดใหม่ทั้งเรื่องให้เอง บอร์ดแค่ Sync ใหม่) - ค่าเริ่มต้นคือ **Noto Sans Thai 13px
ขาวดำล้วน 4 บรรทัด/หน้า** (เลือกจากการเทียบจริงบนจอ: ไม่มีหัว, ม/น ชัด) ฟอนต์อื่นให้ใส่ไฟล์ในโฟลเดอร์ `fonts/`
(ฟอนต์ไทยฟรีแบบ OFL เช่น Kanit, Prompt, IBM Plex Sans Thai จาก Google Fonts)
