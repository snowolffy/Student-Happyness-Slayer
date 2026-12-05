/*
  NovelReader8266 - ตัวอ่านนิยายอย่างเดียว บน NodeMCU (ESP8266) + จอ OLED SSD1306 128x64 I2C + ปุ่ม 4 ปุ่ม
  ใช้ข้อมูลชุดเดียวกับ PocketGadget Reader (repo นิยาย branch pages: library.bin, bNN/index.bin, bNN/chNNN.bin)
  ดู side-projects/NovelReader - 2026-12-05

  ต่อสาย: จอ SDA->D2 SCL->D1 VCC->3V3 GND->G
          ปุ่ม (อีกขาลง GND): < D5, > D6, OK D7, BACK D3 (อย่ากด BACK ค้างตอนเสียบไฟ = เข้าโหมดอัปโหลด)
  Board: NodeMCU 1.0 (ESP-12E) · Tools > Flash Size: 4MB (FS:2MB OTA:~1019KB)
  Library: Adafruit SSD1306 + Adafruit GFX · secrets.h: copy จาก secrets.h.example

  ปุ่ม: รายการ < > เลื่อน OK เลือก BACK กลับ · อ่าน: < > เปลี่ยนหน้า (ค้าง = รัว), OK ดูตอน/หน้า, BACK กลับ
  เมนูเรื่อง: Continue / Sync / Display (ความสว่าง 1-100% + เวลาดับจอ) / Screen off / ตอน 1..N
  จอดับอยู่: กดปุ่มแรก = แค่ปลุกจอ
  เก็บตอนที่อ่าน + 2 ตอนถัดไปในเครื่อง ตอนอื่นโหลดเองตอนเปิด (ต้องมีเน็ต) ที่เต็มลบเรื่องอื่น/ตอนไกลสุดก่อน
  ยังไม่ได้ compile/ทดสอบ
*/
#include <ESP8266WiFi.h>
#include <ESP8266HTTPClient.h>
#include <WiFiClientSecure.h>
#include <LittleFS.h>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <time.h>
#include "secrets.h"
#include "github_ca.h"

Adafruit_SSD1306 display(128, 64, &Wire, -1);
const int PIN_PREV = D5, PIN_NEXT = D6, PIN_OK = D7, PIN_BACK = D3;

// ---------------------------------------------------------------- จอ: ความสว่าง + ดับจอเอง
bool screenOn = true;
unsigned long lastAct = 0;
uint8_t brightPct = 60, offIdx = 1;
const uint16_t OFFS[] = {15, 30, 60, 300, 0};
const char* OFF_NAMES[] = {"15s", "30s", "1 min", "5 min", "Never"};

/// 1% = ค่าต่ำสุดทุกตัว (เพดานล่างของจอ), ต่ำกว่า 40% ลด precharge/VCOMH ด้วย (เหมือน PocketGadget)
void applyBright() {
  uint8_t p = constrain(brightPct, 1, 100), pre = 0xF1, vcom = 0x40;
  if (p < 40) { pre = ((1 + (p - 1) * 14 / 39) << 4) | 1; vcom = p >= 20 ? 0x20 : 0; }
  uint8_t cmds[] = {SSD1306_SETCONTRAST, (uint8_t)((p - 1) * 255 / 99), SSD1306_SETPRECHARGE, pre, SSD1306_SETVCOMDETECT, vcom};
  for (uint8_t c : cmds) display.ssd1306_command(c);
}
void ignoreHeld();
void setScreen(bool on) {
  screenOn = on;
  lastAct = millis();
  display.ssd1306_command(on ? SSD1306_DISPLAYON : SSD1306_DISPLAYOFF);
  if (!on) ignoreHeld(); // ปุ่มที่ยังกดค้างตอนดับ ไม่นับเป็นปลุก (บั๊กที่เจอใน PocketGadget)
}

