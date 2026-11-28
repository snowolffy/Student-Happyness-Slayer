#!/usr/bin/env python3
"""แปลงไฟล์เพลงเป็น .h สำหรับ BtMusicPlayer (ทางเลือกแทนเว็บ online - ต้องมี ffmpeg)

ใช้: python song2h.py เพลง.mp3 song1            -> ได้ song1.h (MP3 64kbps mono 44.1kHz)
     python song2h.py เพลง.mp3 song1 --kbps 96  -> คุณภาพดีขึ้น ไฟล์ใหญ่ขึ้น
     python song2h.py เพลง.mp3 song1 --start 30 --seconds 60   -> ตัดช่วงวินาทีที่ 30-90
     python song2h.py เพลง.mp3 song1 --rate 22050 --kbps 32     -> ไฟล์เล็กลง ใส่ได้หลายเพลงขึ้น
"""
import argparse
import os
import subprocess
import sys
import tempfile


def to_header(data: bytes, name: str) -> str:
    lines = [f"// สร้างโดย song2h.py - {len(data)} bytes", "#pragma once", "#include <stdint.h>", "",
             f"const uint8_t {name}[] = {{"]
    for i in range(0, len(data), 16):
        lines.append("  " + ", ".join(f"0x{b:02x}" for b in data[i:i + 16]) + ",")
    lines.append("};")
    return "\n".join(lines) + "\n"


def main():
    p = argparse.ArgumentParser()
    p.add_argument("input")
    p.add_argument("name", help="ชื่อตัวแปร C เช่น song1 (ภาษาอังกฤษ ไม่มีช่องว่าง)")
    p.add_argument("--kbps", type=int, default=64)
    p.add_argument("--rate", type=int, default=44100, choices=[44100, 22050, 11025],
                   help="BtMusicPlayer รองรับ 3 ค่านี้ (22050/11025 ขยายเป็น 44100 ตอนเล่น)")
    p.add_argument("--stereo", action="store_true")
    p.add_argument("--start", type=float, default=0)
    p.add_argument("--seconds", type=float, default=0, help="0 = ทั้งเพลง")
    a = p.parse_args()
    if not a.name.isidentifier():
        sys.exit("ชื่อตัวแปรต้องเป็นภาษาอังกฤษ/ตัวเลข/_ และไม่ขึ้นต้นด้วยตัวเลข")

    with tempfile.TemporaryDirectory() as tmp:
        out_mp3 = os.path.join(tmp, "out.mp3")
        cmd = ["ffmpeg", "-y", "-loglevel", "error", "-ss", str(a.start), "-i", a.input]
        if a.seconds > 0:
            cmd += ["-t", str(a.seconds)]
        cmd += ["-vn", "-map_metadata", "-1", "-id3v2_version", "0", "-write_xing", "0",
                "-ar", str(a.rate), "-ac", "2" if a.stereo else "1",
                "-codec:a", "libmp3lame", "-b:a", f"{a.kbps}k", out_mp3]
        subprocess.run(cmd, check=True)
        data = open(out_mp3, "rb").read()

    with open(f"{a.name}.h", "w", encoding="utf-8") as f:
        f.write(to_header(data, a.name))
    secs = len(data) * 8 / (a.kbps * 1000)
    print(f"{a.name}.h: {len(data)} bytes (~{secs:.0f} วินาที)")


if __name__ == "__main__":
    main()
