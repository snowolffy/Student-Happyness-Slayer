// Reader - อ่านนิยายตัวเองจาก GitHub repo ส่วนตัว (ดู side-projects/NovelReader/novel-repo-template)
//
// ESP32 วาดภาษาไทยเองไม่ได้ -> GitHub Actions ใน repo นิยายวาดทุกหน้าเป็นภาพ 128x64 ไว้ใน branch "pages"
// Reader ดาวน์โหลดเก็บใน LittleFS แล้วอ่านออฟไลน์
//
// ไฟล์จาก branch pages (สร้างโดย tools/render_pages.py):
//   index.bin  "NVL2" | u16 ตอน | u16 0 | ชื่อเรื่อง 128x16
//              ต่อตอน: u16 หน้า | u16 0 | u32 crc32 ของไฟล์ตอน | u32 ขนาดไฟล์ตอน | ชื่อตอน 128x16
//   chNNN.bin  u32 ตำแหน่ง x (หน้า+1) | หน้า PackBits ต่อกัน (คลายแล้วหน้าละ 1024 bytes = drawBitmap 128x64)
//
// ที่เก็บ (~2MB) ใส่ได้ราว 9 ตอนยาว ~30,000 ตัวอักษร -> ไม่โหลดทุกตอน (2026-12-02 ผู้ใช้เลือก):
//   - Sync = โหลด index + ตอนที่กำลังอ่านกับอีก 2 ตอนถัดไป + ลบตอนที่เก็บไว้แต่ใน repo แก้แล้ว (crc ไม่ตรง)
//   - เปิดตอนที่ไม่มีในเครื่อง / อ่านข้ามไปตอนถัดไป = ต่อ WiFi โหลดให้เอง
//   - ที่เต็ม = ลบตอนที่อยู่ห่างจากตอนที่กำลังอ่านมากที่สุด (ตอนก่อนหน้าโดนก่อน)
//
// secrets.h (#define - secrets.h เก่าที่มีแค่ LAMP_SECRET ยัง compile ได้ แค่โหลดไม่ได้):
//   WiFi: ตั้งบนบอร์ดได้ที่ Home > WiFi (หรือ WIFI_SSID_1..3 ใน secrets.h), GITHUB_TOKEN (fine-grained, Contents: Read-only),
//   NOVEL_OWNER, NOVEL_REPO, NOVEL_BRANCH (ปกติ "pages")

#pragma once
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <LittleFS.h>
#include <vector>
#include <time.h>
#include "github_ca.h"

#if __has_include("secrets.h")
#include "secrets.h"
#endif
#ifndef WIFI_SSID_1
#define WIFI_SSID_1 ""
#define WIFI_PASS_1 ""
#endif
#ifndef WIFI_SSID_2
#define WIFI_SSID_2 ""
#define WIFI_PASS_2 ""
#endif
#ifndef WIFI_SSID_3
#define WIFI_SSID_3 ""
#define WIFI_PASS_3 ""
#endif
#ifndef GITHUB_TOKEN
#define GITHUB_TOKEN ""
#endif
#ifndef NOVEL_OWNER
#define NOVEL_OWNER ""
#endif
#ifndef NOVEL_REPO
#define NOVEL_REPO ""
#endif
#ifndef NOVEL_BRANCH
#define NOVEL_BRANCH "pages"
#endif

const int NOVEL_STRIP_BYTES = 256;  // 128x16
const int NOVEL_PAGE_BYTES = 1024;  // 128x64
const int NOVEL_ENTRY_BYTES = 12 + NOVEL_STRIP_BYTES;
const int NOVEL_HEADER_BYTES = 8 + NOVEL_STRIP_BYTES;
const int NOVEL_AHEAD = 2;          // Sync เก็บตอนที่อ่านอยู่ + อีกกี่ตอนถัดไป
const size_t NOVEL_FS_MARGIN = 24 * 1024; // เผื่อที่ว่าง LittleFS (metadata/ไฟล์ index)
const char* NOVEL_DIR = "/novel";
int novelBook = 1; // เรื่องที่เปิดอยู่ (1-based): บอร์ด /novel/bNN/, branch pages bNN/ (หลายเรื่อง 2026-12-05)

String novelBookDir() {
  char b[20];
  snprintf(b, sizeof(b), "%s/b%02d", NOVEL_DIR, novelBook);
  return String(b);
}

