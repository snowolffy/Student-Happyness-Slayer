/*
  BtAudioTest - sketch ทดสอบสั้นๆ ก่อนจะเอา Bluetooth audio ไปรวมกับ gadget จริง (RemoteLockKnob)

  พิสูจน์ 3 อย่าง:
    1. บอร์ด (ESP32-D0WDQ6) ต่อหูฟัง Bluetooth ผ่าน A2DP ได้จริง
    2. เสียงที่สร้างในบอร์ดไปถึงหูฟังโดยไม่กระตุก
    3. หลัง BT stack ทำงานแล้วเหลือ RAM เท่าไหร่ (ใช้ตัดสินว่าจะ stream จากเน็ตไหวไหม)

  ยังไม่ใช้ไฟล์เพลง .h - ใช้คลื่น sine ที่คำนวณสดแทน จะได้ตัดปัญหาเรื่องไฟล์/ตัวถอด MP3 ออกไปก่อน

  ต้องลง library (Library Manager หรือ zip จาก GitHub):
    - "ESP32-A2DP" by Phil Schatzmann   (https://github.com/pschatzmann/ESP32-A2DP)
    - "Adafruit SSD1306" + "Adafruit GFX Library" (มีอยู่แล้วจาก RemoteLockKnob)

  Tools > Partition Scheme: ถ้า compile แล้วขึ้น "Sketch too big" ให้เปลี่ยนเป็น
  "Huge APP (3MB No OTA/1MB SPIFFS)" - BT Classic stack ใหญ่มาก

  วิธีใช้:
    1. เปิดหูฟังเข้าโหมด pairing (ส่วนใหญ่กดปุ่ม power ค้าง จนไฟกะพริบสลับสี)
    2. upload แล้วเปิด Serial Monitor 115200 - บอร์ดจะ scan แล้วพิมพ์รายชื่ออุปกรณ์ที่เจอ
    3. ถ้า TARGET_NAME ว่าง จะต่อกับอุปกรณ์ตัวแรกที่มีชื่อ ถ้ามีหลายตัวรอบๆ ให้ใส่ชื่อหูฟังลงไป
    4. ต่อติดแล้ว: OK = เปิด/ปิดเสียง, < / > = เปลี่ยนโน้ต, BACK = เปลี่ยนเสียง (beep เป็นจังหวะ / ต่อเนื่อง)
*/

#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include "BluetoothA2DPSource.h"
#include <math.h>
#include <esp_heap_caps.h>

// ชื่อหูฟังที่จะต่อ (ตรงตัวพิมพ์เล็กใหญ่) - ว่างไว้ = ต่อกับอุปกรณ์ตัวแรกที่เจอที่มีชื่อ
const char* TARGET_NAME = "";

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
  bool consumeJustPressed() {
    bool pressed = digitalRead(pin) == LOW; // active-LOW เหมือน RemoteLockKnob
    bool just = pressed && !lastPressed;
    lastPressed = pressed;
    return just;
  }
};
Button btnPrev = {BTN_PREV_PIN, false};
Button btnNext = {BTN_NEXT_PIN, false};
Button btnBack = {BTN_BACK_PIN, false};
Button btnOk = {SW_OK_PIN, false};

BluetoothA2DPSource a2dp;

// ---- สถานะที่ BT task กับ loop() ใช้ร่วมกัน ----
// callback ของ A2DP รันใน task ของ BT stack ไม่ใช่ loop() - ห้ามแตะจอ (I2C) หรือ Serial หนักๆ ในนั้น
// เลยเก็บค่าไว้ในตัวแปรพวกนี้ แล้วให้ loop() เป็นคนพิมพ์/วาดเอง
volatile bool toneOn = true;
volatile bool pulseMode = true;  // true = beep เป็นจังหวะ (ฟังออกง่ายว่ากระตุกไหม), false = เสียงยาว
volatile float toneFreq = 440.0f;
volatile uint32_t framesSent = 0;
char lastSeenName[33] = "";
volatile bool newDeviceSeen = false;
char connectedName[33] = "";

const float NOTES[] = {262, 294, 330, 349, 392, 440, 494, 523}; // C4..C5
const char* NOTE_NAMES[] = {"C4", "D4", "E4", "F4", "G4", "A4", "B4", "C5"};
const int NOTE_COUNT = sizeof(NOTES) / sizeof(NOTES[0]);
int noteIndex = 5; // A4

const float SAMPLE_RATE = 44100.0f; // A2DP source ต้องการ 44.1kHz stereo 16-bit เสมอ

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

