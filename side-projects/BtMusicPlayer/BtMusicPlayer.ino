/*
  BtMusicPlayer - gadget: เล่นเพลง MP3 ที่ฝังไว้ใน flash ออกหูฟัง Bluetooth + รีโมทไฟ (ESP-NOW)

  เปิดเครื่อง -> หน้า Home (ยังไม่เปิด Bluetooth / ESP-NOW) เลือก:
    Music (Bluetooth) | Lamp (รีโมท RfidLamp ผ่าน ESP-NOW, ดู lamp_remote.h) | Display (ความสว่าง/เวลาดับจอ)
  ออกจากโหมด (Home ในเมนู / BACK ในโหมด Lamp) = รีสตาร์ทกลับ Home
  จอ: ดับเองเมื่อไม่ได้แตะตามเวลาที่ตั้ง, จอดับอยู่กดปุ่มแรก = แค่ปลุกจอ, OK ค้าง 1 วิ = ดับจอทันที (ดู display_power.h)
  บอร์ด: Friend Robot HiFi 1.1 (ESP32-D0WDQ6, จอ OLED SSD1306 128x64, ปุ่ม 13/14/25/36)
  ต่อยอดจาก BtAudioTest (หน้าเลือกอุปกรณ์เหมือนเดิม ที่ทดสอบแล้วว่าต่อหูฟังติด)

  ต้องลง library แบบ zip จาก GitHub (Sketch > Include Library > Add .ZIP Library...):
    - ESP32-A2DP      https://github.com/pschatzmann/ESP32-A2DP        (ลงไว้แล้วตอน BtAudioTest)
    - arduino-libhelix https://github.com/pschatzmann/arduino-libhelix  (ตัวถอด MP3)
  และจาก Library Manager: Adafruit SSD1306 + Adafruit GFX Library

  Tools > Partition Scheme: "Huge APP (3MB No OTA/1MB SPIFFS)" - ที่เหลือจากโปรแกรมคือที่ใส่เพลง

  เพิ่มเพลง: ดู songs.h

  การทำงาน (3 ส่วนวิ่งขนานกัน):
    decoderTask (core 1)  : อ่าน MP3 จาก flash ทีละก้อน -> libhelix ถอดเป็น PCM -> ใส่ ring buffer
    getFrames  (BT task)  : A2DP ขอเสียง -> ดึงจาก ring buffer (ถ้าไม่พอเติมความเงียบ ไม่ค้าง)
    loop()     (core 1)   : ปุ่ม + วาดจอ + สั่งเปลี่ยนเพลงผ่านตัวแปร request (ไม่แตะ decoder ตรงๆ)

  ปุ่มหน้าเล่นเพลง:
    OK = เล่น/หยุด   < / > กดสั้น = เพลงก่อน/ถัดไป, กดค้าง = กรอถอยหลัง/ไปข้างหน้า   BACK สั้น = เมนู
    BACK ค้าง 1 วิ (ทุกหน้าย่อย) = รีสตาร์ทกลับไปเลือกอุปกรณ์ใหม่
  เมนู: Song list (เลือกเพลงจากรายการ) / Volume / Mode (Repeat all -> Repeat one -> Shuffle) / Change device

  หูฟังหลุด (เดินไกล/ปิดหูฟัง): หยุดเพลงไว้ แล้วต่อกลับเองอัตโนมัติ ต่อติดแล้วเล่นต่อจากจุดเดิม
  บูตเครื่อง: ต่อหูฟังตัวล่าสุดเอง (ถ้าเปิดอยู่) - Change device ในเมนู = ลืมตัวล่าสุดแล้วกลับไปเลือกใหม่
  มุมขวาบนหน้าเล่นเพลง = แท่งความแรงสัญญาณ, กำลังส่ง BT ตั้งไว้สูงสุด (+9 dBm)

  รองรับเพลง 44100, 22050 และ 11025 Hz (22050/11025 ขยายเป็น 44100 ตอนเล่น) - rate อื่นจอขึ้นเตือน

  partitions.csv ในโฟลเดอร์นี้: ยก flash ที่ Huge APP เว้นไว้เป็น SPIFFS (ไม่ได้ใช้) มาให้โปรแกรม+เพลง
  app 3MB -> 3.94MB - ดู README เรื่องการตั้ง Partition Scheme
*/

#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include "BluetoothA2DPSource.h"
#include "MP3DecoderHelix.h"
#include <esp_heap_caps.h>
#include <esp_bt.h>          // esp_bredr_tx_power_set
#include <esp_gap_bt_api.h>  // esp_bt_gap_read_rssi_delta
#include <Preferences.h>     // จำชื่อหูฟังตัวล่าสุด (ตัว library จำแค่ address)

using namespace libhelix;

struct Song {
  const char* title;
  const uint8_t* data;
  size_t length;
};
#include "songs.h"
const int SONG_COUNT = sizeof(SONGS) / sizeof(SONGS[0]);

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

// ================================================================
// ปุ่ม: แยก "เพิ่งกด" / "กดสั้นแล้วปล่อย" / "กดค้างครบเวลา"
// ================================================================
struct Button {
  int pin;
  bool down;
  unsigned long downAt;
  bool longFired;
  bool evPress, evShort, evLong; // event ของรอบนี้ - อ่านได้หลัง update()
  bool ignoreUntilRelease;        // ปุ่มนี้ถูกใช้ปลุกจอ - ไม่นับ event ใดๆ จนกว่าจะปล่อย

  /// ทิ้ง event ของการกดครั้งนี้ทั้งหมด (รวมตอนปล่อย/กดค้าง)
  void swallow() {
    evPress = evShort = evLong = false;
    if (down) ignoreUntilRelease = true;
  }

  void update(unsigned long longMs) {
    evPress = evShort = evLong = false;
    bool now = digitalRead(pin) == LOW; // active-LOW เหมือน RemoteLockKnob
    if (ignoreUntilRelease) {
      if (!now) ignoreUntilRelease = false;
      down = now;
      return;
    }
    if (now && !down) { downAt = millis(); longFired = false; evPress = true; }
    if (now && !longFired && millis() - downAt >= longMs) { longFired = true; evLong = true; }
    if (!now && down && !longFired) evShort = true;
    down = now;
  }
};
Button btnPrev = {BTN_PREV_PIN};
Button btnNext = {BTN_NEXT_PIN};
Button btnBack = {BTN_BACK_PIN};
Button btnOk = {SW_OK_PIN};