bool novelFsReady = false;
uint8_t* novelIndex = nullptr; // index.bin ทั้งไฟล์ใน RAM (100 ตอน ~27KB)
int novelChapterCount = 0;
uint8_t novelPage[NOVEL_PAGE_BYTES];
Preferences novelPrefs;        // namespace "novel": lastCh, lastPg, p<ตอน> = ที่คั่น, c<ตอน> = crc ของตอนที่เก็บไว้

// ---------------------------------------------------------------- index
uint16_t novelU16(const uint8_t* p) { return p[0] | (p[1] << 8); }
uint32_t novelU32(const uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }
const uint8_t* novelEntry(int ch) { return novelIndex + NOVEL_HEADER_BYTES + ch * NOVEL_ENTRY_BYTES; }
int novelPages(int ch) { return novelU16(novelEntry(ch)); }
uint32_t novelCrc(int ch) { return novelU32(novelEntry(ch) + 4); }
uint32_t novelSize(int ch) { return novelU32(novelEntry(ch) + 8); }
const uint8_t* novelTitle(int ch) { return novelEntry(ch) + 12; }
const uint8_t* novelBookTitle() { return novelIndex + 8; }

String novelChapterPath(int ch) {
  char buf[32];
  snprintf(buf, sizeof(buf), "%s/ch%03d.bin", novelBookDir().c_str(), ch + 1);
  return String(buf);
}

/// คีย์ NVS แยกตามเรื่อง เช่น b1p3 = ที่คั่นตอน 4 เรื่องที่ 1, b1L0/b1G0 = ตอน/หน้าที่อ่านล่าสุด
String novelKey(char prefix, int ch) {
  return String("b") + String(novelBook) + String(prefix) + String(ch);
}

/// ตอนนี้อยู่ในเครื่องและตรงกับ index ปัจจุบันไหม (crc ที่บันทึกตอนโหลด + ขนาดไฟล์)
bool novelCached(int ch) {
  String path = novelChapterPath(ch);
  if (!LittleFS.exists(path)) return false;
  if (novelPrefs.getUInt(novelKey('c', ch).c_str(), 0) != novelCrc(ch)) return false;
  File f = LittleFS.open(path, "r");
  bool ok = f && f.size() == novelSize(ch);
  f.close();
  return ok;
}

void novelRemoveChapter(int ch) {
  LittleFS.remove(novelChapterPath(ch));
  novelPrefs.remove(novelKey('c', ch).c_str());
}

bool novelIndexValid(const uint8_t* data, size_t len, int& count) {
  if (len < (size_t)NOVEL_HEADER_BYTES || memcmp(data, "NVL2", 4) != 0) return false;
  count = data[4] | (data[5] << 8);
  return len == (size_t)(NOVEL_HEADER_BYTES + count * NOVEL_ENTRY_BYTES);
}

uint8_t* novelReadFile(const char* path, size_t& len) {
  File f = LittleFS.open(path, "r");
  if (!f) return nullptr;
  len = f.size();
  uint8_t* buf = (uint8_t*)malloc(len ? len : 1);
  if (buf && f.read(buf, len) != len) { free(buf); buf = nullptr; }
  f.close();
  return buf;
}

bool novelLoadIndex() {
  if (novelIndex) { free(novelIndex); novelIndex = nullptr; }
  novelChapterCount = 0;
  String path = novelBookDir() + "/index.bin";
  size_t len = 0;
  uint8_t* data = novelReadFile(path.c_str(), len);
  int count = 0;
  if (!data || !novelIndexValid(data, len, count)) {
    if (data) free(data);
    return false;
  }
  novelIndex = data;
  novelChapterCount = count;
  return true;
}

// ---------------------------------------------------------------- PackBits
/// คลาย PackBits (ตรงกับ packbits() ใน render_pages.py): n 0..127 = คัดลอก n+1 bytes, n 129..255 = byte ถัดไปซ้ำ 257-n ครั้ง
/// คืน false ถ้าข้อมูลเสีย (ไม่ครบ out_len พอดี) - กันอ่านเกิน buffer
bool novelUnpack(const uint8_t* in, size_t in_len, uint8_t* out, size_t out_len) {
  size_t i = 0, o = 0;
  while (o < out_len) {
    if (i >= in_len) return false;
    uint8_t n = in[i++];
    if (n < 128) {
      size_t cnt = (size_t)n + 1;
      if (i + cnt > in_len || o + cnt > out_len) return false;
      memcpy(out + o, in + i, cnt);
      i += cnt;
      o += cnt;
    } else if (n > 128) {
      size_t cnt = 257 - (size_t)n;
      if (i >= in_len || o + cnt > out_len) return false;
      memset(out + o, in[i++], cnt);
      o += cnt;
    } // n == 128 ไม่ใช้ (ข้าม)
  }
  return true;
}

