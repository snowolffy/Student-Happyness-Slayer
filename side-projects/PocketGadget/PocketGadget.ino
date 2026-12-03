/*
  PocketGadget - gadget บนบอร์ด Friend Robot HiFi 1.1 (ESP32-D0WDQ6, จอ OLED SSD1306 128x64, ปุ่ม 13/14/25/36)

  รวมของเล่นจาก RemoteLockKnob (ตัดส่วนรีโมทล็อกห้อง/WiFi/TLS ออก) + รีโมทไฟ RfidLamp ผ่าน ESP-NOW
  + ระบบพักจอ จาก BtMusicPlayer (ตัด Bluetooth/MP3 ออก - บอร์ดนี้จอทับเสาอากาศ สัญญาณ BT ไปไม่ถึง)
  - 2026-12-02

  เปิดเครื่อง -> Home:
    Games      = รายการเกม/ของเล่นเดิมทั้งหมด (Dino, Pong, Flappy, ... + Settings/Stats) - ตัด Tamagotchi ออกแล้ว
    Reader     = อ่านนิยายตัวเองจาก GitHub repo ส่วนตัว (Sync ผ่าน WiFi แล้วอ่านออฟไลน์ - ดู reader.h)
    WiFi       = สแกน/เลือกวง/พิมพ์รหัสด้วยปุ่ม บันทึกบนบอร์ด 5 วง (ดู wifi_setup.h)
    Lamp       = รีโมทไฟ RfidLamp: OK สลับ, < ปิด, > เปิด, BACK กลับ (ดู lamp_remote.h)
    Display    = ความสว่าง 1-100% (แถบเลื่อน) + เวลาดับจอเอง
    Screen off = ดับจอทันที (กดปุ่มไหนก็ได้เพื่อปลุก)

  พักจอ (ทำงานทุกหน้า ทุกเกม เพราะฝังไว้ใน Button::isPressed ที่ทุกเกมเรียกอยู่แล้ว):
    ไม่ได้แตะปุ่มเกินเวลาที่ตั้ง = ดับจอ / จอดับอยู่กดปุ่มแรก = แค่ปลุกจอ ปุ่มนั้นไม่ทำคำสั่ง

  Library: Adafruit SSD1306 + Adafruit GFX (Library Manager) - ไม่ต้องลงอะไรเพิ่ม
  Board: ESP32 Dev Module (esp32 core 3.3.x), Partition Scheme: **Custom** (partitions.csv ในโฟลเดอร์นี้:
  โปรแกรม 1.875MB + ที่เก็บนิยาย LittleFS ~2MB ≈ 2000 หน้า)
  secrets.h (ไม่บังคับ): LAMP_SECRET (โหมด Lamp) + WiFi/GitHub token (Reader) - ดู secrets.h.example

  คะแนน/สถานะเกมใช้ NVS ชื่อเดิมของ RemoteLockKnob (dino, pong, flappy, settings, ...) - flash ตัวนี้ทับ
  RemoteLockKnob แล้วคะแนนเดิมยังอยู่
*/

#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <Preferences.h>
#include <esp_mac.h>          // esp_read_mac - หน้า Stats: Lamp

#define SCREEN_WIDTH 128
#define SCREEN_HEIGHT 64
#define OLED_I2C_ADDRESS 0x3C

const bool ENABLE_DISPLAY = true;

Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, -1);
bool displayReady = false;

const int BTN_PREV_PIN = 13; // `<`
const int BTN_NEXT_PIN = 14; // `>`
const int BTN_BACK_PIN = 25; // back
const int SW_OK_PIN = 36;    // OK - GPIO 34-39 ไม่มี pull-up ในตัว ใช้ pull-up ที่บอร์ดต่อไว้
const int BUZZER_PIN = 4;    // active buzzer - ห้ามใช้ tone() ขับด้วย digitalWrite เท่านั้น (ดู RemoteLockKnob)

bool soundEnabled = true;          // Games > Settings > Sound (NVS "settings")
bool slotAnimationEnabled = true;  // Games > Settings > Slot Animation
unsigned long totalButtonPresses = 0;

Preferences gadgetPrefs; // namespace "gadget": bright, offidx, lampch

// ================================================================
// พักจอ - ต้องอยู่ก่อน Button เพราะ Button::isPressed เรียกใช้
// ================================================================
const uint16_t OFF_SECS[] = {15, 30, 60, 300, 0};
const char* OFF_NAMES[] = {"15s", "30s", "1 min", "5 min", "Never"};
const int OFF_COUNT = sizeof(OFF_SECS) / sizeof(OFF_SECS[0]);

