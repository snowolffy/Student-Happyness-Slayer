// จอ: ความสว่าง 3 ระดับ + ปิดจอเองเมื่อไม่ได้แตะ + หน้า Home และหน้าตั้งค่าจอ
// include จาก BtMusicPlayer.ino หลังฟังก์ชันวาดพื้นฐาน (drawHeader/drawListRow) - ลำดับในไฟล์ .h สำคัญ
// เพราะ Arduino สร้าง prototype ให้เฉพาะใน .ino

#pragma once

// อยู่ใน .ino (นิยามทีหลัง)
void startMusicMode();
void startLampMode();
void goHome();

const char* BRIGHT_NAMES[] = {"Bright", "Dim", "Night"};
const uint16_t OFF_SECS[] = {15, 30, 60, 300, 0};
const char* OFF_NAMES[] = {"15s", "30s", "1 min", "5 min", "Never"};
const int OFF_COUNT = sizeof(OFF_SECS) / sizeof(OFF_SECS[0]);

uint8_t brightLevel = 0; // 0 Bright, 1 Dim, 2 Night
uint8_t offIdx = 1;      // 30s
bool screenOn = true;
unsigned long lastActivity = 0;

/// ลด contrast อย่างเดียว SSD1306 ยังสว่างอยู่มาก - ลด precharge กับ VCOMH ด้วยจะมืดลงอีกเยอะ
/// ค่า Bright = ค่าเริ่มต้นของ Adafruit_SSD1306 (SWITCHCAPVCC), Dim/Night ตั้งเอง ยังไม่ได้ลองกับจอจริง
void applyBrightness() {
  if (!displayReady) return;
  static const uint8_t CONTRAST[3] = {0xCF, 0x20, 0x00};
  static const uint8_t PRECHARGE[3] = {0xF1, 0x22, 0x11};
  static const uint8_t VCOMH[3] = {0x40, 0x20, 0x00};
  display.ssd1306_command(SSD1306_SETCONTRAST);
  display.ssd1306_command(CONTRAST[brightLevel]);
  display.ssd1306_command(SSD1306_SETPRECHARGE);
  display.ssd1306_command(PRECHARGE[brightLevel]);
  display.ssd1306_command(SSD1306_SETVCOMDETECT);
  display.ssd1306_command(VCOMH[brightLevel]);
}

void setScreenOn(bool on) {
  screenOn = on;
  if (on) lastActivity = millis();
  if (displayReady) display.ssd1306_command(on ? SSD1306_DISPLAYON : SSD1306_DISPLAYOFF);
}

void loadDisplaySettings() {
  brightLevel = prefs.getUChar("bright", 0);
  if (brightLevel > 2) brightLevel = 0;
  offIdx = prefs.getUChar("offidx", 1);
  if (offIdx >= OFF_COUNT) offIdx = 1;
}

void saveDisplaySettings() {
  prefs.putUChar("bright", brightLevel);
  prefs.putUChar("offidx", offIdx);
}

void swallowAllButtons() {
  btnPrev.swallow();
  btnNext.swallow();
  btnBack.swallow();
  btnOk.swallow();
}

/// เรียกทุกรอบ loop หลัง update ปุ่ม
/// - จอดับอยู่แล้วกดปุ่ม = แค่ปลุกจอ ปุ่มนั้นไม่ทำคำสั่งอะไร (กลางคืนจะได้ไม่กดพลาด) -> คืน true
/// - ไม่ได้แตะเกินเวลาที่ตั้ง = ดับจอ (busy = กำลังทำอะไรที่ต้องดูจอ เช่นกรอเพลง จะไม่ดับ)
bool handleScreenPower(bool busy) {
  bool anyPress = btnPrev.evPress || btnNext.evPress || btnBack.evPress || btnOk.evPress;
  bool anyDown = btnPrev.down || btnNext.down || btnBack.down || btnOk.down;
  if (!screenOn && anyPress) {
    setScreenOn(true);
    swallowAllButtons();
    return true;
  }
  if (anyDown) lastActivity = millis();
  uint16_t secs = OFF_SECS[offIdx];
  if (screenOn && secs > 0 && !busy && millis() - lastActivity > (unsigned long)secs * 1000UL) {
    setScreenOn(false);
  }
  return false;
}

// ================================================================
// รายการเลื่อนได้ (ใช้ร่วม Home / ตั้งค่าจอ / เมนูเพลง)
// ================================================================
void drawScrollList(const char* title, const char* const* items, int count, int cursor, int& scrollTop) {
  drawHeader(title);
  if (cursor < scrollTop) scrollTop = cursor;
  if (cursor >= scrollTop + VISIBLE_ROWS) scrollTop = cursor - VISIBLE_ROWS + 1;
  for (int row = 0; row < VISIBLE_ROWS; row++) {
    int i = scrollTop + row;
    if (i >= count) break;
    drawListRow(row, i == cursor);
    printClipped(items[i], 20);
  }
  display.setTextColor(SSD1306_WHITE);
  // ลูกศรบอกว่ายังมีรายการซ่อนอยู่
  if (scrollTop > 0) display.fillTriangle(122, 3, 126, 3, 124, 0, SSD1306_WHITE);
  if (scrollTop + VISIBLE_ROWS < count) display.fillTriangle(122, 5, 126, 5, 124, 8, SSD1306_WHITE);
}

void moveCursor(int& cursor, int count) {
  if (btnNext.evPress) cursor = (cursor + 1) % count;
  if (btnPrev.evPress) cursor = (cursor - 1 + count) % count;
}

// ================================================================
// Home: เปิดเครื่องมาหน้านี้ ยังไม่เปิด Bluetooth / ESP-NOW จนกว่าจะเลือก
// ================================================================
const char* const HOME_ITEMS[] = {"Music (Bluetooth)", "Lamp", "Display"};
const int HOME_COUNT = 3;
int homeCursor = 0;
int homeScrollTop = 0;

void drawHome() {
  drawScrollList("Home", HOME_ITEMS, HOME_COUNT, homeCursor, homeScrollTop);
  display.setCursor(0, 56);
  display.print("OK: select");
}

// ================================================================
// ตั้งค่าจอ - เปิดได้จาก Home และจากเมนูเพลง (กลับไปหน้าที่มา)
// ================================================================
int dispCursor = 0;
int dispScrollTop = 0;
bool dispReturnToPlayer = false;

void drawDisplaySettings() {
  char l0[24], l1[24];
  snprintf(l0, sizeof(l0), "Brightness: %s", BRIGHT_NAMES[brightLevel]);
  snprintf(l1, sizeof(l1), "Screen off: %s", OFF_NAMES[offIdx]);
  const char* items[] = {l0, l1, "Back"};
  drawScrollList("Display", items, 3, dispCursor, dispScrollTop);
  display.setCursor(0, 56);
  display.print("OK: change");
}

/// คืน true เมื่อผู้ใช้ออกจากหน้านี้
bool handleDisplaySettings() {
  moveCursor(dispCursor, 3);
  if (btnBack.evShort) return true;
  if (btnOk.evPress) {
    if (dispCursor == 0) {
      brightLevel = (brightLevel + 1) % 3;
      applyBrightness(); // เห็นผลทันที
      saveDisplaySettings();
    } else if (dispCursor == 1) {
      offIdx = (offIdx + 1) % OFF_COUNT;
      saveDisplaySettings();
    } else {
      return true;
    }
  }
  return false;
}