// ================================================================
// ring buffer เสียง (stereo 16-bit) - producer = decoder, consumer = A2DP callback
// SPSC แบบไม่ใช้ lock: head เขียนโดย producer อย่างเดียว, tail เขียนโดย consumer อย่างเดียว
// ================================================================
// 4096 x 4 bytes = 16KB = ~93ms ของเสียง - เดิม 8192 (32KB) แต่หลังเพิ่ม WiFi (โหมด Lamp) ตอนเล่นเพลง heap
// เหลือ ~15-24KB, largest block ลงไปถึง 2KB (ผลทดสอบจริง 2026-12-01) BT stack ขอ buffer ไม่ได้ -> เสียงสะดุด
// decoder เติม ring เต็มตลอดอยู่แล้ว (log: 7400-8192/8192) จึงลดได้โดยไม่เสียความลื่น
const uint32_t RING_FRAMES = 4096;
Frame* ring = nullptr;
volatile uint32_t ringHead = 0;      // ตำแหน่งที่จะเขียนถัดไป (นับสะสม ไม่วนกลับ)
volatile uint32_t ringTail = 0;      // ตำแหน่งที่จะอ่านถัดไป
volatile bool flushRequested = false; // producer ขอให้ consumer ทิ้งของค้างใน ring

uint32_t ringUsed() { return ringHead - ringTail; }
uint32_t ringFree() { return RING_FRAMES - ringUsed(); }

// ================================================================
// สถานะเพลง
// ================================================================
volatile bool paused = false;
volatile int volumePercent = 70;          // 0-100 - ปรับในซอฟต์แวร์ตอนส่งเสียงออก
volatile int currentSong = 0;
volatile int requestedSong = 0;           // loop() ตั้งค่านี้ -> decoderTask เป็นคนเปลี่ยนเพลงจริง
volatile bool songRequestPending = true;  // เริ่มเครื่องให้โหลดเพลงแรก
volatile bool songFinished = false;       // decoder ป้อนหมดไฟล์แล้ว และ ring ว่างแล้ว
volatile uint32_t framesPlayed = 0;       // เฟรมที่เล่นไปแล้วของเพลงปัจจุบัน -> คิดเวลาที่ผ่านไป
volatile int songBitrate = 0;             // bps จาก MP3 header -> ใช้ประมาณความยาวเพลง
volatile int songSampleRate = 0;
volatile int songChannels = 0;
volatile int seekRequestSec = -1;          // loop() ตั้ง -> decoderTask กระโดดไปวินาทีนั้น (-1 = ไม่มีคำขอ)

// สถานะตอนกดค้าง < / > เพื่อกรอ (ใช้ใน loop เท่านั้น) - กรอจริงตอนปล่อยปุ่ม จะได้ไม่ล้าง buffer รัวๆ
bool seeking = false;
int seekTargetSec = 0;
unsigned long seekStartedAt = 0;
unsigned long lastSeekStep = 0;

/// MP3DecoderHelix ที่ "เริ่มเพลงใหม่ได้โดยไม่คืน RAM"
/// เดิมเปลี่ยนเพลงด้วย end()+begin() ซึ่ง free แล้ว malloc ตัวถอดใหม่ทั้งก้อน - พอ BT เปิดแล้ว heap แตกเป็น
/// ก้อนเล็กๆ (largest block ~19KB) จอง 8708 bytes ไม่ได้ ขึ้น "libhelix - allocateation failed"
/// ตอนนี้จองครั้งเดียวใน setup() ก่อนเปิด BT แล้วเปลี่ยนเพลงแค่ล้าง buffer ที่ค้าง
class ReusableMp3Decoder : public MP3DecoderHelix {
 public:
  void restartStream() {
    frame_buffer.reset(); // ทิ้ง MP3 ที่ป้อนค้างไว้ของเพลงเก่า (protected ใน CommonHelix)
    frame_counter = 0;
  }
};
ReusableMp3Decoder mp3;
volatile int skipPcmFrames = 0; // ทิ้งเสียง 2 frame แรกหลังเปลี่ยนเพลง - ตัวถอดยังจำข้อมูลเพลงเก่า อาจมีเสียงแปลก
size_t songPos = 0; // ตำแหน่งในไฟล์ MP3 - ใช้เฉพาะใน decoderTask

// ================================================================
// Bluetooth + หน้าเลือกอุปกรณ์ (เหมือน BtAudioTest)
// ================================================================
// ความแรงสัญญาณขณะต่ออยู่: ESP32 ให้มาเป็น "delta เทียบกับช่วงที่ดี" (0 = ดี, ติดลบ = อ่อนลง) ไม่ใช่ dBm ตรงๆ
volatile int linkRssiDelta = 0;
volatile bool linkRssiValid = false;

/// BluetoothA2DPSource + ดักผลอ่าน RSSI ของลิงก์ที่ต่ออยู่ - library ถือ GAP callback ไว้เอง
/// จึง override แล้วส่งต่อให้ตัวเดิมทุก event (ไม่งั้น scan/connect ของ library จะพัง)
class MusicA2DPSource : public BluetoothA2DPSource {
 protected:
  void app_gap_callback(esp_bt_gap_cb_event_t event, esp_bt_gap_cb_param_t* param) override {
    if (event == ESP_BT_GAP_READ_RSSI_DELTA_EVT) {
      if (param->read_rssi_delta.stat == ESP_BT_STATUS_SUCCESS) {
        linkRssiDelta = param->read_rssi_delta.rssi_delta;
        linkRssiValid = true;
      }
    }
    BluetoothA2DPSource::app_gap_callback(event, param);
  }
};
MusicA2DPSource a2dp;

Preferences prefs;
bool everConnected = false;  // เคยต่อติดแล้วในรอบบูตนี้ -> หลุดแล้วต่อกลับ = เล่นต่อจากเดิม ไม่เริ่มเพลงแรกใหม่
bool reconnecting = false;   // หน้า Connecting อยู่ในโหมด "ต่อกลับเอง" (หลุด หรือบูตแล้วต่อตัวล่าสุด)

struct FoundDevice {
  char name[33];
  uint8_t addr[6];
  int rssi;
};
const int MAX_DEVICES = 16;
FoundDevice devices[MAX_DEVICES];
volatile int deviceCount = 0;
portMUX_TYPE deviceLock = portMUX_INITIALIZER_UNLOCKED;
volatile bool hasChoice = false;
uint8_t chosenAddr[6];
char chosenName[33] = "";

enum AppMode { APP_HOME, APP_MUSIC, APP_LAMP };
AppMode appMode = APP_HOME;
enum Screen { SCREEN_HOME, SCREEN_DISPLAY_SET, SCREEN_PICK, SCREEN_CONNECTING, SCREEN_PLAYER, SCREEN_LAMP,
              SCREEN_NO_SONGS };
Screen screen = SCREEN_HOME;
int pickCursor = 0;
int pickScrollTop = 0;
const int VISIBLE_ROWS = 5;
unsigned long connectStartedAt = 0;

// หน้าย่อยภายในหน้าเล่นเพลง
enum PlayerView { VIEW_NOW, VIEW_MENU, VIEW_SONGS, VIEW_VOLUME };
PlayerView view = VIEW_NOW;
int menuCursor = 0;
int songCursor = 0;
int songScrollTop = 0;

