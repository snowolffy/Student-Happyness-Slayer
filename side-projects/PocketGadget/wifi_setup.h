// ตั้ง WiFi บนบอร์ด: Home > WiFi > Scan & add (เลือกวง + พิมพ์รหัสด้วย 4 ปุ่ม) / ลืมวงที่บันทึกไว้
// บันทึกใน NVS (namespace "wifi") สูงสุด 5 วง - ใช้คู่กับ WIFI_SSID_1..3 ใน secrets.h (ถ้ามี)
// gadgetConnectWifi(): สแกนก่อน แล้วลองเฉพาะวงที่รู้จักและอยู่ในระยะ เรียงจากสัญญาณแรงสุด
//   (ไม่ต้องรอวงที่ไม่อยู่แถวนั้นวงละ 15 วิ) - Reader ใช้ตัวนี้ตอน Sync/โหลดตอน
// include จาก PocketGadget.ino ก่อน reader.h

#pragma once
#include <WiFi.h>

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

const int WIFI_SAVED_MAX = 5;

struct WifiEntry {
  String ssid;
  String pass;
};

/// วงที่บันทึกบนบอร์ด (ใหม่สุดก่อน)
int wifiLoadSaved(WifiEntry* out) {
  Preferences p;
  p.begin("wifi", true);
  int n = p.getUChar("n", 0);
  if (n > WIFI_SAVED_MAX) n = WIFI_SAVED_MAX;
  for (int i = 0; i < n; i++) {
    out[i].ssid = p.getString(("s" + String(i)).c_str(), "");
    out[i].pass = p.getString(("p" + String(i)).c_str(), "");
  }
  p.end();
  return n;
}

void wifiStoreSaved(WifiEntry* list, int n) {
  Preferences p;
  p.begin("wifi", false);
  p.clear();
  p.putUChar("n", n);
  for (int i = 0; i < n; i++) {
    p.putString(("s" + String(i)).c_str(), list[i].ssid);
    p.putString(("p" + String(i)).c_str(), list[i].pass);
  }
  p.end();
}

/// บันทึก/อัปเดตวง - ไปอยู่หน้าสุด, เกิน 5 วงตัดวงเก่าสุดทิ้ง
void wifiRemember(const String& ssid, const String& pass) {
  WifiEntry list[WIFI_SAVED_MAX + 1];
  int n = wifiLoadSaved(list + 1);
  list[0] = {ssid, pass};
  int m = 1;
  for (int i = 1; i <= n && m < WIFI_SAVED_MAX; i++) {
    if (list[i].ssid != ssid) list[m++] = list[i];
  }
  wifiStoreSaved(list, m);
}

void wifiForget(int idx) {
  WifiEntry list[WIFI_SAVED_MAX];
  int n = wifiLoadSaved(list);
  if (idx < 0 || idx >= n) return;
  for (int i = idx; i < n - 1; i++) list[i] = list[i + 1];
  wifiStoreSaved(list, n - 1);
}

/// ต่อวงเดียว รอไม่เกิน timeoutMs - BACK ยกเลิกได้ (คืน -1), สำเร็จ 1, ไม่ติด 0
int wifiTryConnect(const String& ssid, const String& pass, unsigned long timeoutMs) {
  showDisplayMessage("WiFi:", ssid.c_str());
  WiFi.begin(ssid.c_str(), pass.c_str());
  unsigned long start = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - start < timeoutMs) {
    if (btnBack.consumeJustPressed()) {
      WiFi.disconnect();
      return -1;
    }
    delay(100);
  }
  if (WiFi.status() == WL_CONNECTED) return 1;
  WiFi.disconnect();
  return 0;
}