// ---------------------------------------------------------------- ดาวน์โหลด
/// ตั้ง token/repo ใน secrets.h แล้วไหม (WiFi เช็คตอนต่อจริง - ตั้งบนบอร์ดได้)
bool novelConfigured() {
  return strlen(GITHUB_TOKEN) > 0 && strlen(NOVEL_OWNER) > 0 && strlen(NOVEL_REPO) > 0;
}

// ช่วงที่ออนไลน์ (WiFi + TLS) - ใช้ซ้ำหลายไฟล์ ไม่ต้อง TLS handshake ใหม่ทุกไฟล์
WiFiClientSecure* novelClient = nullptr;
HTTPClient* novelHttp = nullptr;

/// ต่อเน็ตผ่าน gadgetConnectWifi (wifi_setup.h): วงที่ตั้งบนบอร์ด + secrets.h ที่สแกนเจอ เรียงตามสัญญาณ
bool novelConnectWifi() {
  return gadgetConnectWifi();
}

void novelGoOffline() {
  if (novelHttp) { novelHttp->end(); delete novelHttp; novelHttp = nullptr; }
  if (novelClient) { delete novelClient; novelClient = nullptr; }
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);
}

/// ต่อ WiFi + เตรียม HTTPS - แสดงข้อความ error บนจอเองถ้าไม่สำเร็จ
bool novelGoOnline() {
  if (novelHttp) return true;
  if (!novelConfigured()) {
    showDisplayMessage("No GitHub token", "fill secrets.h");
    delay(2000);
    return false;
  }
  if (!novelConnectWifi()) { // gadgetConnectWifi แสดงเหตุผลบนจอเองแล้ว
    novelGoOffline();
    return false;
  }
  showDisplayMessage("Online", "getting time...");
  configTime(0, 0, "pool.ntp.org", "time.google.com"); // TLS ตรวจวันหมดอายุใบรับรอง ต้องมีเวลาจริง
  for (int i = 0; i < 50 && time(nullptr) < 1700000000; i++) delay(100);
  novelClient = new WiFiClientSecure();
  novelClient->setCACert(GITHUB_ROOT_CA);
  novelHttp = new HTTPClient();
  novelHttp->setReuse(true);
  novelHttp->setTimeout(15000);
  return true;
}

/// ดาวน์โหลดไฟล์จาก branch pages ผ่าน GitHub API (repo ส่วนตัวต้องใช้ token) -> เขียนลง LittleFS
/// คืน HTTP status (200 = สำเร็จ) หรือค่าติดลบ
int novelFetch(const char* name, const char* dest) {
  if (!novelHttp) return -10;
  String url = String("https://api.github.com/repos/") + NOVEL_OWNER + "/" + NOVEL_REPO + "/contents/" + name +
               "?ref=" + NOVEL_BRANCH;
  if (!novelHttp->begin(*novelClient, url)) return -1;
  novelHttp->addHeader("Authorization", String("Bearer ") + GITHUB_TOKEN);
  novelHttp->addHeader("Accept", "application/vnd.github.raw");
  novelHttp->addHeader("X-GitHub-Api-Version", "2022-11-28");
  novelHttp->setUserAgent("PocketGadget-Reader");
  int code = novelHttp->GET();
  if (code == 200) {
    File f = LittleFS.open(dest, "w");
    if (!f) {
      code = -2;
    } else {
      int written = novelHttp->writeToStream(&f);
      f.close();
      if (written < 0) code = written;
    }
  }
  novelHttp->end();
  return code;
}

