/*
  BtAudioTest - sketch ทดสอบสั้นๆ ก่อนจะเอา Bluetooth audio ไปรวมกับ gadget จริง (RemoteLockKnob)
  บอร์ด: Friend Robot HiFi 1.1 (ESP32-D0WDQ6, จอ OLED SSD1306 128x64, ปุ่ม 13/14/25/36)

  พิสูจน์ 3 อย่าง:
    1. บอร์ดต่อหูฟัง Bluetooth ผ่าน A2DP ได้จริง
    2. เสียงที่สร้างในบอร์ดไปถึงหูฟังโดยไม่กระตุก
    3. หลัง BT stack ทำงานแล้วเหลือ RAM เท่าไหร่ (ใช้ตัดสินว่าจะ stream จากเน็ตไหวไหม)

  ยังไม่ใช้ไฟล์เพลง .h - ใช้คลื่น sine ที่คำนวณสดแทน จะได้ตัดปัญหาเรื่องไฟล์/ตัวถอด MP3 ออกไปก่อน

  ต้องลง library (Library Manager หรือ zip จาก GitHub):
    - "ESP32-A2DP" by Phil Schatzmann   (https://github.com/pschatzmann/ESP32-A2DP)
    - "Adafruit SSD1306" + "Adafruit GFX Library" (มีอยู่แล้วจาก RemoteLockKnob)

  Tools > Partition Scheme: ถ้า compile แล้วขึ้น "Sketch too big" ให้เปลี่ยนเป็น
  "Huge APP (3MB No OTA/1MB SPIFFS)" - BT Classic stack ใหญ่มาก

  วิธีใช้ (เลือกอุปกรณ์ผ่านจอ):
    1. เปิดหูฟังเข้าโหมด pairing (ส่วนใหญ่กดปุ่ม power ค้าง จนไฟกะพริบสลับสี)
    2. บอร์ด scan แล้วแสดงรายชื่ออุปกรณ์ที่เจอบนจอ พร้อมความแรงสัญญาณ (dBm, ใกล้ 0 = ใกล้กว่า)
    3. < / > เลื่อนเลือก, OK = ต่อกับตัวที่เลือก
       (บอร์ดจะต่อจริงตอน scan รอบถัดไปเจอตัวนั้นอีกครั้ง ใช้เวลาไม่กี่วินาที - หูฟังต้องยังอยู่ในโหมด pairing)
    4. ต่อติดแล้ว: OK = เปิด/ปิดเสียง, < / > = เปลี่ยนโน้ต, BACK = สลับ beep เป็นจังหวะ / เสียงยาว
       BACK กดค้าง 1 วิ = รีสตาร์ทบอร์ดกลับไปหน้าเลือกอุปกรณ์ใหม่
    ระหว่างกำลังต่อ: BACK = ยกเลิก กลับไปเลือกใหม่
*/

#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include "BluetoothA2DPSource.h"
#include <math.h>
#include <esp_heap_caps.h>

// ---- ขาเดียวกับ RemoteLockKnob ----
const int BTN_PREV_PIN = 13;
const int BTN_NEXT_PIN = 14;
const int BTN_BACK_PIN = 25;
const int SW_OK_PIN = 36; // input-only ไม่มี pull-up ในตัว (บอร์ดมี pull-up ภายนอกอยู่แล้ว)

#define SCREEN_WIDTH 128
#define SCREEN_HEIGHT 64
#define OLED_I2C_ADDRESS 0x3C
Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, -1);
bool displayReady = false;

struct Button {
  int pin;
  bool lastPressed;
  unsigned long pressedAt;
  bool longFired;

  bool isPressed() { return digitalRead(pin) == LOW; } // active-LOW เหมือน RemoteLockKnob

  /// true ตอน "เพิ่งกด"
  bool consumeJustPressed() {
    bool pressed = isPressed();
    bool just = pressed && !lastPressed;
    if (just) { pressedAt = millis(); longFired = false; }
    lastPressed = pressed;
    return just;
  }