enum PlayMode { MODE_ALL, MODE_ONE, MODE_SHUFFLE };
PlayMode playMode = MODE_ALL;
const char* PLAY_MODE_NAMES[] = {"Repeat all", "Repeat one", "Shuffle"};

// ประวัติเพลงที่เล่นไปแล้ว - ใช้ตอนกด < ในโหมดสุ่ม ให้ย้อนกลับไปเพลงที่ฟังเมื่อกี้ได้จริง
const int HISTORY_MAX = 16;
int history[HISTORY_MAX];
int historyLen = 0;

// ค่าตัวอย่างล่าสุดของเพลงก่อนหน้า (ต่อ channel) - ใช้ลากเส้นตอนขยาย 22050 -> 44100 ให้เสียงต่อเนื่อง
int16_t prevL = 0, prevR = 0;

/// รอจน ring มีที่ว่าง 1 ช่อง - คืน false ถ้าถูกสั่งเปลี่ยนเพลงระหว่างรอ (ทิ้งเสียงที่เหลือของเพลงเก่าได้เลย)
/// รันใน decoderTask จึง block ได้ (ไม่ใช่ BT task) - ถ้าหยุดเพลงอยู่ จะรอจนกดเล่นต่อหรือเปลี่ยนเพลง
bool waitRingSpace() {
  while (ringFree() == 0) {
    if (songRequestPending || seekRequestSec >= 0) return false;
    vTaskDelay(pdMS_TO_TICKS(2));
  }
  return true;
}

void pushFrame(int16_t l, int16_t r) {
  Frame& f = ring[ringHead % RING_FRAMES];
  f.channel1 = l;
  f.channel2 = r;
  ringHead = ringHead + 1;
}

/// libhelix เรียกทุกครั้งที่ถอดได้ 1 MP3 frame (เช่น mono 1152 samples ที่ 44.1kHz, 576 ที่ 22.05kHz)
/// รันใน decoderTask - ใส่ลง ring buffer
/// A2DP รับแค่ 44100 Hz - ถ้าเพลงเป็น 22050 (x2) หรือ 11025 (x4) จะขยายด้วยการลากเส้นตรงระหว่างตัวอย่าง
/// (linear interpolation) ส่วน rate อื่นที่หารไม่ลงตัว (48000/32000/24000/...) เล่นแบบเดิม + จอขึ้นเตือน
void onPcm(MP3FrameInfo& info, short* pcm, size_t len, void* ref) {
  if (skipPcmFrames > 0) {
    skipPcmFrames = skipPcmFrames - 1;
    return;
  }
  songSampleRate = info.samprate;
  songChannels = info.nChans;
  if (info.bitrate > 0) songBitrate = info.bitrate;
  int ch = info.nChans > 0 ? info.nChans : 1;
  int factor = 1;
  if (info.samprate > 0 && info.samprate < 44100 && 44100 % info.samprate == 0) factor = 44100 / info.samprate;

  size_t frames = len / ch;
  for (size_t i = 0; i < frames; i++) {
    int16_t l = (ch == 1) ? pcm[i] : pcm[i * 2];
    int16_t r = (ch == 1) ? pcm[i] : pcm[i * 2 + 1];
    for (int k = 1; k <= factor; k++) {
      if (!waitRingSpace()) return;
      if (k == factor) {
        pushFrame(l, r);
      } else {
        pushFrame((int16_t)(prevL + (int32_t)(l - prevL) * k / factor),
                  (int16_t)(prevR + (int32_t)(r - prevR) * k / factor));
      }
    }
    prevL = l;
    prevR = r;
  }
}

/// A2DP ขอเสียง - ห้าม block/print เด็ดขาด
int32_t getFrames(Frame* frame, int32_t frameCount) {
  if (flushRequested) {
    ringTail = ringHead;
    flushRequested = false;
  }
  int32_t gain = volumePercent; // 0-100
  for (int32_t i = 0; i < frameCount; i++) {
    if (!paused && ringUsed() > 0) {
      Frame& src = ring[ringTail % RING_FRAMES];
      frame[i].channel1 = (int16_t)((int32_t)src.channel1 * gain / 100);
      frame[i].channel2 = (int16_t)((int32_t)src.channel2 * gain / 100);
      ringTail = ringTail + 1;
      framesPlayed = framesPlayed + 1;
    } else {
      frame[i].channel1 = 0;
      frame[i].channel2 = 0;
    }
  }
  return frameCount;
}

/// task ถอด MP3 - วิ่งตลอดเวลา ป้อนข้อมูลเมื่อ ring มีที่ว่างพอ
/// ขอให้ฝั่ง A2DP ทิ้งเสียงที่ค้างใน ring แล้วรอจนทิ้งเสร็จ (ถ้ายังไม่ต่อหูฟัง ทิ้งเองเลย)
/// รอไม่เกิน 300ms - ถ้าหูฟังหลุดกลางทาง callback จะไม่ถูกเรียกอีก ห้ามรอค้างตลอดไป
void flushRing() {
  flushRequested = a2dp.is_connected();
  for (int waited = 0; flushRequested && waited < 300; waited += 2) vTaskDelay(pdMS_TO_TICKS(2));
  flushRequested = false;
  ringTail = ringHead;
}

void decoderTask(void* arg) {
  // ป้อนทีละ 128 bytes เมื่อ ring ว่างพอ - ถ้าถอดออกมาเกินที่ว่าง onPcm จะรอเอง ไม่ทิ้งเสียง
  // (เพลง bitrate ต่ำ 1 ก้อนมีได้หลาย MP3 frame และ 22050 Hz ขยายเป็น 2 เท่า - เดิมทิ้งส่วนเกินจะเสียงขาด)
  // NEED_FREE ต่ำได้เพราะ onPcm รอที่ว่างเองแล้ว - เดิมตั้ง 4608 ทำให้ ring ค้างที่ ~4600/8192 (~100ms)
  // ตั้งต่ำ ring จะเต็มเกือบตลอด (~180ms) กันสะดุดได้ดีกว่า (ผลทดสอบจริง 2026-11-28)
  const size_t CHUNK = 128;
  const uint32_t NEED_FREE = 1024;
  while (true) {
    if (songRequestPending) {
      flushRing();
      seekRequestSec = -1; // คำขอกรอของเพลงเก่าไม่เกี่ยวแล้ว
      mp3.restartStream();
      skipPcmFrames = 2;
      prevL = prevR = 0;
      currentSong = requestedSong;
      songPos = 0;
      framesPlayed = 0;
      songBitrate = 0;
      songFinished = false;
      songRequestPending = false;
    }

    if (seekRequestSec >= 0) {
      // กรอ: MP3 ของเราเป็น CBR (bitrate คงที่) ตำแหน่ง byte = วินาที x bitrate / 8 แล้วให้ libhelix หา
      // จุดเริ่ม frame (sync word) ถัดไปเอง - คลาดเคลื่อนไม่เกิน 1 frame (~26ms) + ID3 header ต้นไฟล์
      int sec = seekRequestSec;
      int br = songBitrate;
      flushRing();
      mp3.restartStream();
      skipPcmFrames = 1;
      prevL = prevR = 0;
      size_t len = SONGS[currentSong].length;
      size_t pos = (br > 0) ? (size_t)((uint64_t)sec * br / 8) : 0;
      if (pos >= len) pos = len - 1;
      songPos = pos;
      framesPlayed = (uint32_t)sec * 44100;
      songFinished = false;
      seekRequestSec = -1;
    }

    const Song& s = SONGS[currentSong];
    if (songPos < s.length) {
      if (!paused && ringFree() >= NEED_FREE) {
        size_t n = s.length - songPos;
        if (n > CHUNK) n = CHUNK;
        mp3.write(s.data + songPos, n);
        songPos += n;
        if (songPos >= s.length) mp3.flush(); // ถอด frame สุดท้ายที่ค้างอยู่
        // พัก 1 tick ทุกก้อน ให้ loop() ได้ทำงาน (กรณีไฟล์มีรูปปก/ID3 ยาวๆ ที่ป้อนแล้วไม่ได้เสียงออกมา
        // ถ้าไม่พักจะวนแย่ง CPU ไปเรื่อยๆ) - 256 bytes ต่อ 1ms ยังเร็วกว่าที่เพลงเล่นจริงหลายสิบเท่า
        vTaskDelay(1);
        continue;
      }
    } else if (!songFinished && ringUsed() == 0) {
      songFinished = true; // loop() จะสั่งเพลงถัดไปเอง
    }
    vTaskDelay(pdMS_TO_TICKS(5));
  }
}