/// ต่อเน็ต: วงที่บันทึก + วงใน secrets.h ที่ "สแกนเจอ" เรียงตามสัญญาณ - คืน true ถ้าติด
bool gadgetConnectWifi() {
  WifiEntry known[WIFI_SAVED_MAX + 3];
  int n = wifiLoadSaved(known);
  const char* ss[] = {WIFI_SSID_1, WIFI_SSID_2, WIFI_SSID_3};
  const char* pp[] = {WIFI_PASS_1, WIFI_PASS_2, WIFI_PASS_3};
  for (int i = 0; i < 3; i++) {
    if (strlen(ss[i]) == 0) continue;
    bool dup = false;
    for (int k = 0; k < n; k++) dup |= (known[k].ssid == ss[i]);
    if (!dup) known[n++] = {ss[i], pp[i]};
  }
  if (n == 0) {
    showDisplayMessage("No WiFi saved", "Home > WiFi");
    delay(2000);
    return false;
  }

  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  showDisplayMessage("WiFi", "scanning...");
  int found = WiFi.scanNetworks();
  // จับคู่วงที่รู้จักกับที่สแกนเจอ เก็บ RSSI แรงสุดของแต่ละวง
  int rssi[WIFI_SAVED_MAX + 3];
  for (int k = 0; k < n; k++) rssi[k] = -1000;
  for (int i = 0; i < found; i++) {
    for (int k = 0; k < n; k++) {
      if (WiFi.SSID(i) == known[k].ssid && WiFi.RSSI(i) > rssi[k]) rssi[k] = WiFi.RSSI(i);
    }
  }
  WiFi.scanDelete();

  bool tried = false;
  for (int round = 0; round < n; round++) {
    int best = -1;
    for (int k = 0; k < n; k++) {
      if (rssi[k] > -1000 && (best < 0 || rssi[k] > rssi[best])) best = k;
    }
    if (best < 0) break;
    tried = true;
    int r = wifiTryConnect(known[best].ssid, known[best].pass, 15000);
    if (r == 1) {
      Serial.printf("[WiFi] ต่อแล้ว: %s (%d dBm)\n", known[best].ssid.c_str(), rssi[best]);
      return true;
    }
    if (r < 0) return false;
    rssi[best] = -1000; // ไม่ติด -> ลองวงถัดไป
  }
  showDisplayMessage(tried ? "WiFi failed" : "No known WiFi", tried ? "wrong password?" : "nearby - Home>WiFi");
  delay(2000);
  return false;
}

// ---------------------------------------------------------------- พิมพ์ข้อความด้วย 4 ปุ่ม
// < > เลื่อนตัวอักษร (ค้าง = เลื่อนรัว), < + > พร้อมกัน = กระโดดกลุ่ม abc -> 123 -> ABC -> #+=
// OK สั้น = ใส่ตัวนั้น, OK ค้าง 1 วิ = เสร็จ
// BACK สั้น = ลบตัวสุดท้าย (ว่างแล้วกดอีก = ยกเลิก), BACK ค้าง 1 วิ = ยกเลิก
const char TEXT_CHARS[] =
    "abcdefghijklmnopqrstuvwxyz0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ !@#$%^&*()-_=+.,?/:;'\"[]{}<>|\\~`";
const int TEXT_CHAR_COUNT = sizeof(TEXT_CHARS) - 1;
// จุดเริ่มแต่ละกลุ่มใน TEXT_CHARS (a=0, 0=26, A=36, ช่องว่าง/สัญลักษณ์=62)
const int TEXT_GROUP_START[] = {0, 26, 36, 62};
const char* TEXT_GROUP_NAME[] = {"abc", "123", "ABC", "#+="};
const int TEXT_GROUP_COUNT = 4;

int textGroupOf(int sel) {
  int g = 0;
  for (int i = 0; i < TEXT_GROUP_COUNT; i++) if (sel >= TEXT_GROUP_START[i]) g = i;
  return g;
}

