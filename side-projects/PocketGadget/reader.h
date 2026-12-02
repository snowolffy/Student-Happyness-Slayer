// Reader - อ่านนิยายตัวเองจาก GitHub repo ส่วนตัว (ดู side-projects/NovelReader/novel-repo-template)
//
// ESP32 วาดภาษาไทยเองไม่ได้ -> GitHub Actions ใน repo นิยายวาดทุกหน้าเป็นภาพ 128x64 ไว้ใน branch "pages"
// Reader แค่ดาวน์โหลดภาพ (Sync) เก็บใน LittleFS แล้วอ่านออฟไลน์ - ใช้เน็ตเฉพาะตอน Sync
//
// ไฟล์จาก branch pages:
//   index.bin  "NVL1" | u16 ตอน | u16 0 | ชื่อเรื่อง 128x16 | ต่อตอน: u16 หน้า | u16 0 | u32 crc32 | ชื่อตอน 128x16
//   chNNN.bin  หน้าละ 1024 bytes (128x64 1bpp แถวละ 16 bytes MSB ซ้าย) = รูปแบบ drawBitmap
// Sync โหลดเฉพาะตอนที่ crc32 เปลี่ยน
//
// secrets.h (เพิ่มเป็น #define - secrets.h เก่าที่มีแค่ LAMP_SECRET ยัง compile ได้ แค่ Sync ไม่ได้):
//   WIFI_SSID_1 / WIFI_PASS_1 (+ _2 ไม่บังคับ), GITHUB_TOKEN (fine-grained, Contents: Read-only),
//   NOVEL_OWNER, NOVEL_REPO, NOVEL_BRANCH (ปกติ "pages")

#pragma once
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <LittleFS.h>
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
const int NOVEL_ENTRY_BYTES = 8 + NOVEL_STRIP_BYTES;
const int NOVEL_HEADER_BYTES = 8 + NOVEL_STRIP_BYTES;
const char* NOVEL_DIR = "/novel";

bool novelFsReady = false;
uint8_t* novelIndex = nullptr; // index.bin ทั้งไฟล์ใน RAM (100 ตอน ~26KB)
int novelChapterCount = 0;
uint8_t novelPage[NOVEL_PAGE_BYTES];
Preferences novelPrefs;        // namespace "novel": lastCh, lastPg, p<ตอน>

// ---------------------------------------------------------------- index
uint16_t novelU16(const uint8_t* p) { return p[0] | (p[1] << 8); }
uint32_t novelU32(const uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }
const uint8_t* novelEntry(int ch) { return novelIndex + NOVEL_HEADER_BYTES + ch * NOVEL_ENTRY_BYTES; }
int novelPages(int ch) { return novelU16(novelEntry(ch)); }
uint32_t novelCrc(int ch) { return novelU32(novelEntry(ch) + 4); }
const uint8_t* novelTitle(int ch) { return novelEntry(ch) + 8; }
const uint8_t* novelBookTitle() { return novelIndex + 8; }

String novelChapterPath(int ch) {
  char buf[24];
  snprintf(buf, sizeof(buf), "%s/ch%03d.bin", NOVEL_DIR, ch + 1);
  return String(buf);
}

/// ตรวจ index ในหน่วยความจำ: magic + ขนาดตรงกับจำนวนตอน
bool novelIndexValid(const uint8_t* data, size_t len, int& count) {
  if (len < (size_t)NOVEL_HEADER_BYTES || memcmp(data, "NVL1", 4) != 0) return false;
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
  String path = String(NOVEL_DIR) + "/index.bin";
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

// ---------------------------------------------------------------- Sync
bool novelConfigured() {
  return strlen(WIFI_SSID_1) > 0 && strlen(GITHUB_TOKEN) > 0 && strlen(NOVEL_OWNER) > 0 && strlen(NOVEL_REPO) > 0;
}

/// ดาวน์โหลดไฟล์จาก branch pages ผ่าน GitHub API (repo ส่วนตัวต้องใช้ token) -> เขียนลง LittleFS
/// คืน HTTP status (200 = สำเร็จ) หรือค่าติดลบของ HTTPClient
int novelFetch(HTTPClient& http, WiFiClientSecure& client, const char* name, const char* dest) {
  String url = String("https://api.github.com/repos/") + NOVEL_OWNER + "/" + NOVEL_REPO + "/contents/" + name +
               "?ref=" + NOVEL_BRANCH;
  if (!http.begin(client, url)) return -1;
  http.addHeader("Authorization", String("Bearer ") + GITHUB_TOKEN);
  http.addHeader("Accept", "application/vnd.github.raw");
  http.addHeader("X-GitHub-Api-Version", "2022-11-28");
  http.setUserAgent("PocketGadget-Reader");
  int code = http.GET();
  if (code == 200) {
    File f = LittleFS.open(dest, "w");
    if (!f) {
      code = -2;
    } else {
      int written = http.writeToStream(&f);
      f.close();
      if (written < 0) code = written;
    }
  }
  http.end();
  return code;
}

bool novelConnectWifi() {
  const char* ssids[] = {WIFI_SSID_1, WIFI_SSID_2};
  const char* passes[] = {WIFI_PASS_1, WIFI_PASS_2};
  WiFi.mode(WIFI_STA);
  for (int i = 0; i < 2; i++) {
    if (strlen(ssids[i]) == 0) continue;
    showDisplayMessage("WiFi:", ssids[i]);
    WiFi.begin(ssids[i], passes[i]);
    unsigned long start = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - start < 15000) {
      if (btnBack.consumeJustPressed()) return false;
      delay(100);
    }
    if (WiFi.status() == WL_CONNECTED) {
      Serial.printf("[Reader] WiFi ต่อแล้ว: %s\n", ssids[i]);
      return true;
    }
    WiFi.disconnect();
  }
  return false;
}