  /// true ครั้งเดียวเมื่อกดค้างครบ ms - ต้องเรียก consumeJustPressed() ในรอบเดียวกันด้วยเพื่อให้ pressedAt ถูก
  bool consumeLongPress(unsigned long ms) {
    if (lastPressed && !longFired && millis() - pressedAt >= ms) {
      longFired = true;
      return true;
    }
    return false;
  }
};
Button btnPrev = {BTN_PREV_PIN, false, 0, false};
Button btnNext = {BTN_NEXT_PIN, false, 0, false};
Button btnBack = {BTN_BACK_PIN, false, 0, false};
Button btnOk = {SW_OK_PIN, false, 0, false};

BluetoothA2DPSource a2dp;

// ---- รายชื่ออุปกรณ์ที่ scan เจอ ----
// onDeviceFound() รันใน task ของ BT stack ส่วน loop() รันอีก task - ใช้ spinlock กันอ่าน/เขียนชนกัน
// และห้ามแตะจอ (I2C) หรือ Serial ใน callback เด็ดขาด ให้ loop() เป็นคนวาด/พิมพ์เอง
struct FoundDevice {
  char name[33];
  uint8_t addr[6];
  int rssi;
};
const int MAX_DEVICES = 16;
FoundDevice devices[MAX_DEVICES];
volatile int deviceCount = 0;
portMUX_TYPE deviceLock = portMUX_INITIALIZER_UNLOCKED;
volatile bool deviceListChanged = false;

// อุปกรณ์ที่ผู้ใช้เลือก - callback จะคืน true (= ต่อ) เมื่อเจอ address นี้อีกครั้ง
volatile bool hasChoice = false;
uint8_t chosenAddr[6];
char chosenName[33] = "";

// ---- เสียง ----
volatile bool toneOn = true;
volatile bool pulseMode = true;  // true = beep เป็นจังหวะ (ฟังออกง่ายว่ากระตุกไหม), false = เสียงยาว
volatile float toneFreq = 440.0f;
volatile uint32_t framesSent = 0;

const float NOTES[] = {262, 294, 330, 349, 392, 440, 494, 523}; // C4..C5
const char* NOTE_NAMES[] = {"C4", "D4", "E4", "F4", "G4", "A4", "B4", "C5"};
const int NOTE_COUNT = sizeof(NOTES) / sizeof(NOTES[0]);
int noteIndex = 5; // A4

const float SAMPLE_RATE = 44100.0f; // A2DP source ต้องการ 44.1kHz stereo 16-bit เสมอ

// ---- หน้าจอ ----
enum Screen { SCREEN_PICK, SCREEN_CONNECTING, SCREEN_PLAYING };
Screen screen = SCREEN_PICK;
int cursor = 0;      // แถวที่ไฮไลต์ในรายชื่อ
int scrollTop = 0;   // แถวบนสุดที่แสดง
const int VISIBLE_ROWS = 5;
unsigned long connectStartedAt = 0;

/// เรียกจาก BT stack ทุกครั้งที่ต้องการเสียงชุดใหม่ - ต้องคืนเร็ว ห้าม delay/print
int32_t getFrames(Frame* frame, int32_t frameCount) {
  static float phase = 0.0f;
  static uint32_t sampleCounter = 0;
  const float step = 2.0f * (float)M_PI * toneFreq / SAMPLE_RATE;
  for (int i = 0; i < frameCount; i++) {
    int16_t v = 0;
    // pulse: ดัง 0.25 วิ เงียบ 0.25 วิ
    bool audible = toneOn && (!pulseMode || ((sampleCounter / 11025) % 2 == 0));
    if (audible) {
      v = (int16_t)(sinf(phase) * 8000.0f); // ~25% ของ full scale กันหูแตก
    }
    phase += step;
    if (phase > 2.0f * (float)M_PI) phase -= 2.0f * (float)M_PI;
    sampleCounter++;
    frame[i].channel1 = v;
    frame[i].channel2 = v;
  }
  framesSent += frameCount;
  return frameCount;
}

