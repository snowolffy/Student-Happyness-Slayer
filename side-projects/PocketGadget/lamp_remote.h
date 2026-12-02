// รีโมทไฟ RfidLamp (ESP8266) ผ่าน ESP-NOW - เรียก runLampRemote() จาก Home
// แบบ blocking loop เหมือนเกมอื่นๆ ในโปรเจกต์ (BACK = ออก) เปิดวิทยุตอนเข้า ปิดตอนออก (ประหยัดไฟ)
//
// ไฟต่อ WiFi บ้านไว้ (ใช้ OTA) วิทยุของไฟจึงอยู่ channel เดียวกับเราเตอร์ - ESP-NOW คุยกันได้เฉพาะ channel
// เดียวกัน รีโมทจึงไล่ส่ง PING แบบ broadcast ทีละ channel (ลองตัวที่จำไว้ก่อน) จนไฟตอบ แล้วจำ channel ไว้
// ไม่ต้องใส่ชื่อ/รหัส WiFi ในรีโมท และถ้าเราเตอร์ย้าย channel ก็หาเจอใหม่เอง
//
// พอร์ตมาจาก BtMusicPlayer/lamp_remote.h (state machine เดิม) เปลี่ยนเป็น blocking loop + Button API เดิม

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

enum LampView { LAMP_SEARCH, LAMP_READY, LAMP_LOST };

const uint8_t LAMP_BROADCAST[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

// ข้อความตอบจากไฟ - callback รันใน WiFi task เลยแค่เก็บไว้ ให้ลูปหลักจัดการ
volatile bool lampReplyPending = false;
volatile uint8_t lampReplyState = 0;
uint8_t lampReplySrc[6];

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

void drawLampScreen(LampView view, int channel, int state, bool waiting) {
  if (!displayReady) return;
  display.clearDisplay();
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);
  display.setCursor(0, 0);
  display.print("Lamp");
  if (LAMP_SECRET_MISSING) {
    display.setCursor(64, 0);
    display.print("no secrets");
  }
  display.drawFastHLine(0, 10, 128, SSD1306_WHITE);
  switch (view) {
    case LAMP_SEARCH:
      display.setCursor(0, 20);
      display.println("Searching lamp...");
      display.printf("channel %d\n", channel);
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
    case LAMP_READY:
      drawBulb(28, 32, state == 1);
      display.setTextSize(2);
      display.setCursor(64, 24);
      if (waiting) display.print("...");
      else display.print(state == 1 ? "ON" : (state == 0 ? "OFF" : "?"));
      display.setTextSize(1);
      display.setCursor(0, 56);
      display.print("OK:switch <off >on");
      break;
  }
  display.display();
}

