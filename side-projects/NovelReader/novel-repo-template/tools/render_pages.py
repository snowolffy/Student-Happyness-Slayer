#!/usr/bin/env python3
"""วาดนิยายเป็นหน้าภาพ 128x64 ขาวดำ สำหรับ PocketGadget Reader (ESP32 + OLED)

ESP32 วาดภาษาไทยเองไม่ได้ (ไม่มีฟอนต์ไทย + สระ/วรรณยุกต์ต้องซ้อนให้ถูก) จึงวาดเป็นภาพไว้ก่อนที่นี่
ด้วย Pillow + libraqm (จัดวางอักษรไทยถูกต้อง) + pythainlp (ตัดคำไทยตอนขึ้นบรรทัดใหม่)

อินพุต:  chapters/*.txt   (เรียงตามชื่อไฟล์ - บรรทัดแรก = ชื่อตอน, ที่เหลือ = เนื้อหา, บรรทัดว่าง = ขึ้นย่อหน้า)
         book.txt         (ไม่บังคับ - บรรทัดแรก = ชื่อเรื่อง)
         render.conf      (ไม่บังคับ - ฟอนต์/ขนาด/บรรทัดต่อหน้า ดูคำอธิบายในไฟล์)
เอาต์พุต: out/index.bin    รายชื่อตอน (ดูรูปแบบใน write_index)
         out/chNNN.bin    แต่ละตอน = หน้าต่อกัน หน้าละ 1024 bytes (128x64, 1 bit/pixel, แถวละ 16 bytes,
                          บิตซ้ายสุด = MSB, 1 = สว่าง) = รูปแบบเดียวกับ Adafruit_GFX::drawBitmap
         out/preview/     ภาพ PNG ขยาย 3 เท่าของทุกหน้า ไว้ดูบนคอม (ESP32 ไม่ได้ใช้)

ใช้: python tools/render_pages.py [--preview]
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
LEFT = 1
TITLE_H = 16        # แถบชื่อตอน/ชื่อเรื่อง 128x16 ใน index.bin (ให้ ESP32 โชว์ในรายชื่อตอน)

# ค่าเริ่มต้น - เขียนทับได้ใน render.conf (เลือกจากการเทียบจริงบนจอ 128x64 กับผู้ใช้ 2026-12-02:
# Noto Sans Thai ไม่มีหัว, ม/น ชัด, 13px ขาวดำล้วนได้ 4 บรรทัด ~87 ตัวอักษรต่อหน้า)
DEFAULTS = {
    "font": "fonts/NotoSansThai.ttf",
    "size": "13",
    "line_pitch": "16",      # ระยะบรรทัด (px) - 16 = 4 บรรทัดต่อหน้า, 21 = 3 บรรทัด
    "lines_per_page": "4",
    "top": "auto",           # auto = ยกบรรทัดแรกขึ้นให้วรรณยุกต์บนสุดชิดขอบจอพอดี
    "mode": "mono",          # mono = ขาวดำล้วน (FreeType), gray = วาดเทาแล้วตัดที่ threshold (เส้นหนาขึ้น)
    "threshold": "110",      # ใช้กับ mode = gray เท่านั้น (ต่ำ = เส้นหนา)
}
# ใช้วัดว่าวรรณยุกต์ซ้อนสระบนสูงสุดอยู่ตรงไหน (ตั้งค่า top อัตโนมัติ)
TALLEST_STACK = "ปั้ฟื้ฝั่งกั๊ก"


class Config:
    def __init__(self, src):
        v = dict(DEFAULTS)
        path = os.path.join(src, "render.conf")
        if os.path.exists(path):
            with open(path, encoding="utf-8-sig") as f:
                for line in f:
                    line = line.split("#", 1)[0].strip()
                    if "=" in line:
                        k, val = (x.strip() for x in line.split("=", 1))
                        if k not in DEFAULTS:
                            sys.exit(f"render.conf: ไม่รู้จัก '{k}' (ใช้ได้: {', '.join(DEFAULTS)})")
                        v[k] = val
        font_path = v["font"] if os.path.isabs(v["font"]) else os.path.join(src, v["font"])
        if not os.path.exists(font_path):
            sys.exit(f"ไม่เจอฟอนต์ {font_path}")
        if not features.check("raqm"):
            sys.exit("Pillow ไม่มี libraqm - วาดภาษาไทยไม่ถูก (สระ/วรรณยุกต์จะซ้อนผิด) ติดตั้ง libraqm แล้วลองใหม่")
        self.size = int(v["size"])
        self.font = ImageFont.truetype(font_path, self.size, layout_engine=ImageFont.Layout.RAQM)
        self.pitch = int(v["line_pitch"])
        self.lines = int(v["lines_per_page"])
        self.top = -self.font.getbbox(TALLEST_STACK)[1] if v["top"] == "auto" else int(v["top"])
        self.mode = v["mode"]
        if self.mode not in ("mono", "gray"):
            sys.exit("render.conf: mode ต้องเป็น mono หรือ gray")
        self.threshold = int(v["threshold"])
        self.font_path = font_path

    def describe(self):
        return (f"{os.path.basename(self.font_path)} {self.size}px, {self.lines} บรรทัด/หน้า "
                f"(ระยะ {self.pitch}px, top {self.top}), {self.mode}")

    def new_canvas(self, w, h):
        return Image.new("1" if self.mode == "mono" else "L", (w, h), 0)

    def finish(self, img):
        if self.mode == "mono":
            return img
        return img.point(lambda p: 255 if p >= self.threshold else 0).convert("1")


# ห้ามขึ้นต้นบรรทัด (ติดไปกับคำก่อนหน้าเสมอ)
NO_LINE_START = set("ๆฯ.,!?:;)]}”’…")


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


def render_lines(lines, cfg):
    pages = []
    i = 0
    while i < len(lines):
        chunk = lines[i:i + cfg.lines]
        while chunk and chunk[0] == "":  # ไม่เริ่มหน้าด้วยบรรทัดว่าง
            i += 1
            chunk = lines[i:i + cfg.lines]
        if not chunk:
            break
        img = cfg.new_canvas(W, H)
        d = ImageDraw.Draw(img)
        for n, line in enumerate(chunk):
            d.text((LEFT, cfg.top + n * cfg.pitch), line, font=cfg.font, fill=255 if cfg.mode == "gray" else 1)
        pages.append(cfg.finish(img))
        i += cfg.lines
    return pages


def render_strip(text, cfg):
    """แถบ 128x16 สำหรับชื่อตอน/ชื่อเรื่อง - ยาวเกินตัดท้ายใส่ …"""
    font = cfg.font
    t = text.strip()
    if font.getlength(t) > W - 2:
        while t and font.getlength(t + "…") > W - 2:
            t = t[:-1]
        t += "…"
    img = cfg.new_canvas(W, TITLE_H)
    ImageDraw.Draw(img).text((LEFT, cfg.top), t, font=font, fill=255 if cfg.mode == "gray" else 1)
    return cfg.finish(img)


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
    ap.add_argument("--src", default=".")
    ap.add_argument("--out", default="out")
    ap.add_argument("--preview", action="store_true", help="สร้าง PNG ทุกหน้าไว้ดูใน out/preview")
    a = ap.parse_args()

    cfg = Config(a.src)
    font = cfg.font
    print(cfg.describe())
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
        pages = render_lines(text_to_lines(body, font), cfg)
        if not pages:
            pages = [Image.new("1", (W, H), 0)]
        data = b"".join(p.tobytes() for p in pages)
        with open(os.path.join(a.out, f"ch{n:03d}.bin"), "wb") as f:
            f.write(data)
        crc = binascii.crc32(data) & 0xFFFFFFFF
        chapters.append((len(pages), crc, render_strip(title, cfg)))
        print(f"ch{n:03d}: {title.strip()} - {len(pages)} หน้า")
        if a.preview:
            pdir = os.path.join(a.out, "preview")
            os.makedirs(pdir, exist_ok=True)
            for i, p in enumerate(pages, 1):
                p.convert("L").resize((W * 3, H * 3), Image.NEAREST).save(os.path.join(pdir, f"ch{n:03d}_p{i:03d}.png"))

    write_index(os.path.join(a.out, "index.bin"), render_strip(book_title, cfg), chapters)
    total = sum(c[0] for c in chapters)
    print(f"รวม {len(chapters)} ตอน {total} หน้า ({total} KB) -> {a.out}/")


if __name__ == "__main__":
    main()