bool onDeviceFound(const char* name, esp_bd_addr_t address, int rssi) {
  if (name == nullptr || name[0] == '\0') return false;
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
  return match;
}

void printHeap(const char* label) {
  Serial.printf("[%s] free heap: %u bytes, largest block: %u bytes\n", label,
                ESP.getFreeHeap(), heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
}

// ================================================================
// คำสั่งเพลง (เรียกจาก loop)
// ================================================================
void playSong(int index) {
  if (SONG_COUNT == 0) return;
  requestedSong = (index % SONG_COUNT + SONG_COUNT) % SONG_COUNT;
  songRequestPending = true;
  paused = false;
}

/// เพลงที่กำลังเล่น "หรือกำลังจะเล่น" - กดข้ามเพลงรัวๆ ก่อน decoder เปลี่ยนเสร็จจะได้ไม่นับซ้ำจากเพลงเดิม
int activeSong() {
  return songRequestPending ? requestedSong : currentSong;
}

void pushHistory(int song) {
  if (historyLen == HISTORY_MAX) {
    memmove(history, history + 1, (HISTORY_MAX - 1) * sizeof(int));
    historyLen = HISTORY_MAX - 1;
  }
  history[historyLen++] = song;
}

/// manual = ผู้ใช้กด > เอง (โหมด Repeat one จะยังข้ามไปเพลงถัดไป), false = เพลงจบเอง
void playNext(bool manual) {
  int cur = activeSong();
  int next;
  if (SONG_COUNT == 1) {
    next = 0;
  } else if (playMode == MODE_SHUFFLE) {
    do { next = random(SONG_COUNT); } while (next == cur);
  } else if (playMode == MODE_ONE && !manual) {
    next = cur;
  } else {
    next = cur + 1;
  }
  if (next != cur) pushHistory(cur);
  playSong(next);
}

void playPrev() {
  // เล่นเกิน 3 วิแล้ว = กลับไปต้นเพลงเดิม (เหมือนเครื่องเล่นทั่วไป)
  if (!songRequestPending && framesPlayed > 44100 * 3) {
    playSong(currentSong);
  } else if (playMode == MODE_SHUFFLE && historyLen > 0) {
    playSong(history[--historyLen]);
  } else {
    playSong(activeSong() - 1);
  }
}

// ================================================================
// วาดจอ
// ================================================================
void printClipped(const char* s, int maxChars) {
  int len = strlen(s);
  if (len <= maxChars) { display.print(s); return; }
  for (int i = 0; i < maxChars - 1; i++) display.print(s[i]);
  display.print('~');
}

/// ข้อความยาวเกินจอ -> เลื่อนวนไปเรื่อยๆ
void printMarquee(const char* s, int maxChars) {
  int len = strlen(s);
  if (len <= maxChars) { display.print(s); return; }
  int span = len + 4; // เว้นช่องว่างก่อนวนกลับ
  int offset = (millis() / 300) % span;
  for (int i = 0; i < maxChars; i++) {
    int k = (offset + i) % span;
    display.print(k < len ? s[k] : ' ');
  }
}

void printTime(uint32_t seconds) {
  display.printf("%02u:%02u", (unsigned)(seconds / 60), (unsigned)(seconds % 60));
}

void drawPickScreen() {
  FoundDevice snapshot[MAX_DEVICES];
  int count;
  portENTER_CRITICAL(&deviceLock);
  count = deviceCount;
  memcpy(snapshot, devices, sizeof(FoundDevice) * count);
  portEXIT_CRITICAL(&deviceLock);

  display.setCursor(0, 0);
  display.printf("Pick device (%d)", count);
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
    int i = pickScrollTop + row;
    if (i >= count) break;
    int y = 13 + row * 10;
    if (i == pickCursor) {
      display.fillRect(0, y - 1, 128, 10, SSD1306_WHITE);
      display.setTextColor(SSD1306_BLACK);
    }
    display.setCursor(2, y);
    printClipped(snapshot[i].name, 16);
    display.setCursor(104, y);
    display.print(snapshot[i].rssi);
    display.setTextColor(SSD1306_WHITE);
  }
}

void drawConnectingScreen() {
  display.setCursor(0, 0);
  display.println(reconnecting ? "Reconnecting..." : "Connecting...");
  display.drawFastHLine(0, 10, 128, SSD1306_WHITE);
  display.setCursor(0, 16);
  printClipped(chosenName[0] ? chosenName : "last device", 21);
  display.setCursor(0, 32);
  display.printf("%lus", (millis() - connectStartedAt) / 1000);
  if (reconnecting) {
    display.setCursor(0, 44);
    display.print("turn headphones on");
  }
  display.setCursor(0, 56);
  display.print("BACK = pick device");
}

void drawPlayIcon(int x, int y) {
  if (paused) {
    display.fillRect(x, y, 3, 8, SSD1306_WHITE);
    display.fillRect(x + 5, y, 3, 8, SSD1306_WHITE);
  } else {
    display.fillTriangle(x, y, x, y + 7, x + 7, y + 4, SSD1306_WHITE);
  }
}

/// แถวเลือกในรายการ - แถวที่เลือกเป็นแถบขาวตัวดำ
void drawListRow(int row, bool selected) {
  int y = 13 + row * 10;
  if (selected) {
    display.fillRect(0, y - 1, 128, 10, SSD1306_WHITE);
    display.setTextColor(SSD1306_BLACK);
  } else {
    display.setTextColor(SSD1306_WHITE);
  }
  display.setCursor(2, y);
}