void novelWifiOff() {
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);
}

/// Sync: index ใหม่ -> โหลดเฉพาะตอนที่ crc เปลี่ยน/ยังไม่มี -> ลบตอนเกิน -> สลับ index
void runNovelSync() {
  if (!novelConfigured()) {
    showDisplayMessage("Sync: no settings", "fill secrets.h");
    delay(2000);
    return;
  }
  if (!novelFsReady) {
    showDisplayMessage("Sync: no storage", "Partition=Custom?");
    delay(2000);
    return;
  }
  if (!novelConnectWifi()) {
    showDisplayMessage("WiFi failed", "check secrets.h");
    novelWifiOff();
    delay(2000);
    return;
  }
  showDisplayMessage("Sync", "getting time...");
  configTime(0, 0, "pool.ntp.org", "time.google.com"); // TLS ตรวจวันหมดอายุใบรับรอง ต้องมีเวลาจริง
  for (int i = 0; i < 50 && time(nullptr) < 1700000000; i++) delay(100);

  WiFiClientSecure client;
  client.setCACert(GITHUB_ROOT_CA);
  HTTPClient http;
  http.setReuse(true); // ใช้การเชื่อมต่อเดิมต่อหลายไฟล์ ไม่ต้อง TLS handshake ใหม่ทุกไฟล์
  http.setTimeout(15000);

  showDisplayMessage("Sync", "index...");
  String newIndexPath = String(NOVEL_DIR) + "/index.new";
  int code = novelFetch(http, client, "index.bin", newIndexPath.c_str());
  if (code != 200) {
    char msg[24];
    snprintf(msg, sizeof(msg), "index error %d", code);
    Serial.printf("[Reader] %s (401=token, 404=owner/repo/branch ผิด หรือยังไม่มี branch pages)\n", msg);
    showDisplayMessage("Sync failed", msg);
    novelWifiOff();
    delay(2500);
    return;
  }
  size_t newLen = 0;
  uint8_t* newIndex = novelReadFile(newIndexPath.c_str(), newLen);
  int newCount = 0;
  if (!newIndex || !novelIndexValid(newIndex, newLen, newCount)) {
    if (newIndex) free(newIndex);
    showDisplayMessage("Sync failed", "bad index.bin");
    novelWifiOff();
    delay(2500);
    return;
  }

  int updated = 0, failed = 0;
  for (int ch = 0; ch < newCount; ch++) {
    const uint8_t* e = newIndex + NOVEL_HEADER_BYTES + ch * NOVEL_ENTRY_BYTES;
    int pages = novelU16(e);
    uint32_t crc = novelU32(e + 4);
    String path = novelChapterPath(ch);
    bool same = novelIndex && ch < novelChapterCount && novelCrc(ch) == crc && LittleFS.exists(path) &&
                LittleFS.open(path, "r").size() == (size_t)pages * NOVEL_PAGE_BYTES;
    if (same) continue;
    char line2[24];
    snprintf(line2, sizeof(line2), "chapter %d/%d", ch + 1, newCount);
    showDisplayMessage("Sync", line2);
    char name[16];
    snprintf(name, sizeof(name), "ch%03d.bin", ch + 1);
    String tmp = String(NOVEL_DIR) + "/tmp.bin";
    int c = novelFetch(http, client, name, tmp.c_str());
    if (c == 200) {
      LittleFS.remove(path);
      LittleFS.rename(tmp, path);
      updated++;
    } else {
      Serial.printf("[Reader] โหลด %s ไม่สำเร็จ (%d)\n", name, c);
      failed++;
    }
  }
  // ตอนที่ถูกลบออกจาก repo
  for (int ch = newCount; ch < 999; ch++) {
    String path = novelChapterPath(ch);
    if (!LittleFS.exists(path)) break;
    LittleFS.remove(path);
  }
  free(newIndex);
  String indexPath = String(NOVEL_DIR) + "/index.bin";
  LittleFS.remove(indexPath);
  LittleFS.rename(newIndexPath, indexPath);
  novelLoadIndex();
  novelWifiOff();

  char l1[24], l2[24];
  snprintf(l1, sizeof(l1), "Synced %d chapters", newCount);
  snprintf(l2, sizeof(l2), failed ? "%d updated, %d FAILED" : "%d updated", updated, failed);
  Serial.printf("[Reader] %s, %s - LittleFS ใช้ %u/%u bytes\n", l1, l2, (unsigned)LittleFS.usedBytes(),
                (unsigned)LittleFS.totalBytes());
  showDisplayMessage(l1, l2);
  delay(2000);
}