/// เรียกทุกครั้งที่ scan เจออุปกรณ์ - เก็บลงรายชื่อ แล้วคืน true เฉพาะตัวที่ผู้ใช้เลือกไว้แล้ว
bool onDeviceFound(const char* name, esp_bd_addr_t address, int rssi) {
  if (name == nullptr || name[0] == '\0') return false; // ตัวที่ไม่บอกชื่อ เลือกบนจอไม่ได้อยู่ดี

  portENTER_CRITICAL(&deviceLock);
  int idx = -1;
  for (int i = 0; i < deviceCount; i++) {
    if (memcmp(devices[i].addr, address, 6) == 0) { idx = i; break; }
  }
  if (idx < 0 && deviceCount < MAX_DEVICES) {
    idx = deviceCount;
    strncpy(devices[idx].name, name, sizeof(devices[idx].name) - 1);
    devices[idx].name[sizeof(devices[idx].name) - 1] = '\0';
    memcpy(devices[idx].addr, address, 6);
    deviceCount = deviceCount + 1;
  }
  if (idx >= 0) devices[idx].rssi = rssi;
  bool match = hasChoice && memcmp(chosenAddr, address, 6) == 0;
  portEXIT_CRITICAL(&deviceLock);

  deviceListChanged = true;
  return match;
}

void printHeap(const char* label) {
  Serial.printf("[%s] free heap: %u bytes, largest block: %u bytes\n", label,
                ESP.getFreeHeap(), heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
}

/// ตัดชื่อให้พอดีความกว้าง (ฟอนต์ size 1 = 6px ต่อตัวอักษร)
void printClipped(const char* s, int maxChars) {
  int len = strlen(s);
  if (len <= maxChars) { display.print(s); return; }
  for (int i = 0; i < maxChars - 1; i++) display.print(s[i]);
  display.print('~');
}

void drawPickScreen() {
  // copy รายชื่อออกมาก่อน จะได้ไม่ถือ lock ระหว่างวาดจอ (I2C ช้า)
  FoundDevice snapshot[MAX_DEVICES];
  int count;
  portENTER_CRITICAL(&deviceLock);
  count = deviceCount;
  memcpy(snapshot, devices, sizeof(FoundDevice) * count);
  portEXIT_CRITICAL(&deviceLock);

  display.setCursor(0, 0);
  display.print("Pick device (");
  display.print(count);
  display.print(")");
  // จุดกะพริบมุมขวาบน = ยัง scan อยู่
  if ((millis() / 500) % 2 == 0) display.fillCircle(124, 3, 2, SSD1306_WHITE);
  display.drawFastHLine(0, 10, 128, SSD1306_WHITE);

  if (count == 0) {
    display.setCursor(0, 20);
    display.println("Scanning...");
    display.println();
    display.println("Put headphones in");
    display.println("pairing mode");
    return;
  }

  for (int row = 0; row < VISIBLE_ROWS; row++) {
    int i = scrollTop + row;
    if (i >= count) break;
    int y = 13 + row * 10;
    bool selected = (i == cursor);
    if (selected) {
      display.fillRect(0, y - 1, 128, 10, SSD1306_WHITE);
      display.setTextColor(SSD1306_BLACK);
    } else {
      display.setTextColor(SSD1306_WHITE);
    }
    display.setCursor(2, y);
    printClipped(snapshot[i].name, 16);
    display.setCursor(104, y);
    display.print(snapshot[i].rssi); // dBm เช่น -60
    display.setTextColor(SSD1306_WHITE);
  }
}

void drawConnectingScreen() {
  display.setCursor(0, 0);
  display.println("Connecting...");
  display.drawFastHLine(0, 10, 128, SSD1306_WHITE);
  display.setCursor(0, 16);
  printClipped(chosenName, 21);
  display.setCursor(0, 32);
  display.print((millis() - connectStartedAt) / 1000);
  display.println("s");
  display.setCursor(0, 56);
  display.print("BACK = cancel");
}

void drawPlayingScreen() {
  display.setCursor(0, 0);
  display.println("Connected");
  display.drawFastHLine(0, 10, 128, SSD1306_WHITE);
  display.setCursor(0, 14);
  printClipped(chosenName, 21);
  display.setCursor(0, 26);
  display.print("Note: ");
  display.print(NOTE_NAMES[noteIndex]);
  display.print(toneOn ? "  ON" : "  OFF");
  display.setCursor(0, 36);
  display.print(pulseMode ? "Mode: pulse" : "Mode: steady");
  display.setCursor(0, 56);
  display.print("heap ");
  display.print(ESP.getFreeHeap() / 1024);
  display.print("KB");
}

void drawScreen() {
  if (!displayReady) return;
  display.clearDisplay();
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);
  switch (screen) {
    case SCREEN_PICK: drawPickScreen(); break;
    case SCREEN_CONNECTING: drawConnectingScreen(); break;
    case SCREEN_PLAYING: drawPlayingScreen(); break;
  }
  display.display();
}