void drawHeader(const char* title) {
  display.setTextColor(SSD1306_WHITE);
  display.setCursor(0, 0);
  display.print(title);
  display.drawFastHLine(0, 10, 128, SSD1306_WHITE);
}

/// แท่งสัญญาณ 4 ขีด จาก RSSI delta - เกณฑ์ตั้งคร่าวๆ ยังไม่ได้วัดเทียบกับระยะจริง
int signalBars() {
  if (!linkRssiValid) return -1;
  int d = linkRssiDelta;
  if (d >= 0) return 4;
  if (d >= -5) return 3;
  if (d >= -12) return 2;
  if (d >= -20) return 1;
  return 0;
}

void drawSignalBars(int x, int y) {
  int bars = signalBars();
  for (int i = 0; i < 4; i++) {
    int h = 2 + i * 2;
    int bx = x + i * 4;
    int by = y + 8 - h;
    if (i < bars) display.fillRect(bx, by, 3, h, SSD1306_WHITE);
    else display.drawFastHLine(bx, y + 7, 3, SSD1306_WHITE); // ขีดว่าง = ไม่มีสัญญาณขั้นนี้
  }
}

void drawNowPlaying() {
  int song = currentSong;

  // บรรทัดบน: เลขเพลง + โหมด + ชื่ออุปกรณ์
  display.setCursor(0, 0);
  display.printf("%d/%d", song + 1, SONG_COUNT);
  drawSignalBars(112, 0);
  if (playMode == MODE_ONE) display.print(" [1]");
  if (playMode == MODE_SHUFFLE) display.print(" [S]");
  int16_t x = display.getCursorX() + 6;
  if (x < 104) {
    display.setCursor(x, 0);
    printClipped(chosenName, (110 - x) / 6);
  }
  display.drawFastHLine(0, 10, 128, SSD1306_WHITE);

  display.setCursor(0, 15);
  printMarquee(SONGS[song].title, 21);

  // เวลา + แถบความคืบหน้า
  uint32_t elapsed = framesPlayed / 44100; // เฟรมขาออก 44100 เสมอ (เพลง 22050 ถูกขยายแล้ว) จึงนับถูกทุก rate
  if (seeking) elapsed = seekTargetSec;
  uint32_t total = 0;
  int br = songBitrate;
  if (br > 0) total = (uint32_t)((uint64_t)SONGS[song].length * 8 / br);
  int barW = 0;
  if (total > 0) barW = (int)min<uint32_t>(124, elapsed * 124 / total);
  display.drawRect(0, 30, 128, 6, SSD1306_WHITE);
  display.fillRect(2, 32, barW, 2, SSD1306_WHITE);

  if (seeking) {
    // ไอคอนกรอ << หรือ >> แทนปุ่มเล่น
    bool fwd = btnNext.down;
    for (int k = 0; k < 2; k++) {
      int x = k * 5;
      if (fwd) display.fillTriangle(x, 41, x, 48, x + 4, 44, SSD1306_WHITE);
      else display.fillTriangle(x + 4, 41, x + 4, 48, x, 44, SSD1306_WHITE);
    }
  } else {
    drawPlayIcon(0, 41);
  }
  display.setCursor(14, 41);
  printTime(elapsed);
  display.print(" / ");
  if (total > 0) printTime(total); else display.print("--:--");

  // เตือนเฉพาะ rate ที่ขยายเป็น 44100 ไม่ได้ (เพลงจะเร็ว/ช้าผิด) - 44100/22050/11025 เล่นถูกต้อง
  int sr = songSampleRate;
  display.setCursor(0, 56);
  if (sr != 0 && 44100 % sr != 0) {
    display.printf("! %dHz unsupported", sr);
  } else {
    display.print("BACK: menu");
  }
}

void drawScrollList(const char* title, const char* const* items, int count, int cursor, int& scrollTop);
const int MENU_COUNT = 7;
int menuScrollTop = 0;

void drawMenu() {
  char modeLine[24];
  snprintf(modeLine, sizeof(modeLine), "Mode: %s", PLAY_MODE_NAMES[playMode]);
  const char* items[MENU_COUNT] = {"Song list", "Volume", modeLine, "Display", "Screen off",
                                   "Change device", "Home"};
  drawScrollList("Menu", items, MENU_COUNT, menuCursor, menuScrollTop);
}

void drawSongList() {
  char title[24];
  snprintf(title, sizeof(title), "Songs (%d)", SONG_COUNT);
  drawHeader(title);
  for (int row = 0; row < VISIBLE_ROWS; row++) {
    int i = songScrollTop + row;
    if (i >= SONG_COUNT) break;
    bool selected = (i == songCursor);
    drawListRow(row, selected);
    display.print(i == currentSong ? '>' : ' '); // > = เพลงที่กำลังเล่น
    if (selected) printMarquee(SONGS[i].title, 20);
    else printClipped(SONGS[i].title, 20);
  }
  display.setTextColor(SSD1306_WHITE);
}

void drawVolume() {
  drawHeader("Volume");
  display.setTextSize(2);
  display.setCursor(40, 18);
  display.printf("%d%%", (int)volumePercent);
  display.setTextSize(1);
  display.drawRect(0, 40, 128, 10, SSD1306_WHITE);
  display.fillRect(2, 42, volumePercent * 124 / 100, 6, SSD1306_WHITE);
  display.setCursor(0, 56);
  display.print("< >  OK/BACK: done");
}

void drawPlayerScreen() {
  switch (view) {
    case VIEW_NOW: drawNowPlaying(); break;
    case VIEW_MENU: drawMenu(); break;
    case VIEW_SONGS: drawSongList(); break;
    case VIEW_VOLUME: drawVolume(); break;
  }
}

#include "display_power.h"
#include "lamp_remote.h"

void drawScreen() {
  if (!displayReady || !screenOn) return; // จอดับอยู่ ไม่ต้องเสียเวลาส่งภาพ
  display.clearDisplay();
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);
  switch (screen) {
    case SCREEN_PICK: drawPickScreen(); break;
    case SCREEN_CONNECTING: drawConnectingScreen(); break;
    case SCREEN_PLAYER: drawPlayerScreen(); break;
    case SCREEN_HOME: drawHome(); break;
    case SCREEN_DISPLAY_SET: drawDisplaySettings(); break;
    case SCREEN_LAMP: drawLampScreen(); break;
    case SCREEN_NO_SONGS:
      drawHeader("Music");
      display.setCursor(0, 18);
      display.println("No songs!");
      display.println();
      display.println("Add songs in songs.h");
      display.setCursor(0, 56);
      display.print("BACK: home");
      break;
  }
  display.display();
}

// ================================================================
// ปุ่มแต่ละหน้า
// ================================================================
void clearChoice() {
  portENTER_CRITICAL(&deviceLock);
  hasChoice = false;
  portEXIT_CRITICAL(&deviceLock);
}