/// คืน true ถ้ากดเสร็จ (text = ผลลัพธ์), false = ยกเลิก
bool runTextInput(const char* title, String& text, int maxLen) {
  int sel = 0;
  bool okDown = false, backDown = false, okLong = false, backLong = false;
  unsigned long okAt = 0, backAt = 0, holdAt = 0, lastRepeat = 0;
  int holdDir = 0;
  bool comboDown = false;
  bool comboLock = false; // หลังกดคู่: ไม่เลื่อนจนกว่าจะปล่อยครบทั้งสองปุ่ม (ปล่อยไม่พร้อมกันจะได้ไม่เลื่อนเกิน)
  bool dirty = true;
  waitButtonsReleased();

  while (true) {
    unsigned long now = millis();
    // ---- < + > พร้อมกัน = กระโดดไปต้นกลุ่มถัดไป
    bool nextP = btnNext.isPressed(), prevP = btnPrev.isPressed();
    bool combo = nextP && prevP;
    if (combo && !comboDown) {
      sel = TEXT_GROUP_START[(textGroupOf(sel) + 1) % TEXT_GROUP_COUNT];
      holdDir = 0;
      dirty = true;
    }
    comboDown = combo;
    if (combo) comboLock = true;
    if (comboLock && !nextP && !prevP) comboLock = false;
    // ---- < > เลื่อน (ค้าง 0.35 วิ เริ่มรัว, ค้างเกิน 1.5 วิ เร็วขึ้น) - ไม่นับตอนกดคู่
    int dir = comboLock ? 0 : (nextP ? 1 : 0) - (prevP ? 1 : 0);
    if (comboLock) {
      // กดคู่อยู่: ไม่เลื่อน รอปล่อยทั้งคู่
    } else if (dir != holdDir) {
      holdDir = dir;
      holdAt = lastRepeat = now;
      if (dir != 0) { sel = (sel + dir + TEXT_CHAR_COUNT) % TEXT_CHAR_COUNT; dirty = true; }
    } else if (dir != 0 && now - holdAt >= 350 && now - lastRepeat >= (now - holdAt >= 1500 ? 40UL : 110UL)) {
      sel = (sel + dir + TEXT_CHAR_COUNT) % TEXT_CHAR_COUNT;
      lastRepeat = now;
      dirty = true;
    }
    // ---- OK: สั้น = ใส่ตัวอักษร, ค้าง = เสร็จ
    bool ok = btnOk.isPressed();
    if (ok && !okDown) { okAt = now; okLong = false; }
    if (ok && !okLong && now - okAt >= 1000) {
      okLong = true;
      okDown = ok;
      while (btnOk.isPressed()) delay(20);
      btnOk.lastPressed = false;
      return true;
    }
    if (!ok && okDown && !okLong && (int)text.length() < maxLen) {
      text += TEXT_CHARS[sel];
      dirty = true;
    }
    okDown = ok;
    // ---- BACK: สั้น = ลบ, ค้าง = ยกเลิก
    bool back = btnBack.isPressed();
    if (back && !backDown) { backAt = now; backLong = false; }
    if (back && !backLong && now - backAt >= 1000) {
      backLong = true;
      while (btnBack.isPressed()) delay(20);
      btnBack.lastPressed = false;
      return false;
    }
    if (!back && backDown && !backLong) {
      if (text.length() == 0) return false;
      text.remove(text.length() - 1);
      dirty = true;
    }
    backDown = back;

    if (dirty && displayReady) {
      display.clearDisplay();
      display.setTextSize(1);
      display.setTextColor(SSD1306_WHITE);
      display.setCursor(0, 0);
      String t = title;
      if (t.length() > 21) t = t.substring(0, 20) + "~";
      display.print(t);
      display.drawFastHLine(0, 10, 128, SSD1306_WHITE);
      // ข้อความที่พิมพ์ (โชว์ท้ายสุด 20 ตัว + เคอร์เซอร์)
      String shown = text.length() > 20 ? text.substring(text.length() - 20) : text;
      display.setCursor(0, 15);
      display.print(shown);
      display.print("_");
      // แถบตัวอักษร 11 ช่อง ตัวที่เลือกอยู่กลาง (กรอบขาว)
      for (int k = -5; k <= 5; k++) {
        int idx = (sel + k + TEXT_CHAR_COUNT) % TEXT_CHAR_COUNT;
        int x = 59 + k * 11;
        char c = TEXT_CHARS[idx];
        if (k == 0) {
          display.fillRect(x - 2, 30, 11, 13, SSD1306_WHITE);
          display.setTextColor(SSD1306_BLACK);
        }
        display.setCursor(x, 33);
        if (c == ' ') display.print(k == 0 ? "_" : "."); // ช่องว่างแสดงเป็นขีด
        else display.print(c);
        display.setTextColor(SSD1306_WHITE);
      }
      // กลุ่มปัจจุบัน (กด < + > พร้อมกันเพื่อเปลี่ยน)
      int g = textGroupOf(sel);
      for (int i = 0; i < TEXT_GROUP_COUNT; i++) {
        int gx = 2 + i * 22;
        if (i == g) {
          display.fillRect(gx - 1, 46, 20, 9, SSD1306_WHITE);
          display.setTextColor(SSD1306_BLACK);
        }
        display.setCursor(gx, 47);
        display.print(TEXT_GROUP_NAME[i]);
        display.setTextColor(SSD1306_WHITE);
      }
      display.setCursor(92, 47);
      display.print("<+>");
      display.setCursor(0, 56);
      display.print("OK add   BACK del");
      display.display();
      dirty = false;
    }
    delay(15);
  }
}