void clearChoice() {
  portENTER_CRITICAL(&deviceLock);
  hasChoice = false;
  portEXIT_CRITICAL(&deviceLock);
}

void handlePickButtons() {
  int count = deviceCount;
  if (count == 0) return;
  if (cursor >= count) cursor = count - 1;

  if (btnNext.consumeJustPressed()) cursor = (cursor + 1) % count;
  if (btnPrev.consumeJustPressed()) cursor = (cursor - 1 + count) % count;
  if (cursor < scrollTop) scrollTop = cursor;
  if (cursor >= scrollTop + VISIBLE_ROWS) scrollTop = cursor - VISIBLE_ROWS + 1;

  if (btnOk.consumeJustPressed()) {
    portENTER_CRITICAL(&deviceLock);
    memcpy(chosenAddr, devices[cursor].addr, 6);
    strncpy(chosenName, devices[cursor].name, sizeof(chosenName) - 1);
    chosenName[sizeof(chosenName) - 1] = '\0';
    hasChoice = true;
    portEXIT_CRITICAL(&deviceLock);
    connectStartedAt = millis();
    screen = SCREEN_CONNECTING;
    Serial.printf("เลือก: %s - รอ scan รอบถัดไปเจอแล้วจะต่อ\n", chosenName);
  }
}

void setup() {
  Serial.begin(115200);
  delay(300);
  Serial.println();
  Serial.println("=== BtAudioTest ===");
  Serial.printf("Chip: %s rev %d, %d cores\n", ESP.getChipModel(), ESP.getChipRevision(), ESP.getChipCores());
  Serial.printf("Flash: %u MB\n", ESP.getFlashChipSize() / (1024 * 1024));
  Serial.printf("PSRAM: %s (%u bytes)\n", psramFound() ? "YES" : "NO", ESP.getPsramSize());
  Serial.printf("Sketch: %u bytes, free for sketch: %u bytes\n", ESP.getSketchSize(), ESP.getFreeSketchSpace());
  printHeap("before BT");

  pinMode(BTN_PREV_PIN, INPUT_PULLUP);
  pinMode(BTN_NEXT_PIN, INPUT_PULLUP);
  pinMode(BTN_BACK_PIN, INPUT_PULLUP);
  pinMode(SW_OK_PIN, INPUT);

  Wire.begin();
  displayReady = display.begin(SSD1306_SWITCHCAPVCC, OLED_I2C_ADDRESS);
  if (!displayReady) Serial.println("OLED ไม่ตอบ - ดูผลทาง Serial อย่างเดียว");
  drawScreen();

  a2dp.set_ssid_callback(onDeviceFound);
  a2dp.set_auto_reconnect(false); // ไม่ไปต่อตัวเก่าที่จำไว้เอง ให้เลือกผ่านจอทุกครั้ง
  a2dp.set_data_callback_in_frames(getFrames);
  a2dp.set_volume(40); // 0-127
  a2dp.start();
  Serial.println("BT started - กำลัง scan (เปิดหูฟังเข้าโหมด pairing)");
  printHeap("after BT start");
}