// ---------------------------------------------------------------- อ่าน
/// วาดแถบ 128x16 (ชื่อตอน/ชื่อเรื่อง) - ไฮไลต์ = พื้นขาวตัวดำ
void novelDrawStrip(int y, const uint8_t* strip, bool highlight) {
  if (highlight) {
    display.fillRect(0, y, 128, 16, SSD1306_WHITE);
    display.drawBitmap(0, y, strip, 128, 16, SSD1306_BLACK);
  } else {
    display.drawBitmap(0, y, strip, 128, 16, SSD1306_WHITE);
  }
}

bool novelLoadPage(int ch, int page) {
  File f = LittleFS.open(novelChapterPath(ch), "r");
  if (!f) return false;
  bool ok = f.seek((size_t)page * NOVEL_PAGE_BYTES) && f.read(novelPage, NOVEL_PAGE_BYTES) == NOVEL_PAGE_BYTES;
  f.close();
  return ok;
}

void novelSaveBookmark(int ch, int page) {
  char key[8];
  snprintf(key, sizeof(key), "p%d", ch);
  novelPrefs.putUShort(key, page);
  novelPrefs.putUShort("lastCh", ch);
  novelPrefs.putUShort("lastPg", page);
}

int novelBookmark(int ch) {
  char key[8];
  snprintf(key, sizeof(key), "p%d", ch);
  return novelPrefs.getUShort(key, 0);
}

/// หน้าอ่าน: < > เปลี่ยนหน้า (ข้ามตอนเอง), OK โชว์ตอน/หน้า 2 วิ, BACK กลับรายชื่อตอน
void runNovelRead(int ch, int page) {
  if (ch >= novelChapterCount) return;
  if (page >= novelPages(ch)) page = 0;
  waitButtonsReleased();
  bool dirty = true;
  unsigned long overlayUntil = millis() + 1500; // เปิดมาโชว์ตำแหน่งแป๊บนึง
  int turns = 0;

  while (true) {
    if (dirty && displayReady) {
      display.clearDisplay();
      if (novelLoadPage(ch, page)) {
        display.drawBitmap(0, 0, novelPage, 128, 64, SSD1306_WHITE);
      } else {
        display.setCursor(0, 24);
        display.setTextColor(SSD1306_WHITE);
        display.println("Chapter not synced");
        display.println("BACK > Sync");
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

    if (btnNext.consumeJustPressed()) {
      if (page + 1 < novelPages(ch)) {
        page++;
      } else if (ch + 1 < novelChapterCount) {
        ch++;
        page = 0;
        overlayUntil = millis() + 1500; // ขึ้นตอนใหม่ -> บอกว่าตอนไหน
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
        ch--;
        page = novelPages(ch) - 1;
        overlayUntil = millis() + 1500;
      }
      dirty = true;
      turns++;
    }
    if (btnOk.consumeJustPressed()) {
      overlayUntil = millis() + 2000;
      dirty = true;
    }
    if (turns >= 5) { // เซฟที่คั่นทุก 5 หน้า + ตอนออก (ไม่เขียน flash ทุกหน้า)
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

/// หน้าแรกของ Reader: ชื่อเรื่อง + [Continue, Sync, ตอน 1..N] (3 แถวต่อจอ)
void runReader() {
  if (!novelFsReady) {
    novelFsReady = LittleFS.begin(true); // ครั้งแรกจะ format เอง (~ไม่กี่วินาที)
    if (novelFsReady) LittleFS.mkdir(NOVEL_DIR);
  }
  novelPrefs.begin("novel", false);
  if (novelFsReady && !novelIndex) novelLoadIndex();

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
          novelDrawStrip(y, novelTitle(i - 2), hl);
          continue;
        }
        if (hl) display.fillRect(0, y, 128, 16, SSD1306_WHITE);
        display.setTextColor(hl ? SSD1306_BLACK : SSD1306_WHITE);
        display.setCursor(2, y + 4);
        if (i == 0) {
          if (novelChapterCount) {
            display.printf("Continue  Ch%d p%d", novelPrefs.getUShort("lastCh", 0) + 1,
                           novelPrefs.getUShort("lastPg", 0) + 1);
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
    if (btnBack.consumeJustPressed()) {
      novelPrefs.end();
      return;
    }
    if (btnOk.consumeJustPressed()) {
      if (cursor == 0) {
        if (novelChapterCount) {
          int ch = novelPrefs.getUShort("lastCh", 0);
          runNovelRead(ch < novelChapterCount ? ch : 0, novelPrefs.getUShort("lastPg", 0));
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
