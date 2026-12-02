#!/usr/bin/env python3
"""วาดนิยายเป็นหน้าภาพ 128x64 ขาวดำ สำหรับ PocketGadget Reader (ESP32 + OLED)

ESP32 วาดภาษาไทยเองไม่ได้ (ไม่มีฟอนต์ไทย + สระ/วรรณยุกต์ต้องซ้อนให้ถูก) จึงวาดเป็นภาพไว้ก่อนที่นี่
ด้วย Pillow + libraqm (จัดวางอักษรไทยถูกต้อง) + pythainlp (ตัดคำไทยตอนขึ้นบรรทัดใหม่)

อินพุต:  chapters/*.txt   (เรียงตามชื่อไฟล์ - บรรทัดแรก = ชื่อตอน, ที่เหลือ = เนื้อหา, บรรทัดว่าง = ขึ้นย่อหน้า)
         book.txt         (ไม่บังคับ - บรรทัดแรก = ชื่อเรื่อง)
เอาต์พุต: out/index.bin    รายชื่อตอน (ดูรูปแบบใน write_index)
         out/chNNN.bin    แต่ละตอน = หน้าต่อกัน หน้าละ 1024 bytes (128x64, 1 bit/pixel, แถวละ 16 bytes,
                          บิตซ้ายสุด = MSB, 1 = สว่าง) = รูปแบบเดียวกับ Adafruit_GFX::drawBitmap
         out/preview/     ภาพ PNG ขยาย 3 เท่าของทุกหน้า ไว้ดูบนคอม (ESP32 ไม่ได้ใช้)

ใช้: python tools/render_pages.py [--font path/to/font] [--preview]
"""
import argparse
import binascii
import glob
import os
import re
import struct
import sys

from PIL import Image, ImageDraw, ImageFont, features
from pythainlp.tokenize import word_tokenize

W, H = 128, 64
FONT_SIZE = 12
LINE_PITCH = 16     # 4 บรรทัดต่อหน้า - ผลทดลองจริง: Loma 12px อ่านออก ~21-24 ตัวอักษรต่อบรรทัด
TOP = -3            # ขยับขึ้นเพราะ Loma มีที่ว่างเหนือตัวอักษรเผื่อวรรณยุกต์ซ้อนสระบน
LEFT = 1
LINES_PER_PAGE = 4
TITLE_H = 16        # แถบชื่อตอน/ชื่อเรื่อง 128x16 ใน index.bin (ให้ ESP32 โชว์ในรายชื่อตอน)
DEFAULT_FONTS = [
    "/usr/share/fonts/opentype/tlwg/Loma.otf",          # apt: fonts-tlwg-loma-otf
    "/usr/share/fonts/truetype/tlwg/Loma.ttf",
]
# ห้ามขึ้นต้นบรรทัด (ติดไปกับคำก่อนหน้าเสมอ)
NO_LINE_START = set("ๆฯ.,!?:;)]}”’…")


def load_font(path):
    if not features.check("raqm"):
        sys.exit("Pillow ไม่มี libraqm - วาดภาษาไทยไม่ถูก (สระ/วรรณยุกต์จะซ้อนผิด) ติดตั้ง libraqm แล้วลองใหม่")
    if path is None:
        path = next((p for p in DEFAULT_FONTS if os.path.exists(p)), None)
        if path is None:
            sys.exit("ไม่เจอฟอนต์ Loma - ติดตั้ง fonts-tlwg-loma-otf หรือใส่ --font")
    return ImageFont.truetype(path, FONT_SIZE, layout_engine=ImageFont.Layout.RAQM)


def tokens(text):
    """ตัดคำ แล้วรวม ๆ / วรรคตอนเข้ากับคำก่อนหน้า กันขึ้นต้นบรรทัด"""
    out = []
    for w in word_tokenize(text, engine="newmm", keep_whitespace=True):
        if out and w and (w[0] in NO_LINE_START) and not out[-1].isspace():
            out[-1] += w
        else:
            out.append(w)
    return out


def split_long(word, font, maxw):
    """คำเดียวยาวเกินบรรทัด (เช่น URL) -> หั่นตามกลุ่มอักษร ไม่แยกสระ/วรรณยุกต์ออกจากพยัญชนะ"""
    clusters = re.findall(r".[ัิ-ฺ็-๎]*", word)
    parts, cur = [], ""
    for c in clusters:
        if cur and font.getlength(cur + c) > maxw:
            parts.append(cur)
            cur = c
        else:
            cur += c
    if cur:
        parts.append(cur)
    return parts