void loop() {
  static unsigned long lastReport = 0;
  static unsigned long lastDraw = 0;
  static int lastPrintedCount = 0;

  // พิมพ์อุปกรณ์ใหม่ลง Serial ด้วย (เผื่อจอมีปัญหา)
  if (deviceListChanged) {
    deviceListChanged = false;
    int count = deviceCount;
    for (int i = lastPrintedCount; i < count; i++) {
      Serial.printf("found: %s (%d dBm)\n", devices[i].name, devices[i].rssi);
    }
    lastPrintedCount = count;
  }

  bool connected = a2dp.is_connected();

  switch (screen) {
    case SCREEN_PICK:
      handlePickButtons();
      btnBack.consumeJustPressed();
      break;

    case SCREEN_CONNECTING:
      if (connected) {
        screen = SCREEN_PLAYING;
        btnBack.pressedAt = 0; // กันการกด BACK จากหน้าก่อนหน้าถูกนับเป็นการสลับโหมด
        Serial.println("CONNECTED - ควรได้ยินเสียง beep");
        printHeap("connected");
      } else if (btnBack.consumeJustPressed()) {
        clearChoice();
        screen = SCREEN_PICK;
        Serial.println("ยกเลิก - กลับไปเลือกใหม่");
      }
      btnOk.consumeJustPressed();
      btnPrev.consumeJustPressed();
      btnNext.consumeJustPressed();
      break;

    case SCREEN_PLAYING:
      if (!connected) {
        // หลุด (หูฟังปิด/ไกลเกิน) - กลับไปหน้าเลือก
        clearChoice();
        screen = SCREEN_PICK;
        Serial.println("DISCONNECTED");
        printHeap("disconnected");
        break;
      }
      if (btnOk.consumeJustPressed()) toneOn = !toneOn;
      if (btnNext.consumeJustPressed()) { noteIndex = (noteIndex + 1) % NOTE_COUNT; toneFreq = NOTES[noteIndex]; }
      if (btnPrev.consumeJustPressed()) { noteIndex = (noteIndex - 1 + NOTE_COUNT) % NOTE_COUNT; toneFreq = NOTES[noteIndex]; }
      btnBack.consumeJustPressed();
      if (btnBack.consumeLongPress(1000)) {
        // ทางที่ชัวร์ที่สุดในการกลับไปเลือกตัวใหม่ - library ไม่การันตีว่าจะ scan ต่อเองหลัง disconnect
        Serial.println("BACK ค้าง - รีสตาร์ทเพื่อเลือกอุปกรณ์ใหม่");
        if (displayReady) {
          display.clearDisplay();
          display.setCursor(0, 24);
          display.print("Restarting...");
          display.display();
        }
        delay(300);
        ESP.restart();
      }
      // ปล่อยปุ่ม BACK ก่อนครบ 1 วิ = สลับโหมดเสียง
      if (!btnBack.isPressed() && btnBack.pressedAt != 0 && !btnBack.longFired) {
        pulseMode = !pulseMode;
        btnBack.pressedAt = 0;
      }
      break;
  }

  // ทุก 5 วิ: ตอนต่ออยู่ frames ควรเพิ่ม ~220500 ต่อ 5 วิ (44100 x 5) ถ้าน้อยกว่านี้มากแปลว่าเสียงกระตุก
  if (millis() - lastReport > 5000) {
    lastReport = millis();
    static uint32_t lastFrames = 0;
    uint32_t f = framesSent;
    Serial.printf("frames/5s: %u (ideal ~220500 ตอนต่ออยู่) | ", f - lastFrames);
    lastFrames = f;
    printHeap("tick");
  }

  if (millis() - lastDraw > 150) {
    lastDraw = millis();
    drawScreen();
  }
  delay(20);
}
