/*
  BtMusicPlayer - เล่นเพลง MP3 ที่ฝังไว้ใน flash ออกหูฟัง Bluetooth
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
    OK = เล่น/หยุด   < / > = เพลงก่อน/ถัดไป
    BACK สั้น = เข้าโหมดปรับเสียง (ในโหมดนี้ < / > = เบา/ดัง, BACK หรือ OK = ออก)
    BACK ค้าง 1 วิ = รีสตาร์ทกลับไปเลือกอุปกรณ์ใหม่
*/

#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include "BluetoothA2DPSource.h"
#include "MP3DecoderHelix.h"
#include <esp_heap_caps.h>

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

  void update(unsigned long longMs) {
    evPress = evShort = evLong = false;
    bool now = digitalRead(pin) == LOW; // active-LOW เหมือน RemoteLockKnob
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
const uint32_t RING_FRAMES = 8192;   // 8192 x 4 bytes = 32KB = ~186ms ของเสียง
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
BluetoothA2DPSource a2dp;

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

enum Screen { SCREEN_PICK, SCREEN_CONNECTING, SCREEN_PLAYER };
Screen screen = SCREEN_PICK;
int pickCursor = 0;
int pickScrollTop = 0;
const int VISIBLE_ROWS = 5;
unsigned long connectStartedAt = 0;
bool volumeMode = false;
unsigned long volumeShownUntil = 0;

/// libhelix เรียกทุกครั้งที่ถอดได้ 1 MP3 frame (mono 1152 / stereo 2304 samples)
/// รันใน decoderTask - ใส่ลง ring buffer (decoderTask เช็คที่ว่างก่อนป้อนแล้ว จึงไม่ควรล้น)
void onPcm(MP3FrameInfo& info, short* pcm, size_t len, void* ref) {
  if (skipPcmFrames > 0) {
    skipPcmFrames = skipPcmFrames - 1;
    return;
  }
  songSampleRate = info.samprate;
  songChannels = info.nChans;
  if (info.bitrate > 0) songBitrate = info.bitrate;
  int ch = info.nChans > 0 ? info.nChans : 1;
  size_t frames = len / ch;
  for (size_t i = 0; i < frames; i++) {
    if (ringFree() == 0) break; // กันพลาด - ทิ้งส่วนเกินดีกว่าเขียนทับ
    Frame& f = ring[ringHead % RING_FRAMES];
    if (ch == 1) {
      f.channel1 = pcm[i];
      f.channel2 = pcm[i];
    } else {
      f.channel1 = pcm[i * 2];
      f.channel2 = pcm[i * 2 + 1];
    }
    ringHead = ringHead + 1;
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
void decoderTask(void* arg) {
  const size_t CHUNK = 256;          // 256 bytes ที่ 64kbps = ~32ms เสียง
  const uint32_t NEED_FREE = 1152 * 3; // เผื่อ 1 ก้อนถอดได้ถึง ~2-3 MP3 frame
  while (true) {
    if (songRequestPending) {
      // เปลี่ยนเพลง: ขอให้ฝั่ง A2DP ทิ้งของค้าง แล้วรอจนทิ้งเสร็จ (ถ้ายังไม่ต่อหูฟัง ทิ้งเองเลย)
      // รอไม่เกิน 300ms - ถ้าหูฟังหลุดกลางทาง callback จะไม่ถูกเรียกอีก ห้ามรอค้างตลอดไป
      flushRequested = a2dp.is_connected();
      for (int waited = 0; flushRequested && waited < 300; waited += 2) vTaskDelay(pdMS_TO_TICKS(2));
      flushRequested = false;
      ringTail = ringHead;
      mp3.restartStream();
      skipPcmFrames = 2;
      currentSong = requestedSong;
      songPos = 0;
      framesPlayed = 0;
      songBitrate = 0;
      songFinished = false;
      songRequestPending = false;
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
  requestedSong = (index % SONG_COUNT + SONG_COUNT) % SONG_COUNT;
  songRequestPending = true;
  paused = false;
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
  display.println("Connecting...");
  display.drawFastHLine(0, 10, 128, SSD1306_WHITE);
  display.setCursor(0, 16);
  printClipped(chosenName, 21);
  display.setCursor(0, 32);
  display.printf("%lus", (millis() - connectStartedAt) / 1000);
  display.setCursor(0, 56);
  display.print("BACK = cancel");
}

void drawPlayIcon(int x, int y) {
  if (paused) {
    display.fillRect(x, y, 3, 8, SSD1306_WHITE);
    display.fillRect(x + 5, y, 3, 8, SSD1306_WHITE);
  } else {
    display.fillTriangle(x, y, x, y + 7, x + 7, y + 4, SSD1306_WHITE);
  }
}

void drawPlayerScreen() {
  int song = currentSong;

  // บรรทัดบน: เลขเพลง + ชื่ออุปกรณ์
  display.setCursor(0, 0);
  display.printf("%d/%d", song + 1, SONG_COUNT);
  display.setCursor(36, 0);
  printClipped(chosenName, 15);
  display.drawFastHLine(0, 10, 128, SSD1306_WHITE);

  // ชื่อเพลง (ตัวใหญ่ถ้าสั้น, เลื่อนถ้ายาว)
  display.setCursor(0, 15);
  printMarquee(SONGS[song].title, 21);

  // เวลา + แถบความคืบหน้า
  uint32_t elapsed = framesPlayed / 44100;
  uint32_t total = 0;
  int br = songBitrate;
  if (br > 0) total = (uint32_t)((uint64_t)SONGS[song].length * 8 / br);
  int barW = 0;
  if (total > 0) barW = (int)min<uint32_t>(124, elapsed * 124 / total);
  display.drawRect(0, 30, 128, 6, SSD1306_WHITE);
  display.fillRect(2, 32, barW, 2, SSD1306_WHITE);

  drawPlayIcon(0, 41);
  display.setCursor(14, 41);
  printTime(elapsed);
  display.print(" / ");
  if (total > 0) printTime(total); else display.print("--:--");

  // แจ้งเตือนถ้า sample rate ไม่ใช่ 44.1kHz (A2DP ต้องการ 44.1k - เพลงจะเร็ว/ช้าผิด)
  int sr = songSampleRate;
  display.setCursor(0, 56);
  if (sr != 0 && sr != 44100) {
    display.printf("! %dHz need 44100", sr);
  } else if (volumeMode || millis() < volumeShownUntil) {
    display.print(volumeMode ? "VOL < > " : "VOL     ");
    display.drawRect(48, 56, 80, 7, SSD1306_WHITE);
    display.fillRect(50, 58, volumePercent * 76 / 100, 3, SSD1306_WHITE);
  } else {
    display.print("BACK: vol  hold: dev");
  }
}

void drawScreen() {
  if (!displayReady) return;
  display.clearDisplay();
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);
  switch (screen) {
    case SCREEN_PICK: drawPickScreen(); break;
    case SCREEN_CONNECTING: drawConnectingScreen(); break;
    case SCREEN_PLAYER: drawPlayerScreen(); break;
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

void restartToPick() {
  Serial.println("รีสตาร์ทเพื่อเลือกอุปกรณ์ใหม่");
  if (displayReady) {
    display.clearDisplay();
    display.setCursor(0, 24);
    display.print("Restarting...");
    display.display();
  }
  delay(300);
  ESP.restart(); // ทางที่ชัวร์สุด - library ไม่การันตีว่าจะ scan ต่อเองหลัง disconnect
}

void handlePlayer() {
  if (btnBack.evLong) restartToPick();

  if (volumeMode) {
    if (btnNext.evPress) volumePercent = min(100, volumePercent + 10);
    if (btnPrev.evPress) volumePercent = max(0, volumePercent - 10);
    if (btnBack.evShort || btnOk.evPress) {
      volumeMode = false;
      volumeShownUntil = millis() + 1500;
    }
    return;
  }

  if (btnOk.evPress) paused = !paused;
  if (btnNext.evPress) playSong(currentSong + 1);
  if (btnPrev.evPress) {
    // เล่นเกิน 3 วิแล้ว = กลับไปต้นเพลงเดิม (เหมือนเครื่องเล่นทั่วไป), ไม่งั้นไปเพลงก่อนหน้า
    if (framesPlayed > 44100 * 3) playSong(currentSong);
    else playSong(currentSong - 1);
  }
  if (btnBack.evShort) volumeMode = true;

  if (songFinished && !songRequestPending) playSong(currentSong + 1); // จบเพลง -> เพลงถัดไป (วนลูป)
}

// ================================================================
void setup() {
  Serial.begin(115200);
  delay(300);
  Serial.println();
  Serial.println("=== BtMusicPlayer ===");
  Serial.printf("Songs: %d\n", SONG_COUNT);
  for (int i = 0; i < SONG_COUNT; i++) {
    Serial.printf("  %d. %s (%u bytes)\n", i + 1, SONGS[i].title, (unsigned)SONGS[i].length);
  }
  Serial.printf("Sketch: %u bytes, free for sketch: %u bytes\n", ESP.getSketchSize(), ESP.getFreeSketchSpace());
  printHeap("boot");

  pinMode(BTN_PREV_PIN, INPUT_PULLUP);
  pinMode(BTN_NEXT_PIN, INPUT_PULLUP);
  pinMode(BTN_BACK_PIN, INPUT_PULLUP);
  pinMode(SW_OK_PIN, INPUT);

  Wire.begin();
  displayReady = display.begin(SSD1306_SWITCHCAPVCC, OLED_I2C_ADDRESS);
  if (!displayReady) Serial.println("OLED ไม่ตอบ - ดูผลทาง Serial อย่างเดียว");
  drawScreen();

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
  a2dp.set_auto_reconnect(false);
  a2dp.set_data_callback_in_frames(getFrames);
  a2dp.start();
  printHeap("after BT start");

  // decoder อยู่ core 1 (ฝั่งเดียวกับ loop) - BT stack อยู่ core 0
  xTaskCreatePinnedToCore(decoderTask, "mp3", 8192, nullptr, 2, nullptr, 1);
}

void loop() {
  static unsigned long lastDraw = 0;
  static unsigned long lastReport = 0;

  btnPrev.update(1000);
  btnNext.update(1000);
  btnBack.update(1000);
  btnOk.update(1000);

  bool connected = a2dp.is_connected();
  switch (screen) {
    case SCREEN_PICK:
      handlePick();
      break;
    case SCREEN_CONNECTING:
      if (connected) {
        screen = SCREEN_PLAYER;
        playSong(0);
        Serial.println("CONNECTED - เริ่มเล่นเพลงแรก");
        printHeap("connected");
      } else if (btnBack.evPress) {
        clearChoice();
        screen = SCREEN_PICK;
      }
      break;
    case SCREEN_PLAYER:
      if (!connected) {
        clearChoice();
        paused = true;
        screen = SCREEN_PICK;
        Serial.println("DISCONNECTED");
        break;
      }
      handlePlayer();
      break;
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
      Serial.printf("song %d %s | %u/%u frames in ring | %dHz %dch %dbps | ",
                    currentSong + 1, paused ? "paused" : "playing", (unsigned)ringUsed(),
                    (unsigned)RING_FRAMES, songSampleRate, songChannels, songBitrate);
    } else {
      Serial.printf("%s | devices: %d | ring %u/%u | ",
                    screen == SCREEN_PICK ? "scanning" : "connecting", count,
                    (unsigned)ringUsed(), (unsigned)RING_FRAMES);
    }
    printHeap("tick");
  }

  if (millis() - lastDraw > 100) {
    lastDraw = millis();
    drawScreen();
  }
  delay(10);
}