void handlePick() {
  int count = deviceCount;
  if (count == 0) return;
  if (pickCursor >= count) pickCursor = count - 1;
  if (btnNext.evPress) pickCursor = (pickCursor + 1) % count;
  if (btnPrev.evPress) pickCursor = (pickCursor - 1 + count) % count;
  if (pickCursor < pickScrollTop) pickScrollTop = pickCursor;
  if (pickCursor >= pickScrollTop + VISIBLE_ROWS) pickScrollTop = pickCursor - VISIBLE_ROWS + 1;

  if (btnOk.evPress) {
    portENTER_CRITICAL(&deviceLock);
    memcpy(chosenAddr, devices[pickCursor].addr, 6);
    strncpy(chosenName, devices[pickCursor].name, sizeof(chosenName) - 1);
    chosenName[sizeof(chosenName) - 1] = '\0';
    hasChoice = true;
    portEXIT_CRITICAL(&deviceLock);
    connectStartedAt = millis();
    screen = SCREEN_CONNECTING;
    Serial.printf("เลือก: %s\n", chosenName);
  }
}

/// ต่อติดแล้ว (ครั้งแรก, ต่อกลับหลังหลุด, หรือ library ต่อตัวล่าสุดให้ตอนบูต)
void onConnected() {
  // address/ชื่อของตัวที่ต่ออยู่จริง - ใช้อ่าน RSSI และจำไว้ใช้ตอนบูตครั้งหน้า
  memcpy(chosenAddr, *a2dp.get_last_peer_address(), 6);
  if (chosenName[0] == '\0') {
    portENTER_CRITICAL(&deviceLock);
    for (int i = 0; i < deviceCount; i++) {
      if (memcmp(devices[i].addr, chosenAddr, 6) == 0) {
        strncpy(chosenName, devices[i].name, sizeof(chosenName) - 1);
        chosenName[sizeof(chosenName) - 1] = '\0';
      }
    }
    portEXIT_CRITICAL(&deviceLock);
  }
  if (chosenName[0] && prefs.getString("name", "") != chosenName) prefs.putString("name", chosenName);

  // ตั้งกำลังส่งซ้ำตอนต่อติด - ตอน a2dp.start() ตั้งแล้วได้ OK แต่อ่านกลับได้แค่ระดับ 4-5 (ผลทดสอบจริง)
  // น่าจะเพราะ BT เริ่ม scan ไปก่อนแล้ว ลองตั้งอีกรอบตอนมีลิงก์ แล้วพิมพ์ดูว่าขึ้นไหม
  esp_bredr_tx_power_set(ESP_PWR_LVL_P9, ESP_PWR_LVL_P9);
  esp_power_level_t txMin, txMax;
  esp_bredr_tx_power_get(&txMin, &txMax);
  Serial.printf("BT TX power (connected): level min %d max %d (7 = +9dBm)\n", (int)txMin, (int)txMax);

  screen = SCREEN_PLAYER;
  reconnecting = false;
  linkRssiValid = false;
  if (!everConnected) {
    everConnected = true;
    view = VIEW_NOW;
    historyLen = 0;
    playSong(0);
    Serial.println("CONNECTED - เริ่มเล่นเพลงแรก");
  } else {
    paused = false; // ต่อกลับหลังหลุด -> เล่นต่อจากจุดเดิม
    Serial.println("RECONNECTED - เล่นต่อ");
  }
  printHeap("connected");
}

void showRestarting() {
  if (displayReady) {
    if (!screenOn) setScreenOn(true);
    display.clearDisplay();
    display.setTextSize(1);
    display.setTextColor(SSD1306_WHITE);
    display.setCursor(0, 24);
    display.print("Restarting...");
    display.display();
  }
  delay(300);
}

/// กลับหน้า Home - Bluetooth/WiFi ปิดกลางทางให้สะอาดไม่ได้ จึงรีสตาร์ททั้งบอร์ด (~1 วิ)
void goHome() {
  Serial.println("กลับ Home");
  prefs.putUChar("next", 0);
  showRestarting();
  ESP.restart();
}

/// Change device: ลืมหูฟังตัวล่าสุด แล้วรีสตาร์ทเข้าโหมดเพลงตรงๆ (ข้าม Home) ไปหน้าเลือกอุปกรณ์
void restartToPick() {
  Serial.println("รีสตาร์ทเพื่อเลือกอุปกรณ์ใหม่");
  a2dp.clean_last_connection(); // ไม่งั้นบูตขึ้นมา auto-reconnect จะต่อกลับตัวเดิมทันที
  prefs.remove("name");
  prefs.putUChar("next", 1);
  showRestarting();
  ESP.restart();
}

/// ความยาวเพลงปัจจุบัน (วินาที) จาก bitrate - 0 = ยังไม่รู้ (ยังไม่ได้ถอด frame แรก)
uint32_t currentSongSeconds() {
  int br = songBitrate;
  if (br <= 0 || songRequestPending) return 0;
  return (uint32_t)((uint64_t)SONGS[currentSong].length * 8 / br);
}

/// < / > ในหน้าเล่นเพลง: กดสั้น (ปล่อยก่อน 0.4 วิ) = เพลงก่อน/ถัดไป, กดค้าง = กรอ
/// ค้างแรกๆ กรอ 1 วิ ทุก 0.1 วิ (เร็ว 10 เท่า), ค้างเกิน 2 วิ เร่งเป็น 5 วิ ทุก 0.1 วิ (เร็ว 50 เท่า)
/// ระหว่างค้างจอโชว์เวลาเป้าหมาย - กระโดดจริงตอนปล่อยปุ่ม
void handleSeekButtons() {
  if (btnNext.evShort) playNext(true);
  if (btnPrev.evShort) playPrev();

  bool holdNext = btnNext.down && btnNext.longFired;
  bool holdPrev = btnPrev.down && btnPrev.longFired;
  uint32_t total = currentSongSeconds();

  if ((holdNext || holdPrev) && total > 0) {
    if (!seeking) {
      seeking = true;
      seekTargetSec = framesPlayed / 44100;
      seekStartedAt = millis();
      lastSeekStep = 0;
    }
    if (millis() - lastSeekStep >= 100) {
      lastSeekStep = millis();
      int step = (millis() - seekStartedAt > 2000) ? 5 : 1;
      seekTargetSec += holdNext ? step : -step;
      if (seekTargetSec < 0) seekTargetSec = 0;
      if (seekTargetSec > (int)total - 1) seekTargetSec = (int)total - 1;
    }
  } else if (seeking) {
    seeking = false; // ปล่อยปุ่มแล้ว -> กระโดดจริง
    seekRequestSec = seekTargetSec;
  }
}

void openSongList() {
  songCursor = currentSong;
  if (songCursor < songScrollTop || songCursor >= songScrollTop + VISIBLE_ROWS) {
    songScrollTop = max(0, songCursor - VISIBLE_ROWS / 2);
  }
  view = VIEW_SONGS;
}