uint8_t brightPct = 80;  // ความสว่าง 1-100% (NVS "brightpct")
uint8_t offIdx = 1;      // 30s
bool screenOn = true;
unsigned long lastActivity = 0;

/// brightPct -> ค่าในจอ: contrast ไล่ 0-255 ตลอดช่วง, ต่ำกว่า 40% ลด precharge/VCOMH ลงด้วย (ลด contrast
/// อย่างเดียว SSD1306 ยังสว่างมาก) - 1% = ทุกค่าต่ำสุด = เพดานล่างของจอ (เท่าระดับ Night เดิม มืดกว่านี้สั่งไม่ได้
/// ผู้ใช้ยืนยัน 2026-12-03 ว่ากลางคืนยังพอส่องทางได้ - ทางเลือก: ฟิล์มกรองแสง/ลดพื้นที่สีขาวบนจอ)
void applyBrightness() {
  if (!displayReady) return;
  uint8_t p = brightPct < 1 ? 1 : (brightPct > 100 ? 100 : brightPct);
  uint8_t contrast = (uint8_t)((p - 1) * 255 / 99);
  uint8_t precharge = 0xF1, vcomh = 0x40;
  if (p < 40) {
    uint8_t phase2 = 1 + (p - 1) * 14 / 39; // 1..15
    precharge = (phase2 << 4) | 0x1;
    vcomh = p >= 20 ? 0x20 : 0x00;
  }
  display.ssd1306_command(SSD1306_SETCONTRAST);
  display.ssd1306_command(contrast);
  display.ssd1306_command(SSD1306_SETPRECHARGE);
  display.ssd1306_command(precharge);
  display.ssd1306_command(SSD1306_SETVCOMDETECT);
  display.ssd1306_command(vcomh);
}

void ignoreHeldButtons(); // นิยามหลัง Button

void setScreenOn(bool on) {
  screenOn = on;
  lastActivity = millis();
  if (displayReady) display.ssd1306_command(on ? SSD1306_DISPLAYON : SSD1306_DISPLAYOFF);
  // บั๊กที่เจอจริง 2026-12-03: Home > Screen off แล้วจอติดกลับทันที เพราะนิ้วยังกด OK อยู่ตอนจอดับ
  // -> Button::isPressed เห็นว่า "กดตอนจอดับ" = ปลุก  แก้: ปุ่มที่กดค้างอยู่ตอนดับ ไม่นับจนกว่าจะปล่อย
  if (!on) ignoreHeldButtons();
}

/// ดับจอเมื่อไม่ได้แตะเกินเวลาที่ตั้ง - เรียกจาก Button::isPressed (ทุกเกม/เมนูเรียกถี่อยู่แล้ว)
void screenPowerTick() {
  uint16_t secs = OFF_SECS[offIdx];
  if (screenOn && secs > 0 && millis() - lastActivity > (unsigned long)secs * 1000UL) setScreenOn(false);
}

// ================================================================
// ปุ่ม - API เดียวกับ RemoteLockKnob (เกมทุกตัวเรียก isPressed/consumeJustPressed/lastPressed ตรงๆ)
// เพิ่ม: กดตอนจอดับ = ปลุกจอแล้ว "กลืน" การกดนั้นจนกว่าจะปล่อย (isPressed คืน false ตลอดช่วงนั้น)
// ================================================================
struct Button {
  int pin;
  bool activeLow;
  bool lastPressed = false;
  bool ignoreUntilRelease = false;

  bool rawPressed() {
    int raw = digitalRead(pin);
    return activeLow ? (raw == LOW) : (raw == HIGH);
  }

  bool isPressed() {
    bool pressed = rawPressed();
    if (ignoreUntilRelease) {
      if (!pressed) ignoreUntilRelease = false;
      return false;
    }
    if (pressed) {
      if (!screenOn) {
        setScreenOn(true);
        ignoreUntilRelease = true;
        return false;
      }
      lastActivity = millis();
    }
    screenPowerTick();
    return pressed;
  }

  /// true เฉพาะ "เพิ่งกด" (rising edge) ไม่ใช่ตอนกดค้าง
  bool consumeJustPressed() {
    bool pressed = isPressed();
    bool justPressed = pressed && !lastPressed;
    lastPressed = pressed;
    if (justPressed) totalButtonPresses++;
    return justPressed;
  }
};

Button btnPrev = {BTN_PREV_PIN, true};
Button btnNext = {BTN_NEXT_PIN, true};
Button btnBack = {BTN_BACK_PIN, true};
Button btnOk = {SW_OK_PIN, true};