void runLampRemote() {
  Serial.println("[Lamp] เข้าโหมด Lamp");
  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  esp_wifi_set_ps(WIFI_PS_NONE); // ไม่ให้วิทยุงีบ จะได้ไม่พลาดข้อความตอบจากไฟ
  Serial.printf("[Lamp] MAC ของรีโมทนี้: %s (ใส่ใน REMOTE_MAC ของไฟถ้าจะให้รับเฉพาะรีโมทนี้)\n",
                WiFi.macAddress().c_str());
  if (LAMP_SECRET_MISSING) Serial.println("[Lamp] ไม่มี secrets.h - ใช้รหัสตัวอย่าง");
  if (esp_now_init() != ESP_OK) {
    Serial.println("[Lamp] esp_now_init ไม่สำเร็จ");
    showDisplayMessage("Lamp", "ESP-NOW init failed");
    delay(1500);
    WiFi.mode(WIFI_OFF);
    return;
  }
  esp_now_register_recv_cb(onLampRecv);
  lampAddPeer(LAMP_BROADCAST);
  lampReplyPending = false;

  int savedChannel = gadgetPrefs.getUChar("lampch", 0);
  uint8_t lampMac[6] = {0};
  int lampState = -1; // -1 = ยังไม่รู้, 0 ปิด, 1 เปิด
  int channel = 1;
  LampView view = LAMP_SEARCH;

  // การค้นหา: ลอง channel ที่เจอครั้งก่อนก่อน แล้วค่อยไล่ 1-13 รอบละ ~1.7 วิ สูงสุด 3 รอบ
  int order[14];
  int orderCount = 0;
  int searchIdx = 0, searchRounds = 0;
  unsigned long searchStepAt = 0;

  // คำสั่งที่รอคำตอบ (ON/OFF ส่งซ้ำได้ปลอดภัย ผลเหมือนเดิม - ไม่ใช้ TOGGLE เพราะส่งซ้ำแล้วสลับ 2 รอบ)
  bool waiting = false;
  uint8_t lastCmd = 0;
  int retries = 0;
  unsigned long sentAt = 0, pollAt = 0, drawAt = 0;

  auto startSearch = [&]() {
    orderCount = 0;
    if (savedChannel >= 1 && savedChannel <= 13) order[orderCount++] = savedChannel;
    for (int ch = 1; ch <= 13; ch++) if (ch != savedChannel) order[orderCount++] = ch;
    searchIdx = 0;
    searchRounds = 0;
    searchStepAt = 0;
    waiting = false;
    view = LAMP_SEARCH;
  };
  auto command = [&](uint8_t cmd) {
    lastCmd = cmd;
    retries = 0;
    waiting = true;
    sentAt = millis();
    lampSend(lampMac, cmd);
  };

  startSearch();
  waitButtonsReleased();

  while (true) {
    if (lampReplyPending) {
      lampReplyPending = false;
      lampState = lampReplyState;
      waiting = false;
      pollAt = millis();
      if (view != LAMP_READY) {
        memcpy(lampMac, lampReplySrc, 6);
        lampAddPeer(lampMac);
        view = LAMP_READY;
        if (channel != savedChannel) {
          gadgetPrefs.putUChar("lampch", channel);
          savedChannel = channel;
        }
        Serial.printf("[Lamp] เจอไฟที่ channel %d - ไฟ%s\n", channel, lampState ? "เปิด" : "ปิด");
      }
    }

    if (btnBack.consumeJustPressed()) break;

    if (view == LAMP_SEARCH) {
      if (millis() - searchStepAt >= 120) {
        searchStepAt = millis();
        if (searchIdx >= orderCount) {
          searchIdx = 0;
          if (++searchRounds >= 3) view = LAMP_LOST;
        }
        if (view == LAMP_SEARCH) {
          channel = order[searchIdx++];
          esp_wifi_set_channel(channel, WIFI_SECOND_CHAN_NONE);
          lampSend(LAMP_BROADCAST, LAMP_PING);
        }
      }
    } else if (view == LAMP_READY) {
      if (btnOk.consumeJustPressed()) { command(lampState == 1 ? LAMP_OFF : LAMP_ON); playBeep(20); }
      if (btnPrev.consumeJustPressed()) { command(LAMP_OFF); playBeep(20); }
      if (btnNext.consumeJustPressed()) { command(LAMP_ON); playBeep(20); }
      if (waiting && millis() - sentAt > 400) {
        if (retries < 2) {
          retries++;
          sentAt = millis();
          lampSend(lampMac, lastCmd);
        } else {
          Serial.println("[Lamp] ไฟไม่ตอบ - ค้นหาใหม่ (เราเตอร์อาจย้าย channel)");
          startSearch();
        }
      }
      // ถามสถานะทุก 5 วิ เผื่อมีคนแตะบัตรตอนสัญญาณหลุด (ปกติไฟแจ้งมาเองอยู่แล้ว)
      if (!waiting && millis() - pollAt > 5000) {
        pollAt = millis();
        command(LAMP_GET);
      }
    } else { // LAMP_LOST
      if (btnOk.consumeJustPressed()) startSearch();
    }

    if (millis() - drawAt > 100) {
      drawAt = millis();
      drawLampScreen(view, channel, lampState, waiting && lastCmd != LAMP_GET);
    }
    delay(10);
  }

  esp_now_deinit();
  WiFi.mode(WIFI_OFF); // ปิดวิทยุตอนออก - ประหยัดไฟ
  Serial.println("[Lamp] ออกจากโหมด Lamp");
}