void handlePlayer() {
  if (btnBack.evLong) restartToPick();

  // จบเพลง -> เพลงถัดไปตามโหมด (ทำงานแม้เปิดเมนูอยู่)
  if (songFinished && !songRequestPending) playNext(false);

  switch (view) {
    case VIEW_NOW:
      if (btnOk.evShort) paused = !paused;     // OK สั้น (ปล่อยก่อน 1 วิ) = เล่น/หยุด
      if (btnOk.evLong) setScreenOn(false);    // OK ค้าง 1 วิ = ดับจอ เพลงเล่นต่อ
      handleSeekButtons();
      if (btnBack.evShort) { menuCursor = 0; view = VIEW_MENU; }
      break;

    case VIEW_MENU:
      if (btnNext.evPress) menuCursor = (menuCursor + 1) % MENU_COUNT;
      if (btnPrev.evPress) menuCursor = (menuCursor - 1 + MENU_COUNT) % MENU_COUNT;
      if (btnBack.evShort) view = VIEW_NOW;
      if (btnOk.evPress) {
        switch (menuCursor) {
          case 0: openSongList(); break;
          case 1: view = VIEW_VOLUME; break;
          case 2: playMode = (PlayMode)((playMode + 1) % 3); historyLen = 0; break; // กดซ้ำวนโหมด
          case 3: dispReturnToPlayer = true; dispCursor = 0; screen = SCREEN_DISPLAY_SET; break;
          case 4: view = VIEW_NOW; setScreenOn(false); break;
          case 5: restartToPick(); break;
          case 6: goHome(); break;
        }
      }
      break;

    case VIEW_SONGS:
      if (btnNext.evPress) songCursor = (songCursor + 1) % SONG_COUNT;
      if (btnPrev.evPress) songCursor = (songCursor - 1 + SONG_COUNT) % SONG_COUNT;
      if (songCursor < songScrollTop) songScrollTop = songCursor;
      if (songCursor >= songScrollTop + VISIBLE_ROWS) songScrollTop = songCursor - VISIBLE_ROWS + 1;
      if (btnOk.evPress) {
        if (songCursor != activeSong()) pushHistory(activeSong());
        playSong(songCursor);
        view = VIEW_NOW;
      }
      if (btnBack.evShort) view = VIEW_MENU;
      break;

    case VIEW_VOLUME:
      if (btnNext.evPress) volumePercent = min(100, volumePercent + 5);
      if (btnPrev.evPress) volumePercent = max(0, volumePercent - 5);
      if (btnOk.evPress || btnBack.evShort) view = VIEW_NOW;
      break;
  }
}

// ================================================================
/// เข้าโหมดเพลง: จอง buffer/ตัวถอด MP3 แล้วเปิด Bluetooth (ทำทีเดียว ออกจากโหมด = รีสตาร์ท)
void startMusicMode() {
  appMode = APP_MUSIC;
  screen = SCREEN_PICK;
  Serial.printf("Music mode - songs: %d\n", SONG_COUNT);
  for (int i = 0; i < SONG_COUNT; i++) {
    Serial.printf("  %d. %s (%u bytes)\n", i + 1, SONGS[i].title, (unsigned)SONGS[i].length);
  }
  if (SONG_COUNT == 0) {
    // songs.h ว่าง (เช่นลบ demo แล้วยังไม่ได้ใส่เพลง) - เดิม decoder ไปอ่าน SONGS[0] ที่ไม่มีอยู่แล้ว crash
    Serial.println("ไม่มีเพลงใน songs.h - ไม่เปิด Bluetooth");
    screen = SCREEN_NO_SONGS;
    return;
  }

  // จอง ring buffer ก่อนเปิด BT จะได้ได้ก้อน RAM ใหญ่ติดกัน
  ring = (Frame*)heap_caps_malloc(RING_FRAMES * sizeof(Frame), MALLOC_CAP_8BIT);
  if (ring == nullptr) {
    Serial.println("จอง ring buffer ไม่ได้ - RAM ไม่พอ");
    while (true) delay(1000);
  }
  mp3.setDataCallback(onPcm);
  if (!mp3.begin()) { // จองครั้งเดียวตรงนี้ ตอน heap ยังโล่ง - ห้ามเรียก begin()/end() อีกที่ไหนเลย
    Serial.println("จองตัวถอด MP3 ไม่ได้ - RAM ไม่พอ");
    while (true) delay(1000);
  }
  printHeap("after decoder");

  a2dp.set_ssid_callback(onDeviceFound);
  // ต่อกลับตัวล่าสุดเอง: ตอนเข้าโหมด (ตัวที่จำไว้ใน NVS) และตอนหลุดระหว่างใช้ - ลอง 5 รอบ
  // ไม่ติดแล้ว library จะกลับไป scan เอง รายชื่อบนหน้าเลือกอุปกรณ์จะขึ้นมาใหม่
  a2dp.set_auto_reconnect(true, 5);
  a2dp.set_data_callback_in_frames(getFrames);
  a2dp.start();
  printHeap("after BT start");

  // กำลังส่ง BR/EDR สูงสุดของ ESP32 (+9 dBm) - ค่าเริ่มต้นอาจต่ำกว่านี้ ระยะจะสั้น
  esp_err_t txErr = esp_bredr_tx_power_set(ESP_PWR_LVL_P9, ESP_PWR_LVL_P9);
  esp_power_level_t txMin, txMax;
  esp_bredr_tx_power_get(&txMin, &txMax);
  Serial.printf("BT TX power: set %s, level min %d max %d (7 = +9dBm)\n",
                txErr == ESP_OK ? "OK" : "FAILED", (int)txMin, (int)txMax);

  String lastName = prefs.getString("name", "");
  esp_bd_addr_t* last = a2dp.get_last_peer_address();
  bool hasLast = false;
  for (int i = 0; i < 6; i++) if ((*last)[i] != 0) hasLast = true;
  if (hasLast) {
    // มีหูฟังที่เคยต่อ -> library กำลังต่อกลับให้เอง ไปหน้า Reconnecting รอ
    strncpy(chosenName, lastName.c_str(), sizeof(chosenName) - 1);
    memcpy(chosenAddr, *last, 6);
    reconnecting = true;
    connectStartedAt = millis();
    screen = SCREEN_CONNECTING;
    Serial.printf("ต่อกลับหูฟังตัวล่าสุด: %s\n", chosenName[0] ? chosenName : "(ไม่รู้ชื่อ)");
  }

  // decoder อยู่ core 1 (ฝั่งเดียวกับ loop) - BT stack อยู่ core 0
  xTaskCreatePinnedToCore(decoderTask, "mp3", 8192, nullptr, 2, nullptr, 1);
}

