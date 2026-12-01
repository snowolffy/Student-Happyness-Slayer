// โหมด Lamp: รีโมทเปิด/ปิดไฟ RfidLamp (ESP8266) ผ่าน ESP-NOW
// include จาก BtMusicPlayer.ino หลัง display_power.h
//
// ไฟต่อ WiFi บ้านไว้ (ใช้ OTA) วิทยุของไฟจึงอยู่ channel เดียวกับเราเตอร์ - ESP-NOW คุยกันได้เฉพาะ channel
// เดียวกัน รีโมทจึงไล่ส่ง PING แบบ broadcast ทีละ channel (ลองตัวที่จำไว้ก่อน) จนไฟตอบ แล้วจำ channel/MAC ไว้
// ไม่ต้องใส่ชื่อ/รหัส WiFi ในรีโมท และถ้าเราเตอร์ย้าย channel ก็หาเจอใหม่เอง

#pragma once
#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include "lamp_protocol.h"

#if __has_include("secrets.h")
#include "secrets.h"
const bool LAMP_SECRET_MISSING = false;
#else
// ไม่มี secrets.h -> ใช้รหัสตัวอย่าง (ต้องตรงกับฝั่งไฟถึงจะคุยกันได้) และจอขึ้นเตือน
const char* LAMP_SECRET = "ChangeMe16Chars!";
const bool LAMP_SECRET_MISSING = true;
#endif

enum LampView { LAMP_SEARCH, LAMP_READY, LAMP_LOST, LAMP_ERROR };
LampView lampView = LAMP_SEARCH;