void ignoreHeldButtons() {
  Button* all[] = {&btnPrev, &btnNext, &btnBack, &btnOk};
  for (Button* b : all) {
    if (b->rawPressed()) b->ignoreUntilRelease = true;
  }
}

/// รอให้ปล่อยปุ่มที่ใช้เข้ามาหน้านี้ก่อน กันกดเดียวทะลุไปทำคำสั่งในหน้าถัดไป (แพทเทิร์นเดียวกับเมนูเดิม)
void waitButtonsReleased() {
  while (btnPrev.isPressed() || btnNext.isPressed() || btnBack.isPressed() || btnOk.isPressed()) delay(20);
  btnPrev.lastPressed = btnNext.lastPressed = btnBack.lastPressed = btnOk.lastPressed = false;
}

// ================================================================
// เสียง / จอ - ฟังก์ชันที่ไฟล์เกมทุกไฟล์เรียกใช้
// ================================================================
void playBeep(unsigned int durationMs) {
  if (!soundEnabled) return;
  digitalWrite(BUZZER_PIN, HIGH);
  delay(durationMs);
  digitalWrite(BUZZER_PIN, LOW);
}

void playBeepPattern(int count, unsigned int onMs, unsigned int offMs) {
  if (!soundEnabled) return;
  for (int i = 0; i < count; i++) {
    digitalWrite(BUZZER_PIN, HIGH);
    delay(onMs);
    digitalWrite(BUZZER_PIN, LOW);
    if (i < count - 1) delay(offMs);
  }
}

void showDisplayMessage(const char* line1, const char* line2) {
  if (!displayReady) return;
  display.clearDisplay();
  display.setTextSize(1);
  display.setCursor(0, 24);
  display.println(line1);
  display.setCursor(0, 36);
  display.println(line2);
  display.display();
}

/// re-init จอหลังออกจากของเล่นที่ redraw ถี่ๆ (กันจอเพี้ยนค้าง - ของเดิมจาก RemoteLockKnob)
/// display.begin() รีเซ็ตความสว่าง/เปิดจอกลับ -> ต้องตั้งความสว่างและสถานะดับจอคืนทุกครั้ง
void recoverDisplayIfNeeded() {
  if (!ENABLE_DISPLAY) return;
  displayReady = display.begin(SSD1306_SWITCHCAPVCC, OLED_I2C_ADDRESS);
  if (displayReady) {
    display.setTextColor(SSD1306_WHITE);
    applyBrightness();
    if (!screenOn) display.ssd1306_command(SSD1306_DISPLAYOFF);
  }
}

// รายการเลื่อนได้แบบแถบไฮไลต์ (Home / Display) - เกมเดิมใช้ showDisplayMessage แบบ 2 บรรทัดของตัวเอง
const int VISIBLE_ROWS = 5;

void drawList(const char* title, const char* const* items, int count, int cursor, int& scrollTop,
              const char* footer) {
  if (!displayReady) return;
  if (cursor < scrollTop) scrollTop = cursor;
  if (cursor >= scrollTop + VISIBLE_ROWS) scrollTop = cursor - VISIBLE_ROWS + 1;
  display.clearDisplay();
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);
  display.setCursor(0, 0);
  display.print(title);
  if (count > VISIBLE_ROWS) { // เช่น "3/16" ชิดขวา เว้นที่ให้ลูกศรเลื่อน
    char pos[8];
    snprintf(pos, sizeof(pos), "%d/%d", cursor + 1, count);
    display.setCursor(119 - strlen(pos) * 6, 0);
    display.print(pos);
  }
  display.drawFastHLine(0, 10, 128, SSD1306_WHITE);
  if (scrollTop > 0) display.fillTriangle(122, 3, 126, 3, 124, 0, SSD1306_WHITE);
  if (scrollTop + VISIBLE_ROWS < count) display.fillTriangle(122, 5, 126, 5, 124, 8, SSD1306_WHITE);
  for (int row = 0; row < VISIBLE_ROWS && scrollTop + row < count; row++) {
    int i = scrollTop + row;
    int y = 13 + row * 10;
    if (i == cursor) {
      display.fillRect(0, y - 1, 128, 10, SSD1306_WHITE);
      display.setTextColor(SSD1306_BLACK);
    }
    display.setCursor(2, y);
    display.print(items[i]);
    display.setTextColor(SSD1306_WHITE);
  }
  if (footer) {
    // footer ทับแถวล่างสุดได้ถ้ารายการเต็ม 5 แถว - ใช้เฉพาะหน้าที่รายการไม่ถึง
    display.setCursor(0, 56);
    display.print(footer);
  }
  display.display();
}