/// เรียกทุกครั้งที่ scan เจออุปกรณ์ - คืน true = ต่อกับตัวนี้
bool onDeviceFound(const char* name, esp_bd_addr_t address, int rssi) {
  if (name == nullptr || name[0] == '\0') return false;
  strncpy(lastSeenName, name, sizeof(lastSeenName) - 1);
  lastSeenName[sizeof(lastSeenName) - 1] = '\0';
  newDeviceSeen = true;
  bool match = (TARGET_NAME[0] == '\0') || (strcmp(name, TARGET_NAME) == 0);
  if (match) {
    strncpy(connectedName, name, sizeof(connectedName) - 1);
    connectedName[sizeof(connectedName) - 1] = '\0';
  }
  return match;
}

void printChipInfo(const char* label) {
  Serial.printf("[%s] free heap: %u bytes, largest block: %u bytes\n", label,
                ESP.getFreeHeap(), heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
}

void drawStatus() {
  if (!displayReady) return;
  display.clearDisplay();
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);
  display.setCursor(0, 0);
  display.println("BT Audio Test");
  display.println();
  if (a2dp.is_connected()) {
    display.print("OK: ");
    display.println(connectedName);
    display.print("Note: ");
    display.print(NOTE_NAMES[noteIndex]);
    display.println(toneOn ? " ON" : " OFF");
    display.println(pulseMode ? "Mode: pulse" : "Mode: steady");
  } else {
    display.println("Scanning...");
    display.print("seen: ");
    display.println(lastSeenName);
  }
  display.setCursor(0, 56);
  display.print("heap ");
  display.print(ESP.getFreeHeap() / 1024);
  display.print("KB");
  display.display();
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
  printChipInfo("before BT");

  pinMode(BTN_PREV_PIN, INPUT_PULLUP);
  pinMode(BTN_NEXT_PIN, INPUT_PULLUP);
  pinMode(BTN_BACK_PIN, INPUT_PULLUP);
  pinMode(SW_OK_PIN, INPUT);

  Wire.begin();
  displayReady = display.begin(SSD1306_SWITCHCAPVCC, OLED_I2C_ADDRESS);
  if (!displayReady) Serial.println("OLED ไม่ตอบ - ดูผลทาง Serial อย่างเดียว");
  drawStatus();

  a2dp.set_ssid_callback(onDeviceFound);
  a2dp.set_auto_reconnect(false); // ทดสอบให้เห็นการ scan ใหม่ทุกครั้ง ไม่ไปต่อตัวเก่าที่จำไว้
  a2dp.set_data_callback_in_frames(getFrames);
  a2dp.set_volume(40); // 0-127
  a2dp.start();
  Serial.println("BT started - กำลัง scan (เปิดหูฟังเข้าโหมด pairing)");
  printChipInfo("after BT start");
}

void loop() {
  static bool wasConnected = false;
  static unsigned long lastReport = 0;
  static unsigned long lastDraw = 0;

  if (newDeviceSeen) {
    newDeviceSeen = false;
    Serial.printf("found: %s\n", lastSeenName);
  }

  bool connected = a2dp.is_connected();
  if (connected != wasConnected) {
    wasConnected = connected;
    Serial.println(connected ? "CONNECTED - ควรได้ยินเสียง beep" : "DISCONNECTED");
    printChipInfo(connected ? "connected" : "disconnected");
  }

  if (btnOk.consumeJustPressed()) toneOn = !toneOn;
  if (btnNext.consumeJustPressed()) { noteIndex = (noteIndex + 1) % NOTE_COUNT; toneFreq = NOTES[noteIndex]; }
  if (btnPrev.consumeJustPressed()) { noteIndex = (noteIndex - 1 + NOTE_COUNT) % NOTE_COUNT; toneFreq = NOTES[noteIndex]; }
  if (btnBack.consumeJustPressed()) pulseMode = !pulseMode;

  // ทุก 5 วิ: framesSent ควรเพิ่ม ~220500 ต่อ 5 วิ (44100 x 5) ถ้าน้อยกว่านี้มากแปลว่าเสียงกระตุก
  if (millis() - lastReport > 5000) {
    lastReport = millis();
    static uint32_t lastFrames = 0;
    uint32_t f = framesSent;
    Serial.printf("frames/5s: %u (ideal ~220500) | ", f - lastFrames);
    lastFrames = f;
    printChipInfo("tick");
  }

  if (millis() - lastDraw > 250) {
    lastDraw = millis();
    drawStatus();
  }
  delay(20);
}
