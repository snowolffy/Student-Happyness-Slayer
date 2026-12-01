#!/usr/bin/env python3
"""แปลงเพลงทั้งโฟลเดอร์ -> song1.h, song2.h, ... + songs.h ในโฟลเดอร์ BtMusicPlayer (ต้องมี ffmpeg)

ใช้ (รันจากโฟลเดอร์ไหนก็ได้):
    python tools/make_songs.py "C:\\Users\\me\\Music\\gadget"
    python tools/make_songs.py โฟลเดอร์เพลง --kbps 32          (ค่าเริ่มต้น 22050 Hz mono 24 kbps)

- เรียงเพลงตามชื่อไฟล์ (ใส่เลขนำหน้าชื่อไฟล์เพื่อกำหนดลำดับได้ เช่น 01 xxx.mp3)
- ชื่อบนจอ = ชื่อไฟล์ (ตัดเฉพาะภาษาอังกฤษ/ตัวเลข เพราะจอไม่มีฟอนต์ไทย) ถ้าไม่เหลืออะไรจะเป็น "Song N"
- เขียนทับ song*.h และ songs.h เดิมในโฟลเดอร์ sketch (ลบ demo jingle ออกจากรายชื่อให้ด้วย)
- เตือนถ้าเพลงรวมเกินที่ว่าง (BUDGET_BYTES)
"""
import argparse
import os
import re
import subprocess
import sys
import tempfile

# ที่ว่างให้เพลง: partition Custom 4,128,768 - โปรแกรม ~1,632,000 (วัดจริง 2026-12-01 รวม WiFi/ESP-NOW ไม่รวม demo)
# เผื่อไว้ ~50KB สำหรับโค้ดที่อาจเพิ่มทีหลัง
BUDGET_BYTES = 2_440_000

AUDIO_EXT = {".mp3", ".m4a", ".aac", ".wav", ".flac", ".ogg", ".opus", ".wma", ".mp4", ".webm"}
SKETCH_DIR = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def to_header(data: bytes, name: str, source: str) -> str:
    lines = [f"// สร้างโดย make_songs.py จาก {os.path.basename(source)} - {len(data)} bytes",
             "#pragma once", "#include <stdint.h>", "", f"const uint8_t {name}[] = {{"]
    for i in range(0, len(data), 16):
        lines.append("  " + ", ".join(f"0x{b:02x}" for b in data[i:i + 16]) + ",")
    lines.append("};")
    return "\n".join(lines) + "\n"


def display_title(filename: str, index: int) -> str:
    base = os.path.splitext(os.path.basename(filename))[0]
    base = re.sub(r"^\d+[\s._-]*", "", base)            # ตัดเลขลำดับข้างหน้า
    ascii_only = re.sub(r"[^A-Za-z0-9 ()'&!.,_-]", "", base)
    ascii_only = re.sub(r"\s+", " ", ascii_only).strip(" ._-")
    return ascii_only if ascii_only else f"Song {index}"


def convert(src: str, rate: int, kbps: int) -> bytes:
    with tempfile.TemporaryDirectory() as tmp:
        out = os.path.join(tmp, "out.mp3")
        cmd = ["ffmpeg", "-y", "-loglevel", "error", "-i", src, "-vn", "-map_metadata", "-1",
               "-id3v2_version", "0", "-write_xing", "0", "-ar", str(rate), "-ac", "1",
               "-codec:a", "libmp3lame", "-b:a", f"{kbps}k", out]
        subprocess.run(cmd, check=True)
        with open(out, "rb") as f:
            return f.read()


def main():
    # หน้าต่าง cmd ของ Windows บางเครื่องพิมพ์ภาษาไทยไม่ได้ -> ใช้ UTF-8 และแทนตัวที่พิมพ์ไม่ได้
    try:
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    except Exception:
        pass
    try:
        subprocess.run(["ffmpeg", "-version"], check=True, capture_output=True)
    except (FileNotFoundError, subprocess.CalledProcessError):
        sys.exit("ไม่เจอ ffmpeg - ลงด้วย: winget install Gyan.FFmpeg แล้วปิด/เปิดหน้าต่างคำสั่งใหม่")

    p = argparse.ArgumentParser()
    p.add_argument("folder", help="โฟลเดอร์ที่มีไฟล์เพลง")
    p.add_argument("--rate", type=int, default=22050, choices=[44100, 22050, 11025])
    p.add_argument("--kbps", type=int, default=24)
    a = p.parse_args()

    files = sorted(f for f in os.listdir(a.folder) if os.path.splitext(f)[1].lower() in AUDIO_EXT)
    if not files:
        sys.exit(f"ไม่เจอไฟล์เพลงใน {a.folder}")

    # ลบ song*.h เก่าในโฟลเดอร์ sketch ก่อน กันเพลงเก่าค้าง
    for old in os.listdir(SKETCH_DIR):
        if re.fullmatch(r"song\d+\.h", old):
            os.remove(os.path.join(SKETCH_DIR, old))

    entries = []
    total = 0
    for i, f in enumerate(files, 1):
        src = os.path.join(a.folder, f)
        print(f"[{i}/{len(files)}] {f} ...", end=" ", flush=True)
        data = convert(src, a.rate, a.kbps)
        name = f"song{i}"
        with open(os.path.join(SKETCH_DIR, f"{name}.h"), "w", encoding="utf-8") as out:
            out.write(to_header(data, name, src))
        secs = len(data) * 8 / (a.kbps * 1000)
        title = display_title(f, i)
        total += len(data)
        entries.append((name, title))
        print(f"{len(data) / 1024:.0f} KB, ~{secs / 60:.1f} นาที -> \"{title}\"")

    lines = ["// สร้างโดย tools/make_songs.py - รันใหม่จะเขียนทับไฟล์นี้",
             "// ชื่อบนจอแก้ได้ (ภาษาอังกฤษ) - ถ้าเพิ่มเพลงเองให้ #include แล้วเพิ่มบรรทัดใน SONGS[]",
             "#pragma once", ""]
    lines += [f'#include "{n}.h"' for n, _ in entries]
    lines += ["", "const Song SONGS[] = {"]
    for n, t in entries:
        t = t.replace("\\", "").replace('"', "'")
        lines.append(f'  {{"{t}", {n}, sizeof({n})}},')
    lines += ["};", ""]
    with open(os.path.join(SKETCH_DIR, "songs.h"), "w", encoding="utf-8") as out:
        out.write("\n".join(lines))

    print()
    print(f"รวม {len(entries)} เพลง {total / 1024:.0f} KB จากที่ว่างประมาณ {BUDGET_BYTES / 1024:.0f} KB")
    if total > BUDGET_BYTES:
        over = total - BUDGET_BYTES
        print(f"⚠️ เกินประมาณ {over / 1024:.0f} KB (~{over * 8 / (a.kbps * 1000) / 60:.1f} นาที) - "
              f"compile จะขึ้น Sketch too big: เอาเพลงออก หรือรันใหม่ด้วย --kbps ต่ำลง")
    else:
        left = BUDGET_BYTES - total
        print(f"✅ เหลือที่อีกประมาณ {left / 1024:.0f} KB (~{left * 8 / (a.kbps * 1000) / 60:.1f} นาที ที่ {a.kbps} kbps)")
    print("เปิด BtMusicPlayer.ino แล้ว Upload ได้เลย (Partition Scheme = Custom)")


if __name__ == "__main__":
    main()