/// ทำที่ว่างให้พอ need bytes โดยลบตอนที่อยู่ห่างจาก keepCh มากที่สุด (ตอนก่อนหน้าโดนก่อน)
/// ไม่ลบ keepCh..keepCh+NOVEL_AHEAD
bool novelEnsureSpace(size_t need, int keepCh) {
  while (LittleFS.totalBytes() - LittleFS.usedBytes() < need + NOVEL_FS_MARGIN) {
    // 1) ตอนของเรื่องอื่นโดนลบก่อน (ไล่จากรายชื่อไฟล์ในโฟลเดอร์ ไม่เดาชื่อ)
    bool freed = false;
    for (int b = 1; b <= 30 && !freed; b++) {
      if (b == novelBook) continue;
      char dir[20];
      snprintf(dir, sizeof(dir), "%s/b%02d", NOVEL_DIR, b);
      File d = LittleFS.open(dir);
      if (!d || !d.isDirectory()) continue;
      for (File f = d.openNextFile(); f; f = d.openNextFile()) {
        String n = f.name();
        f.close();
        if (!n.startsWith("ch")) continue;
        LittleFS.remove(String(dir) + "/" + n);
        novelPrefs.remove((String("b") + b + "c" + (n.substring(2, 5).toInt() - 1)).c_str());
        Serial.printf("[Reader] ที่เต็ม - ลบเรื่อง %d %s\n", b, n.c_str());
        freed = true;
        break;
      }
      d.close();
    }
    if (freed) continue;
    // 2) เรื่องนี้: ตอนที่ไกลจากตอนที่อ่านที่สุด
    int victim = -1, worst = -1;
    for (int ch = 0; ch < novelChapterCount + 50; ch++) {
      if (ch >= keepCh && ch <= keepCh + NOVEL_AHEAD) continue;
      if (!LittleFS.exists(novelChapterPath(ch))) continue;
      int dist = (ch < keepCh) ? (keepCh - ch) * 2 + 1 : (ch - keepCh) * 2; // ตอนที่อ่านผ่านแล้วถูกลบก่อน
      if (dist > worst) { worst = dist; victim = ch; }
    }
    if (victim < 0) return false;
    Serial.printf("[Reader] ที่เต็ม - ลบตอน %d\n", victim + 1);
    novelRemoveChapter(victim);
  }
  return true;
}

/// โหลดตอน ch (ต้องออนไลน์อยู่แล้ว) - คืน true ถ้าได้ไฟล์ครบตรงขนาด
bool novelDownloadChapter(int ch, int keepCh) {
  if (!novelEnsureSpace(novelSize(ch), keepCh)) {
    showDisplayMessage("Storage full", "chapter too big?");
    delay(1500);
    return false;
  }
  char line2[24];
  snprintf(line2, sizeof(line2), "chapter %d (%uKB)", ch + 1, (unsigned)(novelSize(ch) / 1024));
  showDisplayMessage("Downloading", line2);
  char name[24];
  snprintf(name, sizeof(name), "b%02d/ch%03d.bin", novelBook, ch + 1);
  String tmp = String(NOVEL_DIR) + "/tmp.bin";
  int code = novelFetch(name, tmp.c_str());
  File f = LittleFS.open(tmp, "r");
  size_t got = f ? f.size() : 0;
  f.close();
  if (code != 200 || got != novelSize(ch)) {
    Serial.printf("[Reader] โหลด %s ไม่สำเร็จ (code %d, %u/%u bytes)\n", name, code, (unsigned)got,
                  (unsigned)novelSize(ch));
    LittleFS.remove(tmp);
    return false;
  }
  String path = novelChapterPath(ch);
  LittleFS.remove(path);
  LittleFS.rename(tmp, path);
  novelPrefs.putUInt(novelKey('c', ch).c_str(), novelCrc(ch));
  return true;
}

/// ให้ตอน ch พร้อมอ่าน: มีอยู่แล้วก็จบ ไม่มีก็ต่อเน็ตโหลด (แล้วตัดเน็ต)
bool novelEnsureChapter(int ch) {
  if (novelCached(ch)) return true;
  if (!novelGoOnline()) return false;
  bool ok = novelDownloadChapter(ch, ch);
  novelGoOffline();
  if (!ok) {
    showDisplayMessage("Download failed", "see Serial");
    delay(2000);
  }
  return ok;
}