/// หน้ายืนยันแบบเดียวทั้งโปรเจกต์ (ล้างคะแนน/ภาพวาด ฯลฯ) - OK = true, BACK = false
bool confirmScreen(const char* title, const char* line1, const char* line2) {
  if (displayReady) {
    display.clearDisplay();
    display.setTextSize(1);
    display.setTextColor(SSD1306_WHITE);
    display.setCursor(0, 0);
    display.print(title);
    display.drawFastHLine(0, 10, 128, SSD1306_WHITE);
    display.setCursor(12, 24);
    display.print(line1);
    display.setCursor(12, 34);
    display.print(line2);
    display.setCursor(0, 56);
    display.print("OK: yes    BACK: no");
    display.display();
  }
  waitButtonsReleased();
  while (true) {
    if (btnBack.consumeJustPressed()) return false;
    if (btnOk.consumeJustPressed()) return true;
    delay(20);
  }
}

// ================================================================
// ของเล่นจาก RemoteLockKnob + รีโมทไฟ
// ================================================================
#include "others_games_arcade.h"  // Mini Dino, Pong, DVD Bounce, Flappy Block
#include "others_games_board.h"   // Tic-Tac-Toe, Game of Life, Lights Out, Wire Connect
#include "others_games_casual.h"  // Magic 8-Ball, Dice Roller, Rock Paper Scissors, Slot Machine
#include "others_menu.h"          // เมนู Games (เดิมชื่อ Others) + Settings + Device Stats + Draw/GIF
#include "lamp_remote.h"          // รีโมทไฟ RfidLamp ผ่าน ESP-NOW
#include "wifi_setup.h"           // ตั้ง WiFi บนบอร์ด (Reader ใช้ต่อเน็ต)
#include "reader.h"               // อ่านนิยายจาก GitHub

// ================================================================
// Display settings
// ================================================================
/// แถบเลื่อนความสว่าง: < > ทีละ 5% (ค้าง = รัว), เห็นผลทันที, OK/BACK = เสร็จ (บันทึก)
void runBrightnessSlider() {
  bool dirty = true;
  int holdDir = 0;
  unsigned long holdAt = 0, lastRepeat = 0;
  waitButtonsReleased();
  while (true) {
    int dir = (btnNext.isPressed() ? 1 : 0) - (btnPrev.isPressed() ? 1 : 0);
    bool step = false;
    if (dir != holdDir) {
      holdDir = dir;
      holdAt = lastRepeat = millis();
      step = dir != 0;
    } else if (dir != 0 && millis() - holdAt >= 400 && millis() - lastRepeat >= 120) {
      lastRepeat = millis();
      step = true;
    }
    if (step) {
      int v = brightPct;
      if (dir > 0) v = (v == 1) ? 5 : v + 5;
      else v = v - 5;
      if (v < 1) v = 1;
      if (v > 100) v = 100;
      if (v != brightPct) {
        brightPct = v;
        applyBrightness(); // เห็นผลทันที
        dirty = true;
      }
    }
    if (dirty && displayReady) {
      display.clearDisplay();
      display.setTextSize(1);
      display.setTextColor(SSD1306_WHITE);
      display.setCursor(0, 0);
      display.print("Brightness");
      display.drawFastHLine(0, 10, 128, SSD1306_WHITE);
      display.setTextSize(2);
      display.setCursor(brightPct == 100 ? 40 : 46, 18);
      display.printf("%d%%", brightPct);
      display.setTextSize(1);
      display.drawRect(0, 38, 128, 8, SSD1306_WHITE);
      display.fillRect(2, 40, (brightPct * 124) / 100, 4, SSD1306_WHITE);
      display.setCursor(0, 56);
      display.print("< >  OK/BACK: done");
      display.display();
      dirty = false;
    }
    if (btnOk.consumeJustPressed() || btnBack.consumeJustPressed()) {
      gadgetPrefs.putUChar("brightpct", brightPct);
      return;
    }
    delay(20);
  }
}