void setup() {
  Serial.begin(115200);
  delay(300);
  Serial.println();
  Serial.println("=== BtMusicPlayer ===");
  Serial.printf("Sketch: %u bytes, free for sketch: %u bytes\n", ESP.getSketchSize(), ESP.getFreeSketchSpace());
  printHeap("boot");

  pinMode(BTN_PREV_PIN, INPUT_PULLUP);
  pinMode(BTN_NEXT_PIN, INPUT_PULLUP);
  pinMode(BTN_BACK_PIN, INPUT_PULLUP);
  pinMode(SW_OK_PIN, INPUT);

  prefs.begin("btmusic", false);
  loadDisplaySettings();

  Wire.begin();
  displayReady = display.begin(SSD1306_SWITCHCAPVCC, OLED_I2C_ADDRESS);
  if (!displayReady) Serial.println("OLED ไม่ตอบ - ดูผลทาง Serial อย่างเดียว");
  applyBrightness();
  lastActivity = millis();

  // "next" = หน้าที่จะไปหลังรีสตาร์ท (Change device ตั้งเป็น 1 = เข้าโหมดเพลงเลย) ใช้ครั้งเดียวแล้วล้าง
  uint8_t next = prefs.getUChar("next", 0);
  if (next != 0) prefs.remove("next");
  if (next == 1) startMusicMode();
  else screen = SCREEN_HOME; // ปกติ: เปิดเครื่องมาหน้า Home ยังไม่เปิด Bluetooth / ESP-NOW
  drawScreen();
}

void loop() {
  static unsigned long lastDraw = 0;

  btnPrev.update(400); // กดค้าง 0.4 วิ = เริ่มกรอ
  btnNext.update(400);
  btnBack.update(1000);
  btnOk.update(1000);

  // จอดับแล้วกดปุ่ม = แค่ปลุกจอ (ปุ่มนั้นไม่ทำคำสั่ง) / ไม่ได้แตะนานเกิน = ดับจอ (ไม่ดับระหว่างกรอเพลง)
  handleScreenPower(seeking);

  bool connected = (appMode == APP_MUSIC) && a2dp.is_connected();
  switch (screen) {
    case SCREEN_HOME:
      moveCursor(homeCursor, HOME_COUNT);
      if (btnOk.evPress) {
        if (homeCursor == 0) startMusicMode();
        else if (homeCursor == 1) startLampMode();
        else { dispReturnToPlayer = false; dispCursor = 0; screen = SCREEN_DISPLAY_SET; }
      }
      break;
    case SCREEN_DISPLAY_SET:
      if (handleDisplaySettings()) {
        if (dispReturnToPlayer) { screen = SCREEN_PLAYER; view = VIEW_MENU; }
        else screen = SCREEN_HOME;
      }
      break;
    case SCREEN_LAMP:
      handleLamp();
      break;
    case SCREEN_NO_SONGS:
      if (btnBack.evShort || btnOk.evPress) goHome();
      break;
    case SCREEN_PICK:
      if (connected) { onConnected(); break; } // library ต่อกลับตัวเก่าได้เองระหว่างอยู่หน้านี้
      handlePick();
      break;
    case SCREEN_CONNECTING:
      if (connected) {
        onConnected();
      } else if (reconnecting && millis() - connectStartedAt > 45000) {
        // ต่อกลับเองไม่สำเร็จ (library ลองครบแล้วกลับไป scan) -> ไปหน้าเลือกอุปกรณ์ให้เลือกเอง
        reconnecting = false;
        screen = SCREEN_PICK;
        Serial.println("ต่อกลับไม่ได้ - กลับไปหน้าเลือกอุปกรณ์");
      } else if (btnBack.evPress) {
        clearChoice();
        reconnecting = false;
        screen = SCREEN_PICK;
      }
      break;
    case SCREEN_PLAYER:
      if (!connected) {
        // หลุด: หยุดเพลงไว้ตรงนั้น แล้วรอ library ต่อกลับเอง (auto-reconnect) - ไม่ต้องรีสตาร์ท
        paused = true;
        seeking = false;
        linkRssiValid = false;
        reconnecting = true;
        connectStartedAt = millis();
        screen = SCREEN_CONNECTING;
        Serial.println("DISCONNECTED - กำลังต่อกลับเอง");
        break;
      }
      handlePlayer();
      break;
  }

  // ระหว่างตั้งค่าจอจากเมนูเพลง: หูฟังหลุดก็ต้องหยุดเพลงไว้เหมือนกัน (ปกติทำใน case SCREEN_PLAYER)
  if (appMode == APP_MUSIC && screen == SCREEN_DISPLAY_SET) {
    if (!connected && everConnected) paused = true;
    if (songFinished && !songRequestPending) playNext(false); // เพลงจบระหว่างตั้งค่า -> ไปเพลงถัดไปตามปกติ
  }

  if (appMode == APP_MUSIC) musicHousekeeping(connected);

  if (millis() - lastDraw > 100) {
    lastDraw = millis();
    drawScreen();
  }
  delay(10);
}

/// งานเบื้องหลังของโหมดเพลง: อ่าน RSSI, พิมพ์อุปกรณ์ที่เจอ, รายงานสถานะทาง Serial
void musicHousekeeping(bool connected) {
  static unsigned long lastReport = 0;

  // อ่านความแรงสัญญาณทุก 1 วิ ขณะต่ออยู่ (ผลมาทาง GAP callback ของ MusicA2DPSource)
  static unsigned long lastRssiRead = 0;
  if (connected && millis() - lastRssiRead > 1000) {
    lastRssiRead = millis();
    esp_bt_gap_read_rssi_delta(chosenAddr);
  }

  // พิมพ์อุปกรณ์ที่เพิ่งเจอ (เผื่อจอมีปัญหา จะได้เห็นทาง Serial ด้วย)
  static int lastPrintedCount = 0;
  int count = deviceCount;
  for (int i = lastPrintedCount; i < count; i++) {
    Serial.printf("found: %s (%d dBm)\n", devices[i].name, devices[i].rssi);
  }
  lastPrintedCount = count;

  // สถานะทุก 5 วิ ทุกหน้า - ถ้าบรรทัดนี้หยุดขึ้น แปลว่าค้างจริง
  if (millis() - lastReport > 5000) {
    lastReport = millis();
    if (screen == SCREEN_PLAYER) {
      Serial.printf("song %d %s | %u/%u frames in ring | %dHz %dch %dbps | rssi delta %s%d | ",
                    currentSong + 1, paused ? "paused" : "playing", (unsigned)ringUsed(),
                    (unsigned)RING_FRAMES, songSampleRate, songChannels, songBitrate,
                    linkRssiValid ? "" : "?", (int)linkRssiDelta);
    } else {
      Serial.printf("%s | devices: %d | ring %u/%u | ",
                    screen == SCREEN_PICK ? "scanning" : (reconnecting ? "reconnecting" : "connecting"), count,
                    (unsigned)ringUsed(), (unsigned)RING_FRAMES);
    }
    printHeap("tick");
  }
}