// ---------------------------------------------------------------- ปุ่ม (จอดับ: กดแรก = แค่ปลุก)
struct Btn {
  int pin;
  bool last, ign;
  bool raw() { return digitalRead(pin) == LOW; }
  bool down() {
    bool d = raw();
    if (ign) { if (!d) ign = false; return false; }
    if (d) {
      if (!screenOn) { setScreen(true); ign = true; return false; }
      lastAct = millis();
    }
    if (screenOn && OFFS[offIdx] && millis() - lastAct > OFFS[offIdx] * 1000UL) setScreen(false);
    return d;
  }
  bool pressed() { bool d = down(), p = d && !last; last = d; return p; }
};
Btn bPrev = {PIN_PREV}, bNext = {PIN_NEXT}, bOk = {PIN_OK}, bBack = {PIN_BACK};
void ignoreHeld() { for (Btn* b : {&bPrev, &bNext, &bOk, &bBack}) if (b->raw()) b->ign = true; }
void waitRelease() {
  while (bPrev.down() || bNext.down() || bOk.down() || bBack.down()) delay(20);
  bPrev.last = bNext.last = bOk.last = bBack.last = false;
}

void msg(const char* a, const char* b) {
  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);
  display.setCursor(0, 22); display.print(a);
  display.setCursor(0, 36); display.print(b);
  display.display();
}

// ---------------------------------------------------------------- เก็บค่า (ไฟล์ /kv/<key> แทน Preferences)
uint32_t kvGet(const String& k, uint32_t def) {
  File f = LittleFS.open("/kv/" + k, "r");
  if (!f) return def;
  uint32_t v = f.parseInt();
  f.close();
  return v;
}
void kvSet(const String& k, uint32_t v) {
  if (kvGet(k, v + 1) == v) return; // ค่าเดิม ไม่เขียนซ้ำ
  File f = LittleFS.open("/kv/" + k, "w");
  if (f) { f.print(v); f.close(); }
}
void kvDel(const String& k) { LittleFS.remove("/kv/" + k); }

// ---------------------------------------------------------------- index / ไฟล์
const int STRIP = 256, PAGE = 1024, ENTRY = 12 + STRIP, HDR = 8 + STRIP, AHEAD = 2;
int book = 1;
uint8_t* lib = nullptr; int bookCount = 0;
uint8_t* idx = nullptr; int chCount = 0;
uint8_t page[PAGE];