/// Sync: index ใหม่ -> ลบตอนที่ repo แก้แล้ว -> โหลดตอนที่อ่านอยู่ + อีก NOVEL_AHEAD ตอน
void runNovelSync() {
  if (!novelFsReady) {
    showDisplayMessage("Sync: no storage", "Partition=Custom?");
    delay(2000);
    return;
  }
  if (!novelGoOnline()) return;

  showDisplayMessage("Sync", "index...");
  novelFetch("library.bin", "/novel/library.bin"); // รายชื่อเรื่อง (ไม่สำเร็จไม่เป็นไร)
  LittleFS.mkdir(novelBookDir());
  String newIndexPath = novelBookDir() + "/index.new";
  String remoteIndex = String("b") + (novelBook < 10 ? "0" : "") + String(novelBook) + "/index.bin";
  int code = novelFetch(remoteIndex.c_str(), newIndexPath.c_str());
  size_t newLen = 0;
  uint8_t* newIndex = (code == 200) ? novelReadFile(newIndexPath.c_str(), newLen) : nullptr;
  int newCount = 0;
  if (!newIndex || !novelIndexValid(newIndex, newLen, newCount)) {
    char msg[24];
    if (code != 200) snprintf(msg, sizeof(msg), "index error %d", code);
    else snprintf(msg, sizeof(msg), "bad index.bin");
    Serial.printf("[Reader] %s (401=token, 404=owner/repo/branch ผิด หรือยังไม่มี branch pages)\n", msg);
    if (newIndex) free(newIndex);
    showDisplayMessage("Sync failed", msg);
    novelGoOffline();
    delay(2500);
    return;
  }
  // สลับเป็น index ใหม่ แล้วลบตอนที่เก็บไว้แต่ crc ไม่ตรง (repo แก้แล้ว) / ตอนที่ถูกลบออกจาก repo
  free(newIndex);
  String indexPath = novelBookDir() + "/index.bin";
  LittleFS.remove(indexPath);
  LittleFS.rename(newIndexPath, indexPath);
  novelLoadIndex();
  int dropped = 0;
  for (int ch = 0; ch < novelChapterCount + 50; ch++) {
    if (!LittleFS.exists(novelChapterPath(ch))) continue;
    if (ch >= novelChapterCount || !novelCached(ch)) {
      novelRemoveChapter(ch);
      dropped++;
    }
  }

  int from = novelPrefs.getUShort(novelKey('L', 0).c_str(), 0);
  if (from >= novelChapterCount) from = 0;
  int got = 0, failed = 0;
  for (int ch = from; ch < novelChapterCount && ch <= from + NOVEL_AHEAD; ch++) {
    if (novelCached(ch)) continue;
    if (novelDownloadChapter(ch, from)) got++;
    else failed++;
  }
  novelGoOffline();

  char l1[24], l2[24];
  snprintf(l1, sizeof(l1), "%d chapters online", novelChapterCount);
  if (failed) snprintf(l2, sizeof(l2), "+%d saved, %d FAILED", got, failed);
  else snprintf(l2, sizeof(l2), "+%d saved, %d updated", got, dropped);
  Serial.printf("[Reader] Sync: %s, %s - LittleFS %u/%u bytes\n", l1, l2, (unsigned)LittleFS.usedBytes(),
                (unsigned)LittleFS.totalBytes());
  showDisplayMessage(l1, l2);
  delay(2000);
}

// ---------------------------------------------------------------- อ่าน
void novelDrawStrip(int y, const uint8_t* strip, bool highlight) {
  if (highlight) {
    display.fillRect(0, y, 128, 16, SSD1306_WHITE);
    display.drawBitmap(0, y, strip, 128, 16, SSD1306_BLACK);
  } else {
    display.drawBitmap(0, y, strip, 128, 16, SSD1306_WHITE);
  }
}

/// อ่านหน้า page ของตอน ch ลง novelPage: ตารางตำแหน่ง 8 bytes + ข้อมูลหน้านั้น แล้วคลาย PackBits
bool novelLoadPage(int ch, int page) {
  static uint8_t packed[NOVEL_PAGE_BYTES * 2]; // PackBits แย่สุด ~1032 bytes ต่อหน้า
  File f = LittleFS.open(novelChapterPath(ch), "r");
  if (!f) return false;
  uint8_t offs[8];
  bool ok = f.seek((size_t)page * 4) && f.read(offs, 8) == 8;
  uint32_t start = novelU32(offs), end = novelU32(offs + 4);
  ok = ok && end > start && end - start <= sizeof(packed) && f.seek(start) &&
       f.read(packed, end - start) == end - start;
  f.close();
  return ok && novelUnpack(packed, end - start, novelPage, NOVEL_PAGE_BYTES);
}