void runDisplaySettings() {
  int cursor = 0, scrollTop = 0;
  bool dirty = true; // วาดใหม่เฉพาะตอนมีอะไรเปลี่ยน (ส่งภาพทั้งจอทาง I2C ใช้เวลา ~25ms ต่อครั้ง)
  waitButtonsReleased();
  while (true) {
    if (dirty) {
      char l0[24], l1[24];
      snprintf(l0, sizeof(l0), "Brightness: %d%%", brightPct);
      snprintf(l1, sizeof(l1), "Screen off: %s", OFF_NAMES[offIdx]);
      const char* items[] = {l0, l1, "Back"};
      drawList("Display", items, 3, cursor, scrollTop, "OK: change");
      dirty = false;
    }

    if (btnNext.consumeJustPressed()) { cursor = (cursor + 1) % 3; dirty = true; }
    if (btnPrev.consumeJustPressed()) { cursor = (cursor + 2) % 3; dirty = true; }
    if (btnBack.consumeJustPressed()) return;
    if (btnOk.consumeJustPressed()) {
      dirty = true;
      if (cursor == 0) {
        runBrightnessSlider();
        waitButtonsReleased();
      } else if (cursor == 1) {
        offIdx = (offIdx + 1) % OFF_COUNT;
        gadgetPrefs.putUChar("offidx", offIdx);
      } else {
        return;
      }
    }
    delay(30);
  }
}

// ================================================================
// Home
// ================================================================
const char* const HOME_ITEMS[] = {"Games", "Reader", "Lamp", "WiFi", "Display", "Screen off"}; // Fisch ตัดออก 2026-12-03
const int HOME_COUNT = sizeof(HOME_ITEMS) / sizeof(HOME_ITEMS[0]);
int homeCursor = 0;
int homeScrollTop = 0;

void setup() {
  Serial.begin(115200);
  randomSeed(micros());
  Serial.println();
  Serial.println("=== PocketGadget ===");

  Preferences settingsPrefs;
  settingsPrefs.begin("settings", true);
  soundEnabled = settingsPrefs.getBool("soundOn", true);
  slotAnimationEnabled = settingsPrefs.getBool("slotAnim", true);
  settingsPrefs.end();

  gadgetPrefs.begin("gadget", false);
  if (gadgetPrefs.isKey("brightpct")) {
    brightPct = gadgetPrefs.getUChar("brightpct", 80);
  } else { // ค่าเก่าแบบ 3 ระดับ -> % (Bright 80, Dim 20, Night 1)
    static const uint8_t OLD[3] = {80, 20, 1};
    uint8_t lvl = gadgetPrefs.getUChar("bright", 0);
    brightPct = OLD[lvl > 2 ? 0 : lvl];
  }
  if (brightPct < 1 || brightPct > 100) brightPct = 80;
  offIdx = gadgetPrefs.getUChar("offidx", 1);
  if (offIdx >= OFF_COUNT) offIdx = 1;

  pinMode(BUZZER_PIN, OUTPUT);
  digitalWrite(BUZZER_PIN, LOW);
  pinMode(BTN_PREV_PIN, INPUT_PULLUP);
  pinMode(BTN_NEXT_PIN, INPUT_PULLUP);
  pinMode(BTN_BACK_PIN, INPUT_PULLUP);
  pinMode(SW_OK_PIN, INPUT);

  if (ENABLE_DISPLAY) {
    Wire.begin();
    Wire.setTimeOut(50); // กัน I2C ค้างทั้งโปรแกรมถ้าจอ/สายมีปัญหา (สายจัมเปอร์ก็ด้วย)
    displayReady = display.begin(SSD1306_SWITCHCAPVCC, OLED_I2C_ADDRESS);
    if (displayReady) {
      display.setTextColor(SSD1306_WHITE);
      applyBrightness();
    } else {
      Serial.println("[warn] เปิดจอ OLED ไม่สำเร็จ (เช็คสาย I2C / address 0x3C)");
    }
  }
  lastActivity = millis();
  Serial.printf("free heap: %u bytes\n", ESP.getFreeHeap());
}

bool homeDirty = true; // วาด Home ใหม่เฉพาะตอนเปลี่ยน / กลับมาจากหน้าอื่น

void loop() {
  if (homeDirty) {
    drawList("PocketGadget", HOME_ITEMS, HOME_COUNT, homeCursor, homeScrollTop, nullptr);
    homeDirty = false;
  }

  if (btnNext.consumeJustPressed()) { homeCursor = (homeCursor + 1) % HOME_COUNT; homeDirty = true; }
  if (btnPrev.consumeJustPressed()) { homeCursor = (homeCursor - 1 + HOME_COUNT) % HOME_COUNT; homeDirty = true; }
  if (btnOk.consumeJustPressed()) {
    homeDirty = true;
    switch (homeCursor) {
      case 0: runOthersMenu(); break;
      case 1: runReader(); break;
      case 2: runLampRemote(); break;
      case 3: runWifiSetup(); break;
      case 4: runDisplaySettings(); break;
      case 5: setScreenOn(false); break;
    }
    if (homeCursor == 0) recoverDisplayIfNeeded(); // ออกจากเกม -> re-init จอแบบเมนูเดิม
    waitButtonsReleased();
  }
  delay(30);
}