uint16_t u16(const uint8_t* p) { return p[0] | (p[1] << 8); }
uint32_t u32(const uint8_t* p) { return p[0] | (p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
const uint8_t* entry(int ch) { return idx + HDR + ch * ENTRY; }
int pages(int ch) { return u16(entry(ch)); }
uint32_t crcOf(int ch) { return u32(entry(ch) + 4); }
uint32_t sizeOf(int ch) { return u32(entry(ch) + 8); }
String bdir(int b = 0) { char s[12]; snprintf(s, sizeof(s), "/b%02d", b ? b : book); return String(s); }
String chPath(int ch, int b = 0) { char s[24]; snprintf(s, sizeof(s), "%s/ch%03d.bin", bdir(b).c_str(), ch + 1); return String(s); }
String key(char c, int ch) { return "b" + String(book) + c + String(ch); }

uint8_t* readFile(const String& p, size_t& n) {
  File f = LittleFS.open(p, "r");
  if (!f) return nullptr;
  n = f.size();
  uint8_t* b = (uint8_t*)malloc(n ? n : 1);
  if (b && f.read(b, n) != n) { free(b); b = nullptr; }
  f.close();
  return b;
}
bool loadLibrary() {
  if (lib) { free(lib); lib = nullptr; }
  bookCount = 0;
  size_t n; uint8_t* d = readFile("/library.bin", n);
  if (!d || n < 8 || memcmp(d, "NLB1", 4) || n != (size_t)(8 + u16(d + 4) * STRIP)) { if (d) free(d); return false; }
  lib = d; bookCount = u16(d + 4);
  return true;
}
bool loadIndex() {
  if (idx) { free(idx); idx = nullptr; }
  chCount = 0;
  size_t n; uint8_t* d = readFile(bdir() + "/index.bin", n);
  if (!d || n < (size_t)HDR || memcmp(d, "NVL2", 4) || n != (size_t)(HDR + u16(d + 4) * ENTRY)) { if (d) free(d); return false; }
  idx = d; chCount = u16(d + 4);
  return true;
}
bool cached(int ch) {
  File f = LittleFS.open(chPath(ch), "r");
  bool ok = f && f.size() == sizeOf(ch) && kvGet(key('c', ch), 0) == crcOf(ch);
  if (f) f.close();
  return ok;
}
void removeCh(int ch) { LittleFS.remove(chPath(ch)); kvDel(key('c', ch)); }

/// PackBits (ตรงกับ render_pages.py / reader.h)
bool unpack(const uint8_t* in, size_t n, uint8_t* out, size_t m) {
  size_t i = 0, o = 0;
  while (o < m) {
    if (i >= n) return false;
    uint8_t c = in[i++];
    if (c < 128) { size_t k = c + 1; if (i + k > n || o + k > m) return false; memcpy(out + o, in + i, k); i += k; o += k; }
    else if (c > 128) { size_t k = 257 - c; if (i >= n || o + k > m) return false; memset(out + o, in[i++], k); o += k; }
  }
  return true;
}
bool loadPage(int ch, int pg) {
  static uint8_t packed[PAGE * 2];
  File f = LittleFS.open(chPath(ch), "r");
  if (!f) return false;
  uint8_t o[8];
  bool ok = f.seek(pg * 4) && f.read(o, 8) == 8;
  uint32_t a = u32(o), b = u32(o + 4);
  ok = ok && b > a && b - a <= sizeof(packed) && f.seek(a) && f.read(packed, b - a) == b - a;
  f.close();
  return ok && unpack(packed, b - a, page, PAGE);
}

// ---------------------------------------------------------------- เน็ต
BearSSL::WiFiClientSecure* tls = nullptr;
BearSSL::X509List* cas = nullptr;

bool online() {
  if (tls) return true;
  if (!strlen(GITHUB_TOKEN)) { msg("No GitHub token", "fill secrets.h"); delay(2000); return false; }
  const char* ss[] = {WIFI_SSID_1, WIFI_SSID_2};
  const char* pp[] = {WIFI_PASS_1, WIFI_PASS_2};
  WiFi.mode(WIFI_STA);
  bool ok = false;
  for (int i = 0; i < 2 && !ok; i++) {
    if (!strlen(ss[i])) continue;
    msg("WiFi:", ss[i]);
    WiFi.begin(ss[i], pp[i]);
    for (unsigned long t = millis(); millis() - t < 15000 && WiFi.status() != WL_CONNECTED;) {
      if (bBack.pressed()) { WiFi.mode(WIFI_OFF); return false; }
      delay(100);
    }
    ok = WiFi.status() == WL_CONNECTED;
  }
  if (!ok) { msg("WiFi failed", "check secrets.h"); WiFi.mode(WIFI_OFF); delay(2000); return false; }
  msg("Online", "getting time...");
  configTime(0, 0, "pool.ntp.org", "time.google.com"); // BearSSL ตรวจวันหมดอายุใบรับรอง
  for (int i = 0; i < 100 && time(nullptr) < 1700000000; i++) delay(100);
  cas = new BearSSL::X509List(GITHUB_ROOT_CA);
  tls = new BearSSL::WiFiClientSecure();
  tls->setTrustAnchors(cas);
  tls->setBufferSizes(16384, 512); // GitHub ไม่รองรับ MFLN -> ต้องรับ 16KB เต็ม (RAM ESP8266 พอดีๆ)
  return true;
}
void offline() {
  delete tls; tls = nullptr;
  delete cas; cas = nullptr;
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);
}
/// ดาวน์โหลด branch pages ผ่าน GitHub API -> LittleFS (200 = สำเร็จ)
int fetch(const String& name, const String& dest) {
  HTTPClient http;
  String url = String("https://api.github.com/repos/") + NOVEL_OWNER + "/" + NOVEL_REPO + "/contents/" + name + "?ref=" + NOVEL_BRANCH;
  if (!http.begin(*tls, url)) return -1;
  http.addHeader("Authorization", String("Bearer ") + GITHUB_TOKEN);
  http.addHeader("Accept", "application/vnd.github.raw");
  http.addHeader("X-GitHub-Api-Version", "2022-11-28");
  http.setUserAgent("NovelReader8266");
  http.setTimeout(20000);
  int code = http.GET();
  if (code == 200) {
    File f = LittleFS.open(dest, "w");
    if (!f) code = -2;
    else { if (http.writeToStream(&f) < 0) code = -3; f.close(); }
  }
  http.end();
  Serial.printf("[fetch] %s -> %d (heap %u)\n", name.c_str(), code, ESP.getFreeHeap());
  return code;
}

/// ทำที่ว่าง: ลบตอนของเรื่องอื่นก่อน แล้วตอนที่ไกลจาก keep ที่สุด (ไม่ลบ keep..keep+AHEAD)
bool ensureSpace(size_t need, int keep) {
  FSInfo fi;
  while (LittleFS.info(fi), fi.totalBytes - fi.usedBytes < need + 24 * 1024) {
    bool freed = false;
    for (int b = 1; b <= 30 && !freed; b++) {
      if (b == book) continue;
      Dir d = LittleFS.openDir(bdir(b));
      while (d.next()) {
        if (!d.fileName().startsWith("ch")) continue;
        LittleFS.remove(bdir(b) + "/" + d.fileName());
        kvDel("b" + String(b) + "c" + String(d.fileName().substring(2, 5).toInt() - 1));
        freed = true;
        break;
      }
    }
    if (freed) continue;
    int victim = -1, worst = -1;
    for (int ch = 0; ch < chCount + 50; ch++) {
      if ((ch >= keep && ch <= keep + AHEAD) || !LittleFS.exists(chPath(ch))) continue;
      int dist = ch < keep ? (keep - ch) * 2 + 1 : (ch - keep) * 2;
      if (dist > worst) { worst = dist; victim = ch; }
    }
    if (victim < 0) return false;
    removeCh(victim);
  }
  return true;
}
bool download(int ch, int keep) {
  if (!ensureSpace(sizeOf(ch), keep)) { msg("Storage full", ""); delay(1500); return false; }
  char line[24], name[20];
  snprintf(line, sizeof(line), "chapter %d (%uKB)", ch + 1, (unsigned)(sizeOf(ch) / 1024));
  msg("Downloading", line);
  snprintf(name, sizeof(name), "b%02d/ch%03d.bin", book, ch + 1);
  int code = fetch(name, "/tmp.bin");
  File f = LittleFS.open("/tmp.bin", "r");
  size_t got = f ? f.size() : 0;
  if (f) f.close();
  if (code != 200 || got != sizeOf(ch)) { LittleFS.remove("/tmp.bin"); return false; }
  LittleFS.remove(chPath(ch));
  LittleFS.rename("/tmp.bin", chPath(ch));
  kvSet(key('c', ch), crcOf(ch));
  return true;
}
bool ensureCh(int ch) {
  if (cached(ch)) return true;
  if (!online()) return false;
  bool ok = download(ch, ch);
  offline();
  if (!ok) { msg("Download failed", "see Serial"); delay(2000); }
  return ok;
}
void sync() {
  if (!online()) return;
  msg("Sync", "index...");
  fetch("library.bin", "/library.bin");
  LittleFS.mkdir(bdir());
  char rn[20]; snprintf(rn, sizeof(rn), "b%02d/index.bin", book);
  int code = fetch(rn, bdir() + "/index.new");
  size_t n; uint8_t* d = code == 200 ? readFile(bdir() + "/index.new", n) : nullptr;
  if (!d || n < 8 || memcmp(d, "NVL2", 4)) {
    if (d) free(d);
    char e[24]; snprintf(e, sizeof(e), "index error %d", code);
    msg("Sync failed", e); offline(); delay(2500); return;
  }
  free(d);
  LittleFS.remove(bdir() + "/index.bin");
  LittleFS.rename(bdir() + "/index.new", bdir() + "/index.bin");
  loadIndex();
  for (int ch = 0; ch < chCount + 50; ch++)
    if (LittleFS.exists(chPath(ch)) && (ch >= chCount || !cached(ch))) removeCh(ch);
  int from = kvGet(key('L', 0), 0);
  if (from >= chCount) from = 0;
  int got = 0, bad = 0;
  for (int ch = from; ch < chCount && ch <= from + AHEAD; ch++)
    if (!cached(ch)) { if (download(ch, from)) got++; else bad++; }
  offline();
  loadLibrary();
  char l[24]; snprintf(l, sizeof(l), bad ? "+%d saved %d FAIL" : "+%d saved", got, bad);
  msg("Synced", l); delay(1800);
}

// ---------------------------------------------------------------- จอ
void strip(int y, const uint8_t* s, bool hl) {
  if (hl) { display.fillRect(0, y, 128, 16, SSD1306_WHITE); display.drawBitmap(0, y, s, 128, 16, SSD1306_BLACK); }
  else display.drawBitmap(0, y, s, 128, 16, SSD1306_WHITE);
}
void textRow(int y, const char* t, bool hl) {
  if (hl) display.fillRect(0, y, 128, 16, SSD1306_WHITE);
  display.setTextColor(hl ? SSD1306_BLACK : SSD1306_WHITE);
  display.setCursor(2, y + 4); display.print(t);
  display.setTextColor(SSD1306_WHITE);
}

void readCh(int ch, int pg) {
  if (ch >= chCount || !ensureCh(ch)) return;
  if (pg >= pages(ch)) pg = 0;
  waitRelease();
  bool dirty = true;
  unsigned long overlay = millis() + 1500, holdAt = 0, rep = 0;
  int holdDir = 0, turns = 0;
  auto save = [&]() { kvSet(key('p', ch), pg); kvSet(key('L', 0), ch); kvSet(key('G', 0), pg); };
  while (true) {
    if (dirty) {
      display.clearDisplay();
      if (loadPage(ch, pg)) display.drawBitmap(0, 0, page, 128, 64, SSD1306_WHITE);
      else { display.setCursor(0, 24); display.print("Page error - Sync"); }
      if (millis() < overlay) {
        display.fillRect(0, 55, 128, 9, SSD1306_WHITE);
        display.setTextColor(SSD1306_BLACK);
        display.setCursor(2, 56); display.printf("Ch %d/%d  p %d/%d", ch + 1, chCount, pg + 1, pages(ch));
        display.setTextColor(SSD1306_WHITE);
      }
      display.display();
      dirty = false;
    }
    if (overlay && millis() >= overlay) { overlay = 0; dirty = true; }
    // ค้าง < > 0.4 วิ = ~10 หน้า/วิ, เกิน 2 วิ = ทีละ 5 หน้า, หยุดที่ขอบตอน
    int dir = (bNext.down() ? 1 : 0) - (bPrev.down() ? 1 : 0);
    if (dir && dir == holdDir && millis() - holdAt >= 400 && millis() - rep >= 100) {
      int t = constrain(pg + dir * (millis() - holdAt >= 2000 ? 5 : 1), 0, pages(ch) - 1);
      if (t != pg) { turns++; pg = t; dirty = true; }
      overlay = millis() + 800; rep = millis();
    }
    if (dir != holdDir) { holdDir = dir; holdAt = rep = millis(); }
    if (bNext.pressed()) {
      if (pg + 1 < pages(ch)) pg++;
      else if (ch + 1 < chCount) { save(); if (ensureCh(ch + 1)) { ch++; pg = 0; overlay = millis() + 1500; } waitRelease(); }
      else { msg("The End", ""); delay(1000); }
      dirty = true; turns++;
    }
    if (bPrev.pressed()) {
      if (pg > 0) pg--;
      else if (ch > 0) { save(); if (ensureCh(ch - 1)) { ch--; pg = pages(ch) - 1; overlay = millis() + 1500; } waitRelease(); }
      dirty = true; turns++;
    }
    if (bOk.pressed()) { overlay = millis() + 2000; dirty = true; }
    if (turns >= 10 && !holdDir) { save(); turns = 0; }
    if (bBack.pressed()) { save(); return; }
    delay(20);
  }
}

/// รายการทั่วไป: rows แถวสูง 16 (top = แถบหัว 16px หรือไม่มี), draw(i, y, hl) วาดแต่ละแถว
template <typename F>
int pickList(int count, int& cursor, const uint8_t* header, F draw) {
  int top = 0, rows = header ? 3 : 4, y0 = header ? 16 : 0;
  bool dirty = true;
  waitRelease();
  while (true) {
    if (cursor >= count) cursor = count - 1;
    if (cursor < top) top = cursor;
    if (cursor >= top + rows) top = cursor - rows + 1;
    if (dirty) {
      display.clearDisplay();
      if (header) display.drawBitmap(0, 0, header, 128, 16, SSD1306_WHITE);
      for (int r = 0; r < rows && top + r < count; r++) draw(top + r, y0 + r * 16, top + r == cursor);
      display.display();
      dirty = false;
    }
    if (bNext.pressed()) { cursor = (cursor + 1) % count; dirty = true; }
    if (bPrev.pressed()) { cursor = (cursor + count - 1) % count; dirty = true; }
    if (bOk.pressed()) return cursor;
    if (bBack.pressed()) return -1;
    delay(30);
  }
}

/// Display: < > ความสว่างทีละ 5% (ค้าง = รัว), OK สลับเวลาดับจอ, BACK เสร็จ (บันทึก)
void displayMenu() {
  bool dirty = true;
  int holdDir = 0;
  unsigned long holdAt = 0, rep = 0;
  waitRelease();
  while (true) {
    int dir = (bNext.down() ? 1 : 0) - (bPrev.down() ? 1 : 0);
    bool step = dir != holdDir ? dir != 0 : (dir && millis() - holdAt >= 400 && millis() - rep >= 120);
    if (dir != holdDir) { holdDir = dir; holdAt = rep = millis(); }
    if (step) {
      rep = millis();
      int v = dir > 0 ? (brightPct == 1 ? 5 : brightPct + 5) : brightPct - 5;
      brightPct = constrain(v, 1, 100);
      applyBright();
      dirty = true;
    }
    if (bOk.pressed()) { offIdx = (offIdx + 1) % 5; dirty = true; }
    if (dirty) {
      display.clearDisplay();
      display.setCursor(0, 0); display.print("Display");
      display.drawFastHLine(0, 10, 128, SSD1306_WHITE);
      display.setCursor(0, 16); display.printf("Brightness %d%%", brightPct);
      display.drawRect(0, 27, 128, 7, SSD1306_WHITE);
      display.fillRect(2, 29, brightPct * 124 / 100, 3, SSD1306_WHITE);
      display.setCursor(0, 40); display.printf("Screen off: %s", OFF_NAMES[offIdx]);
      display.setCursor(0, 56); display.print("<> bright OK off BK");
      display.display();
      dirty = false;
    }
    if (bBack.pressed()) { kvSet("bright", brightPct); kvSet("off", offIdx); return; }
    delay(20);
  }
}

void bookMenu() {
  int cur = 0;
  while (true) {
    loadIndex();
    const int M = 4; // Continue, Sync, Display, Screen off แล้วค่อยรายชื่อตอน
    int sel = pickList(M + chCount, cur, idx ? idx + 8 : nullptr, [](int i, int y, bool hl) {
      if (i >= M) {
        strip(y, entry(i - M) + 12, hl);
        if (cached(i - M)) display.fillRect(124, y + 7, 2, 2, hl ? SSD1306_BLACK : SSD1306_WHITE);
        return;
      }
      char t[24];
      if (i == 0) snprintf(t, sizeof(t), chCount ? "Continue Ch%u p%u" : "(no novel yet)",
                           (unsigned)kvGet(key('L', 0), 0) + 1, (unsigned)kvGet(key('G', 0), 0) + 1);
      else snprintf(t, sizeof(t), i == 1 ? "Sync (download)" : (i == 2 ? "Display" : "Screen off"));
      textRow(y, t, hl);
    });
    if (sel < 0) return;
    if (sel == 0) { if (chCount) readCh(min((int)kvGet(key('L', 0), 0), chCount - 1), kvGet(key('G', 0), 0)); }
    else if (sel == 1) sync();
    else if (sel == 2) displayMenu();
    else if (sel == 3) setScreen(false);
    else readCh(sel - M, kvGet(key('p', sel - M), 0));
  }
}

void setup() {
  Serial.begin(115200);
  for (int p : {PIN_PREV, PIN_NEXT, PIN_OK, PIN_BACK}) pinMode(p, INPUT_PULLUP);
  Wire.begin(D2, D1);
  display.begin(SSD1306_SWITCHCAPVCC, 0x3C);
  display.setTextColor(SSD1306_WHITE);
  if (!LittleFS.begin()) { msg("Formatting...", "first boot"); LittleFS.format(); LittleFS.begin(); }
  LittleFS.mkdir("/kv");
  brightPct = constrain((int)kvGet("bright", 60), 1, 100);
  offIdx = kvGet("off", 1) % 5;
  applyBright();
  lastAct = millis();
  WiFi.mode(WIFI_OFF);
  loadLibrary();
}

void loop() {
  if (bookCount <= 1) { // ยังไม่ Sync หรือมีเรื่องเดียว -> เข้าเรื่องที่ 1 เลย
    book = 1;
    bookMenu();
    loadLibrary();
    return;
  }
  static int cur = 0;
  int sel = pickList(bookCount, cur, nullptr, [](int i, int y, bool hl) { strip(y, lib + 8 + i * STRIP, hl); });
  if (sel >= 0) { book = sel + 1; bookMenu(); }
}