const uint8_t LAMP_BROADCAST[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
uint8_t lampMac[6];
int lampChannel = 1;
int savedLampChannel = 0;
int lampState = -1; // -1 = ยังไม่รู้, 0 ปิด, 1 เปิด

// ข้อความตอบจากไฟ - callback รันใน WiFi task เลยแค่เก็บไว้ ให้ loop() จัดการ
volatile bool lampReplyPending = false;
volatile uint8_t lampReplyState = 0;
uint8_t lampReplySrc[6];

// คำสั่งที่รอคำตอบ (ON/OFF ส่งซ้ำได้ปลอดภัย ผลเหมือนเดิม)
bool lampWaiting = false;
uint8_t lampLastCmd = 0;
int lampRetries = 0;
unsigned long lampSentAt = 0;
unsigned long lampPollAt = 0;

// การค้นหา
int lampChannelOrder[14];
int lampChannelCount = 0;
int lampSearchIdx = 0;
int lampSearchRounds = 0;
unsigned long lampSearchStepAt = 0;

void onLampRecv(const esp_now_recv_info_t* info, const uint8_t* data, int len) {
  if (!lampMsgValid(data, len, LAMP_SECRET)) return;
  const LampMsg* m = (const LampMsg*)data;
  if (m->cmd != LAMP_STATE) return;
  memcpy(lampReplySrc, info->src_addr, 6);
  lampReplyState = m->state;
  lampReplyPending = true;
}

void lampAddPeer(const uint8_t* mac) {
  if (esp_now_is_peer_exist(mac)) esp_now_del_peer(mac);
  esp_now_peer_info_t peer = {};
  memcpy(peer.peer_addr, mac, 6);
  peer.channel = 0; // 0 = channel ปัจจุบันของวิทยุ (ที่ตั้งด้วย esp_wifi_set_channel)
  peer.ifidx = WIFI_IF_STA;
  peer.encrypt = false;
  esp_now_add_peer(&peer);
}

void lampSend(const uint8_t* mac, uint8_t cmd) {
  LampMsg m;
  lampMsgInit(m, LAMP_SECRET, cmd, 0);
  esp_now_send(mac, (const uint8_t*)&m, sizeof(m));
}

void startLampSearch() {
  // ลอง channel ที่เจอครั้งก่อนก่อน แล้วค่อยไล่ 1-13
  lampChannelCount = 0;
  if (savedLampChannel >= 1 && savedLampChannel <= 13) lampChannelOrder[lampChannelCount++] = savedLampChannel;
  for (int ch = 1; ch <= 13; ch++) {
    if (ch != savedLampChannel) lampChannelOrder[lampChannelCount++] = ch;
  }
  lampSearchIdx = 0;
  lampSearchRounds = 0;
  lampSearchStepAt = 0;
  lampWaiting = false;
  lampView = LAMP_SEARCH;
}

/// สั่งไฟ แล้วรอคำตอบ (ไม่ตอบใน 0.4 วิ ส่งซ้ำได้อีก 2 ครั้ง)
void lampCommand(uint8_t cmd) {
  lampLastCmd = cmd;
  lampRetries = 0;
  lampWaiting = true;
  lampSentAt = millis();
  lampSend(lampMac, cmd);
}

void startLampMode() {
  appMode = APP_LAMP;
  screen = SCREEN_LAMP;
  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  esp_wifi_set_ps(WIFI_PS_NONE); // ไม่ให้วิทยุงีบ จะได้ไม่พลาดข้อความตอบจากไฟ
  Serial.printf("Lamp mode - MAC ของรีโมทนี้: %s (ใส่ใน REMOTE_MAC ของไฟถ้าจะให้รับเฉพาะรีโมทนี้)\n",
                WiFi.macAddress().c_str());
  if (esp_now_init() != ESP_OK) {
    Serial.println("esp_now_init ไม่สำเร็จ");
    lampView = LAMP_ERROR;
    return;
  }
  esp_now_register_recv_cb(onLampRecv);
  lampAddPeer(LAMP_BROADCAST);
  savedLampChannel = prefs.getUChar("lampch", 0);
  if (LAMP_SECRET_MISSING) Serial.println("⚠️ ไม่มี secrets.h - ใช้รหัสตัวอย่าง");
  startLampSearch();
}

void handleLamp() {
  if (lampReplyPending) {
    lampReplyPending = false;
    lampState = lampReplyState;
    lampWaiting = false;
    lampPollAt = millis();
    if (lampView != LAMP_READY) {
      memcpy(lampMac, lampReplySrc, 6);
      lampAddPeer(lampMac);
      lampView = LAMP_READY;
      if (lampChannel != savedLampChannel) {
        prefs.putUChar("lampch", lampChannel);
        savedLampChannel = lampChannel;
      }
      Serial.printf("เจอไฟที่ channel %d - ไฟ%s\n", lampChannel, lampState ? "เปิด" : "ปิด");
    }
  }

  if (btnBack.evShort) goHome();
  if (btnOk.evLong) setScreenOn(false); // OK ค้าง = ดับจอ

  switch (lampView) {
    case LAMP_SEARCH:
      if (millis() - lampSearchStepAt >= 120) {
        lampSearchStepAt = millis();
        if (lampSearchIdx >= lampChannelCount) {
          lampSearchIdx = 0;
          if (++lampSearchRounds >= 3) { // ไล่ครบ 3 รอบ (~5 วิ) ไม่เจอ
            lampView = LAMP_LOST;
            break;
          }
        }
        lampChannel = lampChannelOrder[lampSearchIdx++];
        esp_wifi_set_channel(lampChannel, WIFI_SECOND_CHAN_NONE);
        lampSend(LAMP_BROADCAST, LAMP_PING);
      }
      break;

    case LAMP_READY:
      // OK สั้น = สลับ: ส่ง ON/OFF ตามสถานะที่รู้ (ไม่ใช้ TOGGLE เพราะส่งซ้ำแล้วจะสลับ 2 รอบ)
      if (btnOk.evShort) lampCommand(lampState == 1 ? LAMP_OFF : LAMP_ON);
      if (btnPrev.evPress) lampCommand(LAMP_OFF);
      if (btnNext.evPress) lampCommand(LAMP_ON);
      if (lampWaiting && millis() - lampSentAt > 400) {
        if (lampRetries < 2) {
          lampRetries++;
          lampSentAt = millis();
          lampSend(lampMac, lampLastCmd);
        } else {
          Serial.println("ไฟไม่ตอบ - ค้นหาใหม่ (เราเตอร์อาจย้าย channel)");
          startLampSearch();
        }
      }
      // ถามสถานะทุก 5 วิ เผื่อมีคนแตะบัตรตอนสัญญาณหลุด (ปกติไฟแจ้งมาเองอยู่แล้ว)
      if (!lampWaiting && millis() - lampPollAt > 5000) {
        lampPollAt = millis();
        lampCommand(LAMP_GET);
      }
      break;

    case LAMP_LOST:
    case LAMP_ERROR:
      if (btnOk.evShort && lampView == LAMP_LOST) startLampSearch();
      break;
  }
}

void drawBulb(int cx, int cy, bool on) {
  if (on) {
    display.fillCircle(cx, cy, 11, SSD1306_WHITE);
    for (int a = 0; a < 8; a++) { // รัศมีแสง
      float r = a * PI / 4;
      display.drawLine(cx + cos(r) * 14, cy + sin(r) * 14, cx + cos(r) * 18, cy + sin(r) * 18, SSD1306_WHITE);
    }
  } else {
    display.drawCircle(cx, cy, 11, SSD1306_WHITE);
  }
  display.fillRect(cx - 5, cy + 12, 11, 4, SSD1306_WHITE); // ขั้วหลอด
}

void drawLampScreen() {
  drawHeader("Lamp");
  if (LAMP_SECRET_MISSING) {
    display.setCursor(64, 0);
    display.print("no secrets");
  }
  switch (lampView) {
    case LAMP_SEARCH:
      display.setCursor(0, 20);
      display.println("Searching lamp...");
      display.printf("channel %d\n", lampChannel);
      display.setCursor(0, 56);
      display.print("BACK: home");
      break;
    case LAMP_LOST:
      display.setCursor(0, 18);
      display.println("Lamp not found");
      display.println("is it powered and");
      display.println("on home WiFi?");
      display.setCursor(0, 56);
      display.print("OK: retry BACK: home");
      break;
    case LAMP_ERROR:
      display.setCursor(0, 24);
      display.println("ESP-NOW init failed");
      display.setCursor(0, 56);
      display.print("BACK: home");
      break;
    case LAMP_READY:
      drawBulb(28, 32, lampState == 1);
      display.setTextSize(2);
      display.setCursor(64, 24);
      if (lampWaiting && lampLastCmd != LAMP_GET) display.print("...");
      else display.print(lampState == 1 ? "ON" : (lampState == 0 ? "OFF" : "?"));
      display.setTextSize(1);
      display.setCursor(0, 56);
      display.print("OK:switch <off >on");
      break;
  }
}