void novelSaveBookmark(int ch, int page) {
  novelPrefs.putUShort(novelKey('p', ch).c_str(), page);
  novelPrefs.putUShort(novelKey('L', 0).c_str(), ch);
  novelPrefs.putUShort(novelKey('G', 0).c_str(), page);
}

int novelBookmark(int ch) {
  return novelPrefs.getUShort(novelKey('p', ch).c_str(), 0);
}

/// หน้าอ่าน: < > เปลี่ยนหน้า (ข้ามตอนเอง - ตอนถัดไปไม่มีในเครื่องจะโหลดให้), OK โชว์ตอน/หน้า, BACK กลับ
void runNovelRead(int ch, int page) {
  if (ch >= novelChapterCount) return;
  if (!novelEnsureChapter(ch)) return;
  if (page >= novelPages(ch)) page = 0;
  waitButtonsReleased();
  bool dirty = true;
  unsigned long overlayUntil = millis() + 1500; // เปิดมาโชว์ตำแหน่งแป๊บนึง
  int turns = 0;
  int holdDir = 0;                 // กดค้าง: +1 ถัดไป, -1 ย้อน, 0 ไม่ได้ค้าง
  unsigned long holdStart = 0, lastRepeat = 0;

  while (true) {
    if (dirty && displayReady) {
      display.clearDisplay();
      if (novelLoadPage(ch, page)) {
        display.drawBitmap(0, 0, novelPage, 128, 64, SSD1306_WHITE);
      } else {
        display.setCursor(0, 24);
        display.setTextColor(SSD1306_WHITE);
        display.println("Page read error");
        display.println("BACK > Sync again");
      }
      if (millis() < overlayUntil) {
        display.fillRect(0, 54, 128, 10, SSD1306_BLACK);
        display.fillRect(0, 55, 128, 9, SSD1306_WHITE);
        display.setTextColor(SSD1306_BLACK);
        display.setCursor(2, 56);
        display.printf("Ch %d/%d  p %d/%d", ch + 1, novelChapterCount, page + 1, novelPages(ch));
        display.setTextColor(SSD1306_WHITE);
      }
      display.display();
      dirty = false;
    }
    if (overlayUntil && millis() >= overlayUntil) { overlayUntil = 0; dirty = true; }

    // กดค้าง < / > = เลื่อนรัว: ค้าง 0.4 วิ เริ่มทีละหน้า (~10 หน้า/วิ), ค้างเกิน 2 วิ ทีละ 5 หน้า (~50 หน้า/วิ)
    // ระหว่างค้างโชว์ตอน/หน้าตลอด และหยุดที่ขอบตอน (ไม่ข้ามตอน/ไม่โหลดเน็ตระหว่างรัว - ปล่อยแล้วกดอีกทีค่อยข้าม)
    {
      int dir = (btnNext.isPressed() ? 1 : 0) - (btnPrev.isPressed() ? 1 : 0);
      if (dir != 0 && dir == holdDir && millis() - holdStart >= 400 && millis() - lastRepeat >= 100) {
        int step = (millis() - holdStart >= 2000) ? 5 : 1;
        int target = page + dir * step;
        if (target < 0) target = 0;
        if (target > novelPages(ch) - 1) target = novelPages(ch) - 1;
        if (target != page) {
          turns += abs(target - page);
          page = target;
          dirty = true;
        }
        overlayUntil = millis() + 800;
        lastRepeat = millis();
      }
      if (dir != holdDir) { holdDir = dir; holdStart = millis(); lastRepeat = millis(); }
    }

    if (btnNext.consumeJustPressed()) {
      if (page + 1 < novelPages(ch)) {
        page++;
      } else if (ch + 1 < novelChapterCount) {
        novelSaveBookmark(ch, page);
        if (novelEnsureChapter(ch + 1)) {
          ch++;
          page = 0;
          overlayUntil = millis() + 1500; // ขึ้นตอนใหม่ -> บอกว่าตอนไหน
        }
        waitButtonsReleased();
      } else {
        showDisplayMessage("The End", "(last page)");
        delay(1000);
      }
      dirty = true;
      turns++;
    }
    if (btnPrev.consumeJustPressed()) {
      if (page > 0) {
        page--;
      } else if (ch > 0) {
        novelSaveBookmark(ch, page);
        if (novelEnsureChapter(ch - 1)) {
          ch--;
          page = novelPages(ch) - 1;
          overlayUntil = millis() + 1500;
        }
        waitButtonsReleased();
      }
      dirty = true;
      turns++;
    }
    if (btnOk.consumeJustPressed()) {
      overlayUntil = millis() + 2000;
      dirty = true;
    }
    if (turns >= 5 && holdDir == 0) { // เซฟที่คั่นทุก 5 หน้า (หลังปล่อยปุ่ม) + ตอนออก/ข้ามตอน
      novelSaveBookmark(ch, page);
      turns = 0;
    }
    if (btnBack.consumeJustPressed()) {
      novelSaveBookmark(ch, page);
      return;
    }
    delay(20);
  }
}

