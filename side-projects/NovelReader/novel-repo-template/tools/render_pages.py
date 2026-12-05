#!/usr/bin/env python3
"""วาดนิยายเป็นหน้าภาพ 128x64 ขาวดำ สำหรับ PocketGadget Reader (ESP32 + OLED)

ESP32 วาดภาษาไทยเองไม่ได้ (ไม่มีฟอนต์ไทย + สระ/วรรณยุกต์ต้องซ้อนให้ถูก) จึงวาดเป็นภาพไว้ก่อนที่นี่
ด้วย Pillow + libraqm (จัดวางอักษรไทยถูกต้อง) + pythainlp (ตัดคำไทยตอนขึ้นบรรทัดใหม่)

อินพุต:  chapters/*.md หรือ *.txt  (เรียงตามชื่อไฟล์ - บรรทัดแรก = ชื่อตอน, บรรทัดว่าง = ขึ้นย่อหน้า)
           .md รองรับ: "# ชื่อตอน", **ตัวหนา**, *ตัวเอียง* (แสดงเป็นตัวปกติ - ไทยไม่มีตัวเอียง),
                       "> ..." = กล่องข้อความ/แชท (ย่อหน้าเข้า + เส้นซ้าย), "* * *" / "---" = ตัดฉาก,
                       ขึ้นบรรทัดใหม่ในย่อหน้าเดียวกัน = ขึ้นบรรทัดใหม่จริง (ชื่อคนส่ง + ข้อความ)
           .txt: ข้อความล้วน บรรทัดในย่อหน้าเดียวกันต่อกันเป็นย่อหน้าเดียว
         book.txt         (ไม่บังคับ - บรรทัดแรก = ชื่อเรื่อง)
         render.conf      (ไม่บังคับ - ฟอนต์/ขนาด/บรรทัดต่อหน้า ดูคำอธิบายในไฟล์)
เอาต์พุต: out/index.bin    รายชื่อตอน (ดูรูปแบบใน write_index)
         out/chNNN.bin    แต่ละตอน (ดูรูปแบบใน pack_chapter) - หน้าละ 128x64 1 bit/pixel (แถวละ 16 bytes,
                          บิตซ้ายสุด = MSB, 1 = สว่าง = รูปแบบ Adafruit_GFX::drawBitmap) บีบด้วย PackBits
                          (ตอนจริง ~30,000 ตัวอักษร: 453KB -> 219KB) บอร์ดคลายทีละหน้าตอนอ่าน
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
import unicodedata

from PIL import Image, ImageDraw, ImageFont, features
from pythainlp.tokenize import word_tokenize

try:
    from fontTools.ttLib import TTFont
except ImportError:
    sys.exit("ต้องติดตั้ง fonttools: pip install fonttools")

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
    "paragraph": "gap",      # gap = เว้นบรรทัดว่างคั่นย่อหน้า, indent = ย่อหน้าเข้าแทน (ประหยัด ~15% หน้า)
    # ฟอนต์สำรองสำหรับตัวที่ฟอนต์หลักไม่มี (emoji, kaomoji ┻━┻ ಠ_ಠ ツ ★ ♪) ลองตามลำดับ
    # รูปแบบ: path:ขนาด:เลื่อนแนวตั้ง(px) คั่นด้วย , - ไฟล์ไม่มีก็ข้าม (เทียบจริงกับผู้ใช้ 2026-12-03:
    # Noto Emoji 13 + Unifont 16 ชัดสุดบน 128x64)
    "fallback": "fonts/NotoEmoji.ttf:13:1, /usr/share/fonts/opentype/unifont/unifont.otf:16:-1",
}
# ตัวอักษรที่ต้องอยู่ฟอนต์เดียวกับตัวก่อนหน้า (วรรณยุกต์/เครื่องหมายผสม, ตัวเลือกรูปแบบ emoji, ZWJ)
ATTACH_PREV = {"\uFE0E", "\uFE0F", "\u200D"}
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
        # ตัวหนา: ฟอนต์ variable (เช่น Noto Sans Thai) มีน้ำหนัก Bold ในตัว - ไม่มีก็วาดซ้ำเลื่อน 1px แทน
        self.font_bold = ImageFont.truetype(font_path, self.size, layout_engine=ImageFont.Layout.RAQM)
        self.fake_bold = False
        try:
            self.font_bold.set_variation_by_name("Bold")
        except Exception:
            self.fake_bold = True
        self.pitch = int(v["line_pitch"])
        self.lines = int(v["lines_per_page"])
        self.top = -self.font.getbbox(TALLEST_STACK)[1] if v["top"] == "auto" else int(v["top"])
        self.mode = v["mode"]
        if self.mode not in ("mono", "gray"):
            sys.exit("render.conf: mode ต้องเป็น mono หรือ gray")
        self.threshold = int(v["threshold"])
        self.paragraph = v["paragraph"]
        if self.paragraph not in ("gap", "indent"):
            sys.exit("render.conf: paragraph ต้องเป็น gap หรือ indent")
        self.font_path = font_path
        self.main_cmap = set(TTFont(font_path).getBestCmap())
        self.fallbacks = []  # (font, cmap, dy, ชื่อ)
        for item in (x.strip() for x in v["fallback"].split(",")):
            if not item:
                continue
            path, size, dy = item.rsplit(":", 2)
            path = path if os.path.isabs(path) else os.path.join(src, path)
            if not os.path.exists(path):
                print(f"(ข้ามฟอนต์สำรอง {path} - ไม่มีไฟล์)")
                continue
            font = ImageFont.truetype(path, int(size), layout_engine=ImageFont.Layout.RAQM)
            self.fallbacks.append((font, set(TTFont(path).getBestCmap()), int(dy), os.path.basename(path)))
        self._pick = {}

    def describe(self):
        fb = ", ".join(f"{n}" for _, _, _, n in self.fallbacks) or "-"
        return (f"{os.path.basename(self.font_path)} {self.size}px, {self.lines} บรรทัด/หน้า "
                f"(ระยะ {self.pitch}px, top {self.top}), {self.mode}, ย่อหน้า {self.paragraph}, สำรอง: {fb}")

    def _font_index(self, ch):
        """-1 = ฟอนต์หลัก, 0.. = ฟอนต์สำรองตัวที่เท่าไหร่ (ไม่มีที่ไหนเลย = ฟอนต์หลัก -> กล่อง)"""
        if ch in self._pick:
            return self._pick[ch]
        cp = ord(ch)
        idx = -1
        if cp not in self.main_cmap and not ch.isspace():
            for i, (_, cmap, _, _) in enumerate(self.fallbacks):
                if cp in cmap:
                    idx = i
                    break
        self._pick[ch] = idx
        return idx

    def segments(self, text, bold):
        """แบ่งข้อความเป็นช่วงตามฟอนต์ที่ต้องใช้ -> [(ข้อความ, font, dy, ใช้ fake bold?)]"""
        segs = []
        for ch in text:
            if segs and (unicodedata.combining(ch) or ch in ATTACH_PREV):
                idx = segs[-1][0]
            else:
                idx = self._font_index(ch)
            if segs and segs[-1][0] == idx:
                segs[-1][1] += ch
            else:
                segs.append([idx, ch])
        out = []
        for idx, t in segs:
            if idx < 0:
                out.append((t, self.font_bold if bold else self.font, 0, bold and self.fake_bold))
            else:
                font, _, dy, _ = self.fallbacks[idx]
                out.append((t, font, dy, False))
        return out

    def width(self, text, bold=False):
        return sum(f.getlength(t) + (1 if fb else 0) for t, f, _, fb in self.segments(text, bold))

    def draw(self, d, x, y, text, bold, fill):
        """วาดข้อความ (เลือกฟอนต์ทีละช่วง) คืน x ถัดไป"""
        for t, f, dy, fb in self.segments(text, bold):
            d.text((x, y + dy), t, font=f, fill=fill)
            if fb:
                d.text((x + 1, y + dy), t, font=f, fill=fill)
            x += f.getlength(t) + (1 if fb else 0)
        return x

    def new_canvas(self, w, h):
        return Image.new("1" if self.mode == "mono" else "L", (w, h), 0)

    def finish(self, img):
        if self.mode == "mono":
            return img
        return img.point(lambda p: 255 if p >= self.threshold else 0).convert("1")


# ห้ามขึ้นต้นบรรทัด (ติดไปกับคำก่อนหน้าเสมอ)
NO_LINE_START = set("ๆฯ.,!?:;)]}”’…")
QUOTE_INDENT = 5    # กล่องข้อความ "> ..." ย่อหน้าเข้า (px) + เส้นแนวตั้งที่ x=1
SCENE_BREAK = re.compile(r"^(\*\s*\*\s*\*[\s*]*|-{3,}|_{3,}|#{1,}\s*#\s*#\s*)$")


class Line:
    """1 บรรทัดบนจอ: runs = [(ข้อความ, ตัวหนา?)], indent = ย่อหน้าเข้า px, bar = เส้นกล่องข้อความ, center = กึ่งกลาง"""

    def __init__(self, runs=None, indent=0, bar=False, center=False):
        self.runs = runs or []
        self.indent = indent
        self.bar = bar
        self.center = center

    def blank(self):
        return not any(t.strip() for t, _ in self.runs)


def tokens(text):
    """ตัดคำ แล้วรวม ๆ / วรรคตอนเข้ากับคำก่อนหน้า กันขึ้นต้นบรรทัด
    ("เรื่อย ๆ" แบบเว้นวรรคก่อน ๆ ก็ติดไปด้วย)"""
    out = []
    for w in word_tokenize(text, engine="newmm", keep_whitespace=True):
        if out and w and w[0] in NO_LINE_START:
            if not out[-1].isspace():
                out[-1] += w
                continue
            if w[0] in "ๆฯ" and len(out) >= 2:
                space = out.pop()  # แยกบรรทัดนี้ออกมาก่อน - out[-2] += out.pop() จะชี้ผิดตัวหลัง pop
                out[-1] += space + w
                continue
        out.append(w)
    # อีโมติคอน/คำอังกฤษ/สัญลักษณ์ที่ติดกันไม่มีวรรค (0-0, T_T, ^_^, ಠ_ಠ, URL) = ก้อนเดียว ไม่หั่นข้ามบรรทัด
    # (ตัวตัดคำแยก "0-0" เป็น 0 / - / 0 แล้วขึ้นบรรทัดใหม่กลางหน้า - เจอจริง 2026-12-03)
    merged = []
    for w in out:
        if merged and not w.isspace() and not merged[-1].isspace() and not THAI.search(w) and not THAI.search(merged[-1]):
            merged[-1] += w
        else:
            merged.append(w)
    return merged


THAI = re.compile(r"[\u0E00-\u0E7F]")


def split_long(word, measure, maxw):
    """คำเดียวยาวเกินบรรทัด (เช่น URL) -> หั่นตามกลุ่มอักษร ไม่แยกสระ/วรรณยุกต์ออกจากพยัญชนะ"""
    clusters = re.findall(r".[\u0E31\u0E34-\u0E3A\u0E47-\u0E4E]*", word)
    parts, cur = [], ""
    for c in clusters:
        if cur and measure(cur + c) > maxw:
            parts.append(cur)
            cur = c
        else:
            cur += c
    if cur:
        parts.append(cur)
    return parts


INLINE = re.compile(r"\*\*(.+?)\*\*|__(.+?)__|(?<![\w*])\*(?=\S)(.+?)(?<=\S)\*(?![\w*])")


def parse_inline(text):
    """markdown ในบรรทัด -> [(ข้อความ, ตัวหนา?)] - ตัวเอียงแสดงเป็นตัวปกติ, * ที่ไม่มีคู่ตัดทิ้ง"""
    runs, pos = [], 0
    for m in INLINE.finditer(text):
        if m.start() > pos:
            runs.append((text[pos:m.start()], False))
        if m.group(1) is not None or m.group(2) is not None:
            runs.append((m.group(1) or m.group(2), True))
        else:
            runs.append((m.group(3), False))
        pos = m.end()
    runs.append((text[pos:], False))
    cleaned = []
    for t, b in runs:
        t = re.sub(r"(^|\s)\*+(?=\S)|(?<=\S)\*+($|\s)", r"\1\2", t)  # *ตัวเอียงที่ไม่ปิดในบรรทัด
        t = t.replace("\\*", "*")
        if t:
            cleaned.append((t, b))
    return cleaned


PARA_INDENT = 10    # paragraph = indent: บรรทัดแรกของย่อหน้าเลื่อนเข้า (px)


def layout_runs(runs, cfg, indent=0, bar=False, first_indent=0):
    """ตัดบรรทัดข้อความหลายสไตล์ให้พอดีจอ (first_indent = เลื่อนเฉพาะบรรทัดแรกเพิ่ม)"""
    maxw = W - LEFT * 2 - indent - first_indent
    toks = []
    for text, bold in runs:
        toks.extend((w, bold) for w in tokens(text))
    lines, cur, curw = [], [], 0.0

    def flush():
        while cur and cur[-1][0].isspace():
            cur.pop()
        if cur:
            merged = []
            for w, b in cur:
                if merged and merged[-1][1] == b:
                    merged[-1] = (merged[-1][0] + w, b)
                else:
                    merged.append((w, b))
            lines.append(Line(merged, indent + (first_indent if not lines else 0), bar))

    for w, b in toks:
        if not cur and w.isspace():
            continue  # ไม่ขึ้นบรรทัดด้วยช่องว่าง
        ww = cfg.width(w, b)
        if curw + ww <= maxw:
            cur.append((w, b))
            curw += ww
            continue
        flush()
        maxw = W - LEFT * 2 - indent  # บรรทัดถัดไปไม่มี first_indent แล้ว
        cur, curw = [], 0.0
        if w.isspace():
            continue
        if ww > maxw:
            pieces = split_long(w, lambda t, b=b: cfg.width(t, b), maxw)
            for piece in pieces[:-1]:
                lines.append(Line([(piece, b)], indent, bar))
            w = pieces[-1]
            ww = cfg.width(w, b)
        cur, curw = [(w, b)], ww
    flush()
    return lines


def md_blocks(body):
    """แยกเนื้อหา .md เป็นก้อน: ("para", [บรรทัด]), ("quote", [บรรทัด]), ("break", None), ("heading", ข้อความ)"""
    blocks = []
    for chunk in re.split(r"\n\s*\n", body.strip("\n")):
        group_kind, group = None, []
        for raw in chunk.splitlines():
            line = raw.rstrip()
            if not line.strip():
                continue
            stripped = line.strip()
            if SCENE_BREAK.match(stripped):
                kind = "break"
            elif stripped.startswith(">"):
                kind = "quote"
            elif re.match(r"^#{1,6}\s", stripped):
                kind = "heading"
            else:
                kind = "para"
            if kind in ("break", "heading") or kind != group_kind:
                if group:
                    blocks.append((group_kind, group))
                group_kind, group = kind, []
            if kind == "break":
                blocks.append(("break", None))
                group_kind = None
            elif kind == "heading":
                blocks.append(("heading", re.sub(r"^#{1,6}\s*", "", stripped)))
                group_kind = None
            elif kind == "quote":
                group.append(re.sub(r"^>\s?", "", stripped))
            else:
                group.append(stripped)
        if group:
            blocks.append((group_kind, group))
    # quote ที่อยู่ติดกันข้ามบรรทัดว่าง = กล่องเดียวกัน
    merged = []
    for kind, data in blocks:
        if kind == "quote" and merged and merged[-1][0] == "quote":
            merged[-1][1].append("")
            merged[-1][1].extend(data)
        else:
            merged.append((kind, data))
    return merged


def chapter_lines(title, body, is_md, cfg):
    """เนื้อหา 1 ตอน -> รายการ Line (เริ่มด้วยชื่อตอนตัวหนา)"""
    out = layout_runs([(title, True)], cfg)

    indent_mode = cfg.paragraph == "indent"

    def gap(bar=False, para=False):
        # indent mode: ย่อหน้าธรรมดาต่อกันไม่เว้นบรรทัด (เว้นเฉพาะรอบแชท/ตัดฉาก/หัวข้อ)
        if indent_mode and para:
            return
        if out and not out[-1].blank():
            out.append(Line(bar=bar))

    if not is_md:
        for para in re.split(r"\n\s*\n", body.strip()):
            text = " ".join(l.strip() for l in para.splitlines() if l.strip())
            if text:
                gap(para=len(out) > 1)
                out.extend(layout_runs([(text, False)], cfg, first_indent=PARA_INDENT if indent_mode else 0))
        return out

    prev = None
    for kind, data in md_blocks(body):
        gap(para=(kind == "para" and prev == "para"))
        prev = kind
        if kind == "break":
            out.append(Line([("* * *", False)], center=True))
        elif kind == "heading":
            out.extend(layout_runs(parse_inline(data) and [(t, True) for t, _ in parse_inline(data)], cfg))
        elif kind == "para":
            for k, src in enumerate(data):  # ขึ้นบรรทัดใหม่ในย่อหน้า = ขึ้นบรรทัดใหม่จริง
                fi = PARA_INDENT if indent_mode and k == 0 else 0
                out.extend(layout_runs(parse_inline(src), cfg, first_indent=fi))
        else:  # quote
            for src in data:
                if not src.strip():
                    gap(bar=True)
                    continue
                out.extend(layout_runs(parse_inline(src), cfg, QUOTE_INDENT, bar=True))
    return out


def render_lines(lines, cfg):
    pages = []
    fill = 255 if cfg.mode == "gray" else 1
    i = 0
    while i < len(lines):
        while i < len(lines) and lines[i].blank() and not lines[i].bar:  # ไม่เริ่มหน้าด้วยบรรทัดว่าง
            i += 1
        chunk = lines[i:i + cfg.lines]
        if not chunk:
            break
        img = cfg.new_canvas(W, H)
        d = ImageDraw.Draw(img)
        for n, line in enumerate(chunk):
            y = cfg.top + n * cfg.pitch
            if line.bar:
                d.line([(1, n * cfg.pitch + 1), (1, n * cfg.pitch + cfg.pitch - 2)], fill=fill)
            width = sum(cfg.width(t, b) for t, b in line.runs)
            x = (W - width) / 2 if line.center else LEFT + line.indent
            for text, bold in line.runs:
                x = cfg.draw(d, x, y, text, bold, fill)
        pages.append(cfg.finish(img))
        i += cfg.lines
    return pages


def render_strip(text, cfg):
    """แถบ 128x16 สำหรับชื่อตอน/ชื่อเรื่อง - ยาวเกินตัดท้ายใส่ …"""
    t = text.strip()
    if cfg.width(t) > W - 2:
        while t and cfg.width(t + "…") > W - 2:
            t = t[:-1]
        t += "…"
    img = cfg.new_canvas(W, TITLE_H)
    cfg.draw(ImageDraw.Draw(img), LEFT, cfg.top, t, False, 255 if cfg.mode == "gray" else 1)
    return cfg.finish(img)


def packbits(data):
    """PackBits: n = 0..127 -> n+1 bytes ตามมาตรงๆ, n = 129..255 -> byte ถัดไปซ้ำ 257-n ครั้ง (2-128)
    (ตัวคลายใน reader.h: novelUnpack)"""
    out = bytearray()
    i = 0
    while i < len(data):
        j = i
        while j < len(data) and j - i < 128 and data[j] == data[i]:
            j += 1
        if j - i >= 3:
            out += bytes([257 - (j - i), data[i]])
            i = j
            continue
        lit = bytearray()
        while i < len(data) and len(lit) < 128:
            if i + 2 < len(data) and data[i] == data[i + 1] == data[i + 2]:
                break
            lit.append(data[i])
            i += 1
        out += bytes([len(lit) - 1]) + lit
    return bytes(out)


def unpackbits(data, size):
    out = bytearray()
    i = 0
    while len(out) < size:
        n = data[i]
        i += 1
        if n < 128:
            out += data[i:i + n + 1]
            i += n + 1
        else:
            out += bytes([data[i]]) * (257 - n)
            i += 1
    return bytes(out)


def pack_chapter(pages):
    """chNNN.bin: u32 ตำแหน่ง x (จำนวนหน้า + 1) นับจากต้นไฟล์ | หน้า PackBits ต่อกัน
       หน้า i อยู่ที่ [off[i], off[i+1]) คลายแล้วได้ 1024 bytes - บอร์ดอ่านแค่ตาราง 8 bytes + หน้านั้น"""
    blobs = [packbits(p.tobytes()) for p in pages]
    for p, b in zip(pages, blobs):  # กันพลาด: คลายกลับต้องได้ภาพเดิมทุกหน้า
        assert unpackbits(b, 1024) == p.tobytes()
    offs, pos = [], 4 * (len(blobs) + 1)
    for b in blobs:
        offs.append(pos)
        pos += len(b)
    offs.append(pos)
    return struct.pack(f"<{len(offs)}I", *offs) + b"".join(blobs)


def write_index(path, book_title_img, chapters):
    """index.bin (little endian):
         "NVL2" | u16 จำนวนตอน | u16 0 | ชื่อเรื่อง 128x16 (256 bytes)
         ต่อตอน: u16 จำนวนหน้า | u16 0 | u32 crc32 ของ chNNN.bin | u32 ขนาดไฟล์ | ชื่อตอน 128x16 (256 bytes)
       บอร์ดใช้ crc32 ดูว่าตอนที่เก็บไว้เก่าไหม, ขนาดไฟล์ไว้เช็คว่าโหลดครบ/ที่พอ"""
    with open(path, "wb") as f:
        f.write(b"NVL2" + struct.pack("<HH", len(chapters), 0) + book_title_img.tobytes())
        for pages, crc, size, title_img in chapters:
            f.write(struct.pack("<HHII", pages, 0, crc, size) + title_img.tobytes())


def render_book(src, out, cfg, preview):
    """1 เรื่อง: src/chapters/*.md|*.txt (+ src/book.txt) -> out/index.bin + out/chNNN.bin - คืนแถบชื่อเรื่อง"""
    files = sorted(glob.glob(os.path.join(src, "chapters", "*.txt")) +
                   glob.glob(os.path.join(src, "chapters", "*.md")))
    book_title = os.path.basename(os.path.abspath(src)) or "นิยาย"
    book_file = os.path.join(src, "book.txt")
    if os.path.exists(book_file):
        with open(book_file, encoding="utf-8-sig") as f:
            book_title = f.readline().strip() or book_title
    os.makedirs(out, exist_ok=True)
    print(f"== {book_title} ({len(files)} ตอน) -> {out}/")
    chapters = []
    for n, path in enumerate(files, 1):
        with open(path, encoding="utf-8-sig") as f:
            raw = f.read().replace("\r\n", "\n")
        is_md = path.lower().endswith(".md")
        raw = raw.lstrip("\n")
        title, _, body = raw.partition("\n")
        title = title.strip()
        if is_md:
            title = "".join(t for t, _ in parse_inline(re.sub(r"^#{1,6}\s*", "", title)))
        pages = render_lines(chapter_lines(title, body, is_md, cfg), cfg)
        if not pages:
            pages = [Image.new("1", (W, H), 0)]
        data = pack_chapter(pages)
        with open(os.path.join(out, f"ch{n:03d}.bin"), "wb") as f:
            f.write(data)
        crc = binascii.crc32(data) & 0xFFFFFFFF
        chapters.append((len(pages), crc, len(data), render_strip(title, cfg)))
        print(f"  ch{n:03d}: {title.strip()} - {len(pages)} หน้า, {len(data) // 1024}KB")
        if preview:
            pdir = os.path.join(out, "preview")
            os.makedirs(pdir, exist_ok=True)
            for i, p in enumerate(pages, 1):
                p.convert("L").resize((W * 3, H * 3), Image.NEAREST).save(os.path.join(pdir, f"ch{n:03d}_p{i:03d}.png"))
    strip = render_strip(book_title, cfg)
    write_index(os.path.join(out, "index.bin"), strip, chapters)
    return strip


def main():
    """หลายเรื่อง: เรื่องที่ 1 = chapters/ + book.txt ที่ root (ถ้ามี), ต่อด้วย books/<โฟลเดอร์>/ เรียงตามชื่อ
    เอาต์พุต: out/library.bin ("NLB1" | u16 จำนวนเรื่อง | u16 0 | ชื่อเรื่อง 128x16 x จำนวนเรื่อง)
             out/b01/, out/b02/, ... (index.bin + chNNN.bin ของแต่ละเรื่อง)"""
    ap = argparse.ArgumentParser()
    ap.add_argument("--src", default=".")
    ap.add_argument("--out", default="out")
    ap.add_argument("--preview", action="store_true", help="สร้าง PNG ทุกหน้าไว้ดูใน out/bNN/preview")
    a = ap.parse_args()

    cfg = Config(a.src)
    print(cfg.describe())
    sources = []
    if glob.glob(os.path.join(a.src, "chapters", "*.md")) + glob.glob(os.path.join(a.src, "chapters", "*.txt")):
        sources.append(a.src)
    for d in sorted(glob.glob(os.path.join(a.src, "books", "*"))):
        if os.path.isdir(os.path.join(d, "chapters")):
            sources.append(d)
    if not sources:
        sys.exit("ไม่เจอนิยาย: ต้องมี chapters/*.md หรือ books/<เรื่อง>/chapters/*.md")
    os.makedirs(a.out, exist_ok=True)
    strips = [render_book(src, os.path.join(a.out, f"b{i:02d}"), cfg, a.preview) for i, src in enumerate(sources, 1)]
    with open(os.path.join(a.out, "library.bin"), "wb") as f:
        f.write(b"NLB1" + struct.pack("<HH", len(strips), 0) + b"".join(s.tobytes() for s in strips))
    print(f"รวม {len(strips)} เรื่อง -> {a.out}/library.bin")


if __name__ == "__main__":
    main()