// ---------------------------------------------------------------- เมนู WiFi
/// สแกน -> เลือกวง -> ใส่รหัส -> ลองต่อจริง -> สำเร็จค่อยบันทึก
void runWifiScanAdd() {
  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  showDisplayMessage("WiFi", "scanning...");
  int found = WiFi.scanNetworks();
  const int MAXN = 15;
  String ssids[MAXN];
  int rssis[MAXN];
  bool locked[MAXN];
  int n = 0;
  for (int i = 0; i < found; i++) {
    String s = WiFi.SSID(i);
    if (s.length() == 0) continue; // ซ่อนชื่อ
    int dup = -1;
    for (int k = 0; k < n; k++) if (ssids[k] == s) dup = k;
    if (dup >= 0) { if (WiFi.RSSI(i) > rssis[dup]) rssis[dup] = WiFi.RSSI(i); continue; }
    if (n >= MAXN) continue;
    ssids[n] = s;
    rssis[n] = WiFi.RSSI(i);
    locked[n] = WiFi.encryptionType(i) != WIFI_AUTH_OPEN;
    n++;
  }
  WiFi.scanDelete();
  if (n == 0) {
    WiFi.mode(WIFI_OFF);
    showDisplayMessage("No WiFi found", "");
    delay(1500);
    return;
  }
  // เรียงสัญญาณแรงก่อน
  for (int a = 0; a < n; a++)
    for (int b = a + 1; b < n; b++)
      if (rssis[b] > rssis[a]) { std::swap(ssids[a], ssids[b]); std::swap(rssis[a], rssis[b]); std::swap(locked[a], locked[b]); }

  char labels[MAXN][24];
  const char* items[MAXN];
  for (int i = 0; i < n; i++) {
    String s = ssids[i].length() > 14 ? ssids[i].substring(0, 13) + "~" : ssids[i];
    snprintf(labels[i], sizeof(labels[i]), "%s%s %d", locked[i] ? "" : "(open)", s.c_str(), rssis[i]);
    items[i] = labels[i];
  }
  int cursor = 0, scrollTop = 0;
  bool dirty = true;
  waitButtonsReleased();
  while (true) {
    if (dirty) { drawList("Pick WiFi", items, n, cursor, scrollTop, nullptr); dirty = false; }
    if (btnNext.consumeJustPressed()) { cursor = (cursor + 1) % n; dirty = true; }
    if (btnPrev.consumeJustPressed()) { cursor = (cursor - 1 + n) % n; dirty = true; }
    if (btnBack.consumeJustPressed()) { WiFi.mode(WIFI_OFF); return; }
    if (btnOk.consumeJustPressed()) break;
    delay(30);
  }

  String pass = "";
  if (locked[cursor]) {
    String title = "Pass: " + ssids[cursor];
    if (!runTextInput(title.c_str(), pass, 63)) { WiFi.mode(WIFI_OFF); return; }
  }
  int r = wifiTryConnect(ssids[cursor], pass, 20000);
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);
  if (r == 1) {
    wifiRemember(ssids[cursor], pass);
    showDisplayMessage("Saved!", ssids[cursor].c_str());
  } else {
    showDisplayMessage(r < 0 ? "Cancelled" : "Connect failed", r < 0 ? "" : "wrong password?");
  }
  delay(1800);
}

void runWifiSetup() {
  int cursor = 0, scrollTop = 0;
  bool dirty = true;
  waitButtonsReleased();
  while (true) {
    WifiEntry saved[WIFI_SAVED_MAX];
    int n = wifiLoadSaved(saved);
    char labels[WIFI_SAVED_MAX][24];
    const char* items[WIFI_SAVED_MAX + 1];
    items[0] = "+ Scan & add";
    for (int i = 0; i < n; i++) {
      String s = saved[i].ssid.length() > 18 ? saved[i].ssid.substring(0, 17) + "~" : saved[i].ssid;
      snprintf(labels[i], sizeof(labels[i]), "%s", s.c_str());
      items[i + 1] = labels[i];
    }
    int count = n + 1;
    if (cursor >= count) cursor = count - 1;
    if (dirty) { drawList("WiFi (OK=forget)", items, count, cursor, scrollTop, nullptr); dirty = false; }

    if (btnNext.consumeJustPressed()) { cursor = (cursor + 1) % count; dirty = true; }
    if (btnPrev.consumeJustPressed()) { cursor = (cursor - 1 + count) % count; dirty = true; }
    if (btnBack.consumeJustPressed()) return;
    if (btnOk.consumeJustPressed()) {
      if (cursor == 0) {
        runWifiScanAdd();
      } else {
        String q = "Forget " + saved[cursor - 1].ssid + "?";
        if (q.length() > 21) q = q.substring(0, 20) + "?";
        if (confirmScreen(q.c_str(), "saved password", "will be erased")) wifiForget(cursor - 1);
      }
      waitButtonsReleased();
      dirty = true;
    }
    delay(30);
  }
}