/// หน้าของ 1 เรื่อง: ชื่อเรื่อง + [Continue, Sync, ตอน 1..N] (3 แถวต่อจอ)
/// ตอนที่เก็บไว้ในเครื่องแล้ว (อ่านได้ไม่ต้องใช้เน็ต) มีจุดเล็กมุมขวา
void runNovelBook() {
  if (novelFsReady) novelLoadIndex();

  int cursor = 0, scrollTop = 0;
  const int ROWS = 3;
  bool dirty = true;
  waitButtonsReleased();

  while (true) {
    int itemCount = 2 + novelChapterCount; // Continue, Sync, ตอนต่างๆ
    if (cursor >= itemCount) cursor = itemCount - 1;
    if (cursor < scrollTop) scrollTop = cursor;
    if (cursor >= scrollTop + ROWS) scrollTop = cursor - ROWS + 1;

    if (dirty && displayReady) {
      display.clearDisplay();
      display.setTextSize(1);
      if (novelIndex) {
        display.drawBitmap(0, 0, novelBookTitle(), 128, 16, SSD1306_WHITE);
      } else {
        display.setTextColor(SSD1306_WHITE);
        display.setCursor(0, 4);
        display.print("Reader");
      }
      for (int r = 0; r < ROWS; r++) {
        int i = scrollTop + r;
        if (i >= itemCount) break;
        int y = 16 + r * 16;
        bool hl = (i == cursor);
        if (i >= 2) {
          int ch = i - 2;
          novelDrawStrip(y, novelTitle(ch), hl);
          if (novelCached(ch)) { // จุด = อ่านออฟไลน์ได้
            display.fillRect(123, y + 6, 4, 4, hl ? SSD1306_WHITE : SSD1306_BLACK);
            display.fillRect(124, y + 7, 2, 2, hl ? SSD1306_BLACK : SSD1306_WHITE);
          }
          continue;
        }
        if (hl) display.fillRect(0, y, 128, 16, SSD1306_WHITE);
        display.setTextColor(hl ? SSD1306_BLACK : SSD1306_WHITE);
        display.setCursor(2, y + 4);
        if (i == 0) {
          if (novelChapterCount) {
            display.printf("Continue  Ch%d p%d", novelPrefs.getUShort(novelKey('L', 0).c_str(), 0) + 1,
                           novelPrefs.getUShort(novelKey('G', 0).c_str(), 0) + 1);
          } else {
            display.print("(no novel yet)");
          }
        } else {
          display.print(novelConfigured() ? "Sync (download)" : "Sync - set secrets.h");
        }
        display.setTextColor(SSD1306_WHITE);
      }
      display.display();
      dirty = false;
    }

    if (btnNext.consumeJustPressed()) { cursor = (cursor + 1) % itemCount; dirty = true; }
    if (btnPrev.consumeJustPressed()) { cursor = (cursor - 1 + itemCount) % itemCount; dirty = true; }
    if (btnBack.consumeJustPressed()) return;
    if (btnOk.consumeJustPressed()) {
      if (cursor == 0) {
        if (novelChapterCount) {
          int ch = novelPrefs.getUShort(novelKey('L', 0).c_str(), 0);
          runNovelRead(ch < novelChapterCount ? ch : 0, novelPrefs.getUShort(novelKey('G', 0).c_str(), 0));
        }
      } else if (cursor == 1) {
        runNovelSync();
      } else {
        int ch = cursor - 2;
        runNovelRead(ch, novelBookmark(ch));
      }
      waitButtonsReleased();
      dirty = true;
    }
    delay(30);
  }
}

