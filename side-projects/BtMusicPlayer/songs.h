// รายชื่อเพลง - เพิ่มเพลงใหม่ 2 ขั้น:
//   1. วางไฟล์ .h ของเพลงไว้ในโฟลเดอร์เดียวกับ BtMusicPlayer.ino แล้วเพิ่มบรรทัด #include ข้างล่าง
//   2. เพิ่มบรรทัดใน SONGS[] เป็น {"ชื่อที่โชว์บนจอ", ชื่อตัวแปร, sizeof(ชื่อตัวแปร)},
//
// ชื่อที่โชว์บนจอใช้ภาษาอังกฤษ (ฟอนต์ของจอไม่มีภาษาไทย) ยาวได้ ระบบจะเลื่อนข้อความให้เอง
// ไฟล์ .h ทำได้จาก https://notisrac.github.io/FileToCArray/ (Treat as binary, uint8_t, const)
// หรือ tools/song2h.py ถ้ามี ffmpeg - เพลงต้องเป็น MP3 44100, 22050 หรือ 11025 Hz (mono หรือ stereo ก็ได้)

#pragma once

#include "demo_jingle.h"
#include "demo_jingle_22k.h" // ทำนองเดียวกันที่ 22050 Hz / 24 kbps - ไว้ทดสอบการขยายเป็น 44100
// #include "song1.h"

const Song SONGS[] = {
  {"Demo jingle", demo_jingle, sizeof(demo_jingle)},
  {"Demo jingle 22k", demo_jingle_22k, sizeof(demo_jingle_22k)},
  // {"My first song", song1, sizeof(song1)},
};