def wrap_paragraph(text, font, maxw):
    lines, cur = [], ""
    for w in tokens(text):
        if not cur and w.isspace():
            continue  # ไม่ขึ้นบรรทัดด้วยช่องว่าง
        if font.getlength(cur + w) <= maxw:
            cur += w
            continue
        if cur.strip():
            lines.append(cur.rstrip())
        cur = "" if w.isspace() else w
        if cur and font.getlength(cur) > maxw:
            pieces = split_long(cur, font, maxw)
            lines.extend(pieces[:-1])
            cur = pieces[-1]
    if cur.strip():
        lines.append(cur.rstrip())
    return lines


def text_to_lines(body, font):
    lines = []
    paragraphs = re.split(r"\n\s*\n", body.strip())
    for i, para in enumerate(paragraphs):
        para = " ".join(l.strip() for l in para.splitlines() if l.strip())
        if not para:
            continue
        if i > 0:
            lines.append("")  # บรรทัดว่างคั่นย่อหน้า
        lines.extend(wrap_paragraph(para, font, W - LEFT * 2))
    return lines


def render_lines(lines, font):
    pages = []
    i = 0
    while i < len(lines):
        chunk = lines[i:i + LINES_PER_PAGE]
        while chunk and chunk[0] == "":  # ไม่เริ่มหน้าด้วยบรรทัดว่าง
            i += 1
            chunk = lines[i:i + LINES_PER_PAGE]
        if not chunk:
            break
        img = Image.new("1", (W, H), 0)
        d = ImageDraw.Draw(img)
        for n, line in enumerate(chunk):
            d.text((LEFT, TOP + n * LINE_PITCH), line, font=font, fill=1)
        pages.append(img)
        i += LINES_PER_PAGE
    return pages


def render_strip(text, font):
    """แถบ 128x16 สำหรับชื่อตอน/ชื่อเรื่อง - ยาวเกินตัดท้ายใส่ …"""
    t = text.strip()
    if font.getlength(t) > W - 2:
        while t and font.getlength(t + "…") > W - 2:
            t = t[:-1]
        t += "…"
    img = Image.new("1", (W, TITLE_H), 0)
    ImageDraw.Draw(img).text((LEFT, TOP), t, font=font, fill=1)
    return img


def write_index(path, book_title_img, chapters):
    """index.bin (little endian):
         "NVL1" | u16 จำนวนตอน | u16 0 | ชื่อเรื่อง 128x16 (256 bytes)
         ต่อตอน: u16 จำนวนหน้า | u16 0 | u32 crc32 ของ chNNN.bin | ชื่อตอน 128x16 (256 bytes)
       ESP32 ใช้ crc32 ดูว่าตอนไหนเปลี่ยน จะได้โหลดเฉพาะตอนนั้น"""
    with open(path, "wb") as f:
        f.write(b"NVL1" + struct.pack("<HH", len(chapters), 0) + book_title_img.tobytes())
        for pages, crc, title_img in chapters:
            f.write(struct.pack("<HHI", pages, 0, crc) + title_img.tobytes())


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--font")
    ap.add_argument("--src", default=".")
    ap.add_argument("--out", default="out")
    ap.add_argument("--preview", action="store_true", help="สร้าง PNG ทุกหน้าไว้ดูใน out/preview")
    a = ap.parse_args()

    font = load_font(a.font)
    os.makedirs(a.out, exist_ok=True)
    files = sorted(glob.glob(os.path.join(a.src, "chapters", "*.txt")))
    if not files:
        sys.exit("ไม่เจอไฟล์ใน chapters/*.txt")

    book_title = "นิยาย"
    book_file = os.path.join(a.src, "book.txt")
    if os.path.exists(book_file):
        with open(book_file, encoding="utf-8-sig") as f:
            book_title = f.readline().strip() or book_title

    chapters = []
    for n, path in enumerate(files, 1):
        with open(path, encoding="utf-8-sig") as f:
            raw = f.read().replace("\r\n", "\n")
        title, _, body = raw.partition("\n")
        pages = render_lines(text_to_lines(body, font), font)
        if not pages:
            pages = [Image.new("1", (W, H), 0)]
        data = b"".join(p.tobytes() for p in pages)
        with open(os.path.join(a.out, f"ch{n:03d}.bin"), "wb") as f:
            f.write(data)
        crc = binascii.crc32(data) & 0xFFFFFFFF
        chapters.append((len(pages), crc, render_strip(title, font)))
        print(f"ch{n:03d}: {title.strip()} - {len(pages)} หน้า")
        if a.preview:
            pdir = os.path.join(a.out, "preview")
            os.makedirs(pdir, exist_ok=True)
            for i, p in enumerate(pages, 1):
                p.convert("L").resize((W * 3, H * 3), Image.NEAREST).save(os.path.join(pdir, f"ch{n:03d}_p{i:03d}.png"))

    write_index(os.path.join(a.out, "index.bin"), render_strip(book_title, font), chapters)
    total = sum(c[0] for c in chapters)
    print(f"รวม {len(chapters)} ตอน {total} หน้า ({total} KB) -> {a.out}/")


if __name__ == "__main__":
    main()