// ---------------------------------------------------------------- หลายเรื่อง
uint8_t* novelLib = nullptr; // library.bin: "NLB1" | u16 เรื่อง | u16 0 | ชื่อเรื่อง 128x16 x เรื่อง
int novelBookCount = 0;

bool novelLoadLibrary() {
  if (novelLib) { free(novelLib); novelLib = nullptr; }
  novelBookCount = 0;
  size_t len = 0;
  uint8_t* d = novelReadFile("/novel/library.bin", len);
  if (!d || len < 8 || memcmp(d, "NLB1", 4) != 0 || len != (size_t)(8 + novelU16(d + 4) * NOVEL_STRIP_BYTES)) {
    if (d) free(d);
    return false;
  }
  novelLib = d;
  novelBookCount = novelU16(d + 4);
  return true;
}

/// Reader: รายชื่อเรื่อง [Sync, เรื่อง 1..N] - มีเรื่องเดียวเข้าเรื่องนั้นเลย
void runReader() {
  if (!novelFsReady) {
    novelFsReady = LittleFS.begin(true); // ครั้งแรกจะ format เอง (~ไม่กี่วินาที)
    if (novelFsReady) {
      LittleFS.mkdir(NOVEL_DIR);
      // ย้ายจากรุ่นเรื่องเดียว: ไฟล์เก่าอยู่ตรง /novel/ - ลบทิ้ง (Sync ใหม่จะโหลดเข้า /novel/b01/)
      File d = LittleFS.open(NOVEL_DIR);
      std::vector<String> old;
      for (File f = d.openNextFile(); f; f = d.openNextFile()) {
        String n = f.name();
        if (!f.isDirectory() && n != "library.bin") old.push_back(String(NOVEL_DIR) + "/" + n);
        f.close();
      }
      d.close();
      for (auto& o : old) LittleFS.remove(o);
    }
  }
  novelPrefs.begin("novel", false);
  novelLoadLibrary();
  if (novelBookCount == 1) {
    novelBook = 1;
    runNovelBook();
    novelPrefs.end();
    return;
  }

  int cursor = 0, scrollTop = 0;
  const int ROWS = 4;
  bool dirty = true;
  waitButtonsReleased();
  while (true) {
    int itemCount = 1 + novelBookCount;
    if (cursor >= itemCount) cursor = itemCount - 1;
    if (cursor < scrollTop) scrollTop = cursor;
    if (cursor >= scrollTop + ROWS) scrollTop = cursor - ROWS + 1;
    if (dirty && displayReady) {
      display.clearDisplay();
      for (int r = 0; r < ROWS; r++) {
        int i = scrollTop + r;
        if (i >= itemCount) break;
        int y = r * 16;
        bool hl = (i == cursor);
        if (i >= 1) {
          novelDrawStrip(y, novelLib + 8 + (i - 1) * NOVEL_STRIP_BYTES, hl);
          continue;
        }
        if (hl) display.fillRect(0, y, 128, 16, SSD1306_WHITE);
        display.setTextColor(hl ? SSD1306_BLACK : SSD1306_WHITE);
        display.setCursor(2, y + 4);
        display.print(novelBookCount ? "Sync book list" : "Sync (first time)");
        display.setTextColor(SSD1306_WHITE);
      }
      display.display();
      dirty = false;
    }
    if (btnNext.consumeJustPressed()) { cursor = (cursor + 1) % itemCount; dirty = true; }
    if (btnPrev.consumeJustPressed()) { cursor = (cursor - 1 + itemCount) % itemCount; dirty = true; }
    if (btnBack.consumeJustPressed()) {
      novelPrefs.end();
      return;
    }
    if (btnOk.consumeJustPressed()) {
      if (cursor == 0) {
        novelBook = 1; // Sync ครั้งแรก = เรื่องที่ 1 + รายชื่อเรื่อง
        runNovelSync();
        novelLoadLibrary();
      } else {
        novelBook = cursor;
        runNovelBook();
      }
      waitButtonsReleased();
      dirty = true;
    }
    delay(30);
  }
}
