// รีโมทไฟ RfidLamp แบบผสม: ESP-NOW (ในบ้าน ติดทันที) + Cloud MQTT (นอกบ้าน ผ่าน HiveMQ Cloud)
// เรียก runLampRemote() จาก Home - blocking loop เหมือนเกมอื่น (BACK = ออก) เปิดวิทยุตอนเข้า ปิดตอนออก
//
// ลำดับ:
//   1. หาไฟผ่าน ESP-NOW ไล่ทุก channel (ลองตัวที่จำไว้ก่อน) ~1.7 วิ - เจอ = ใช้ ESP-NOW (LOCAL)
//   2. ไม่เจอ + ตั้งค่า Cloud ไว้ = ต่อ WiFi (secrets.h) -> ต่อ MQTT -> รับสถานะ retained -> ใช้ Cloud (CLOUD)
//   3. ระหว่างใช้ Cloud ถ้าไฟอยู่ channel เดียวกับ WiFi ที่ต่อ จะลอง ESP-NOW ด้วยทุก 10 วิ เจอแล้วสลับเป็น LOCAL
//   ทุกคำสั่ง: ส่ง ESP-NOW ก่อนถ้ารู้ว่าไฟอยู่ใกล้ ไม่ตอบใน ~1.2 วิ -> ส่งทาง Cloud ต่อ (ON/OFF ส่งซ้ำได้ปลอดภัย)
//
// ข้อจำกัด: ต่อ WiFi แล้ว วิทยุล็อกอยู่ channel ของ WiFi นั้น -> ESP-NOW ใช้ได้เฉพาะไฟที่อยู่ channel เดียวกัน
// (ไม่ต่อ WiFi เลยถ้าเจอไฟทาง ESP-NOW ตั้งแต่แรก)

#pragma once
#include <WiFi.h>
#include <esp_now.h>
#include <esp_wifi.h>
#include <WiFiClientSecure.h>
#include <PubSubClient.h>
#include <time.h>
#include "lamp_protocol.h"
#include "cloud_ca.h"

struct WifiCredential {
  const char* ssid;
  const char* password;
};

#if __has_include("secrets.h")
#include "secrets.h"
const bool LAMP_SECRET_MISSING = false;
#else
// ไม่มี secrets.h -> ESP-NOW อย่างเดียวด้วยรหัสตัวอย่าง (ต้องตรงกับฝั่งไฟ) และจอขึ้นเตือน
const char* LAMP_SECRET = "ChangeMe16Chars!";
const bool LAMP_SECRET_MISSING = true;
const WifiCredential WIFI_NETWORKS[] = {{"", ""}};
const int WIFI_NETWORK_COUNT = 0;
const char* MQTT_HOST = "";
const int MQTT_PORT = 8883;
const char* MQTT_USER = "";
const char* MQTT_PASS = "";
const char* MQTT_TOPIC = "home/lamp";
#endif

const uint8_t LAMP_BROADCAST[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
const unsigned long WIFI_TRY_MS = 15000; // ต่อ WiFi แต่ละวงได้ไม่เกินเท่านี้ แล้วลองวงถัดไป

// ข้อความตอบจากไฟทาง ESP-NOW - callback รันใน WiFi task เลยแค่เก็บไว้ ให้ลูปหลักจัดการ
volatile bool lampReplyPending = false;
volatile uint8_t lampReplyState = 0;
uint8_t lampReplySrc[6];

// สถานะจาก Cloud - callback ของ PubSubClient รันใน mqtt.loop() (ลูปหลัก) แก้ตรงๆ ได้
bool cloudStatePending = false;
int cloudStateValue = -1;

WiFiClientSecure lampTls;
PubSubClient lampMqtt(lampTls);

bool cloudConfigured() { return MQTT_HOST[0] != '\0' && WIFI_NETWORK_COUNT > 0; }

void onLampRecv(const esp_now_recv_info_t* info, const uint8_t* data, int len) {
  if (!lampMsgValid(data, len, LAMP_SECRET)) return;
  const LampMsg* m = (const LampMsg*)data;
  if (m->cmd != LAMP_STATE) return;
  memcpy(lampReplySrc, info->src_addr, 6);
  lampReplyState = m->state;
  lampReplyPending = true;
}

void onLampMqtt(char* topic, byte* payload, unsigned int len) {
  // subscribe แค่ <MQTT_TOPIC>/state -> "ON" / "OFF"
  if (len >= 2 && (payload[0] == 'O' || payload[0] == 'o')) {
    cloudStateValue = (payload[1] == 'N' || payload[1] == 'n') ? 1 : 0;
    cloudStatePending = true;
  }
}

void lampAddPeer(const uint8_t* mac) {
  if (esp_now_is_peer_exist(mac)) esp_now_del_peer(mac);
  esp_now_peer_info_t peer = {};
  memcpy(peer.peer_addr, mac, 6);
  peer.channel = 0; // 0 = channel ปัจจุบันของวิทยุ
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

/// ก้อนเมฆเล็ก 11x7 ไว้บอกว่าใช้ Cloud
void drawCloudIcon(int x, int y) {
  display.fillCircle(x + 3, y + 4, 2, SSD1306_WHITE);
  display.fillCircle(x + 6, y + 2, 3, SSD1306_WHITE);
  display.fillCircle(x + 9, y + 4, 2, SSD1306_WHITE);
  display.fillRect(x + 3, y + 4, 7, 3, SSD1306_WHITE);
}

/// คลื่น 3 เส้นไว้บอกว่าใช้ ESP-NOW (ในบ้าน)
void drawLocalIcon(int x, int y) {
  for (int i = 0; i < 3; i++) display.drawFastHLine(x + (i % 2), y + 1 + i * 2, 9, SSD1306_WHITE);
}

void runLampRemote() {
  enum Phase { PH_SEARCH, PH_WIFI, PH_CLOUD_CONNECT, PH_READY, PH_LOST };
  enum Link { LINK_NONE, LINK_LOCAL, LINK_CLOUD };

  Serial.println("[Lamp] เข้าโหมด Lamp");
  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  esp_wifi_set_ps(WIFI_PS_NONE); // ไม่ให้วิทยุงีบ จะได้ไม่พลาดข้อความตอบจากไฟ
  Serial.printf("[Lamp] MAC ของรีโมทนี้: %s\n", WiFi.macAddress().c_str());
  if (LAMP_SECRET_MISSING) Serial.println("[Lamp] ไม่มี secrets.h - ESP-NOW อย่างเดียว รหัสตัวอย่าง");
  Serial.println(cloudConfigured() ? "[Lamp] Cloud: ตั้งค่าแล้ว" : "[Lamp] Cloud: ไม่ได้ตั้ง (ESP-NOW อย่างเดียว)");
  if (esp_now_init() != ESP_OK) {
    showDisplayMessage("Lamp", "ESP-NOW init failed");
    delay(1500);
    WiFi.mode(WIFI_OFF);
    return;
  }
  esp_now_register_recv_cb(onLampRecv);
  lampAddPeer(LAMP_BROADCAST);
  lampReplyPending = false;
  cloudStatePending = false;

  String topicSet = String(MQTT_TOPIC) + "/set";
  String topicState = String(MQTT_TOPIC) + "/state";
  lampTls.setCACert(CLOUD_ROOT_CA);
  lampMqtt.setServer(MQTT_HOST, MQTT_PORT);
  lampMqtt.setCallback(onLampMqtt);
  lampMqtt.setKeepAlive(30);

  int savedChannel = gadgetPrefs.getUChar("lampch", 0);
  uint8_t lampMac[6] = {0};
  bool localKnown = false; // รู้ MAC ไฟ และอยู่ channel เดียวกันตอนนี้ -> ส่ง ESP-NOW ได้
  int lampState = -1;      // -1 ยังไม่รู้, 0 ปิด, 1 เปิด
  Link link = LINK_NONE;
  int channel = 1;
  Phase phase = PH_SEARCH;
  const char* lostReason = "";

  // ค้นหา ESP-NOW: channel ที่จำไว้ก่อน แล้ว 1-13 (1 รอบ ~1.7 วิ)
  int order[14];
  int orderCount = 0;
  if (savedChannel >= 1 && savedChannel <= 13) order[orderCount++] = savedChannel;
  for (int ch = 1; ch <= 13; ch++) if (ch != savedChannel) order[orderCount++] = ch;
  int searchIdx = 0;
  unsigned long stepAt = 0;

  // WiFi / Cloud
  int wifiIdx = 0;
  unsigned long wifiStartedAt = 0;
  unsigned long mqttTryAt = 0;
  unsigned long localProbeAt = 0;
  int mqttFailState = 0;

  // คำสั่งที่รอคำตอบ
  bool waiting = false;
  bool waitingCloud = false;
  uint8_t lastCmd = 0;
  int retries = 0;
  unsigned long sentAt = 0, pollAt = 0, drawAt = 0;
  int queuedCmd = -1; // สั่งไว้ตอน Cloud ยังต่อไม่เสร็จ -> ส่งทันทีที่ต่อได้

  auto startWifi = [&]() {
    if (!cloudConfigured()) {
      phase = PH_LOST;
      lostReason = "no cloud in secrets";
      return;
    }
    wifiIdx = 0;
    wifiStartedAt = millis();
    WiFi.begin(WIFI_NETWORKS[0].ssid, WIFI_NETWORKS[0].password);
    phase = PH_WIFI;
    Serial.printf("[Lamp] ไม่เจอไฟใกล้ๆ - ต่อ WiFi %s\n", WIFI_NETWORKS[0].ssid);
  };
  auto publishCmd = [&](uint8_t cmd) {
    const char* payload = (cmd == LAMP_ON) ? "ON" : "OFF";
    lampMqtt.publish(topicSet.c_str(), payload, false);
    waiting = true;
    waitingCloud = true;
    sentAt = millis();
    Serial.printf("[Lamp] ส่ง %s ทาง Cloud\n", payload);
  };
  auto command = [&](uint8_t cmd) {
    lastCmd = cmd;
    retries = 0;
    if (localKnown) {
      waiting = true;
      waitingCloud = false;
      sentAt = millis();
      lampSend(lampMac, cmd);
    } else if (lampMqtt.connected()) {
      if (cmd != LAMP_GET) publishCmd(cmd); // Cloud ไม่ต้อง poll - ไฟส่ง state retained มาเองทุกครั้งที่เปลี่ยน
    } else if (cmd != LAMP_GET) {
      queuedCmd = cmd;
    }
  };

  waitButtonsReleased();

  while (true) {
    // ---------- รับคำตอบ ----------
    if (lampReplyPending) {
      lampReplyPending = false;
      lampState = lampReplyState;
      if (!localKnown) {
        memcpy(lampMac, lampReplySrc, 6);
        lampAddPeer(lampMac);
        localKnown = true;
        if (WiFi.status() != WL_CONNECTED && channel != savedChannel) {
          gadgetPrefs.putUChar("lampch", channel);
          savedChannel = channel;
        }
        Serial.printf("[Lamp] เจอไฟทาง ESP-NOW (channel %d) - ไฟ%s\n", channel, lampState ? "เปิด" : "ปิด");
      }
      link = LINK_LOCAL;
      if (!waitingCloud) waiting = false;
      pollAt = millis();
      if (phase != PH_READY) phase = PH_READY;
    }
    if (lampMqtt.connected()) lampMqtt.loop();
    if (cloudStatePending) {
      cloudStatePending = false;
      lampState = cloudStateValue;
      if (waitingCloud) waiting = waitingCloud = false;
      if (!localKnown) link = LINK_CLOUD;
      if (phase == PH_CLOUD_CONNECT) {
        phase = PH_READY;
        Serial.printf("[Lamp] ใช้ Cloud - ไฟ%s\n", lampState ? "เปิด" : "ปิด");
      }
    }

    if (btnBack.consumeJustPressed()) break;

    // ---------- ตามขั้น ----------
    switch (phase) {
      case PH_SEARCH:
        if (millis() - stepAt >= 120) {
          stepAt = millis();
          if (searchIdx >= orderCount) {
            startWifi(); // ไล่ครบ 1 รอบไม่เจอ -> ไป Cloud
            break;
          }
          channel = order[searchIdx++];
          esp_wifi_set_channel(channel, WIFI_SECOND_CHAN_NONE);
          lampSend(LAMP_BROADCAST, LAMP_PING);
        }
        break;

      case PH_WIFI:
        if (WiFi.status() == WL_CONNECTED) {
          channel = WiFi.channel();
          Serial.printf("[Lamp] WiFi ต่อแล้ว (%s, channel %d)\n", WiFi.SSID().c_str(), channel);
          configTime(0, 0, "pool.ntp.org", "time.google.com"); // เวลาสำหรับตรวจใบรับรอง TLS
          lampSend(LAMP_BROADCAST, LAMP_PING); // เผื่อไฟอยู่ channel เดียวกับ WiFi นี้
          localProbeAt = millis();
          mqttTryAt = 0;
          phase = PH_CLOUD_CONNECT;
        } else if (millis() - wifiStartedAt > WIFI_TRY_MS) {
          if (++wifiIdx >= WIFI_NETWORK_COUNT) {
            phase = PH_LOST;
            lostReason = "WiFi not connected";
            WiFi.disconnect();
            break;
          }
          WiFi.disconnect();
          WiFi.begin(WIFI_NETWORKS[wifiIdx].ssid, WIFI_NETWORKS[wifiIdx].password);
          wifiStartedAt = millis();
          Serial.printf("[Lamp] ลอง WiFi %s\n", WIFI_NETWORKS[wifiIdx].ssid);
        }
        break;

      case PH_CLOUD_CONNECT:
      case PH_READY:
        // ต่อ/ต่อใหม่ MQTT ทุก 10 วิถ้าหลุด (ตอน PH_READY ทาง LOCAL ก็ไม่ต้อง - ไม่ได้เปิด WiFi)
        if (WiFi.status() == WL_CONNECTED && !lampMqtt.connected() && (mqttTryAt == 0 || millis() - mqttTryAt > 10000)) {
          if (time(nullptr) < 1700000000 && millis() - localProbeAt < 5000) break; // รอ NTP สักครู่ก่อน
          mqttTryAt = millis();
          if (phase == PH_CLOUD_CONNECT && drawAt != 0) {
            showDisplayMessage("Lamp", "Connecting cloud...");
          }
          String clientId = "pocketgadget-" + WiFi.macAddress();
          clientId.replace(":", "");
          if (lampMqtt.connect(clientId.c_str(), MQTT_USER, MQTT_PASS)) {
            lampMqtt.subscribe(topicState.c_str(), 1); // retained -> ได้สถานะล่าสุดทันที
            Serial.println("[Lamp] Cloud ต่อแล้ว");
            if (queuedCmd >= 0) { publishCmd((uint8_t)queuedCmd); queuedCmd = -1; }
          } else {
            mqttFailState = lampMqtt.state();
            Serial.printf("[Lamp] ต่อ Cloud ไม่สำเร็จ (state %d)\n", mqttFailState);
            if (phase == PH_CLOUD_CONNECT && !localKnown) {
              phase = PH_LOST;
              lostReason = "cloud login failed";
            }
          }
        }
        // ต่อ WiFi อยู่แต่ยังไม่รู้จักไฟทาง ESP-NOW -> ลอง PING ทุก 10 วิ (ได้เฉพาะไฟที่อยู่ channel เดียวกัน)
        if (WiFi.status() == WL_CONNECTED && !localKnown && millis() - localProbeAt > 10000) {
          localProbeAt = millis();
          lampSend(LAMP_BROADCAST, LAMP_PING);
        }
        if (phase != PH_READY) break;

        if (btnOk.consumeJustPressed()) { command(lampState == 1 ? LAMP_OFF : LAMP_ON); playBeep(20); }
        if (btnPrev.consumeJustPressed()) { command(LAMP_OFF); playBeep(20); }
        if (btnNext.consumeJustPressed()) { command(LAMP_ON); playBeep(20); }

        if (waiting && !waitingCloud && millis() - sentAt > 400) { // ESP-NOW ไม่ตอบ
          if (retries < 2) {
            retries++;
            sentAt = millis();
            lampSend(lampMac, lastCmd);
          } else {
            waiting = false;
            localKnown = false;
            Serial.println("[Lamp] ESP-NOW ไม่ตอบ");
            if (lampMqtt.connected()) {
              link = LINK_CLOUD;
              if (lastCmd != LAMP_GET) publishCmd(lastCmd);
            } else if (WiFi.status() == WL_CONNECTED) {
              link = LINK_CLOUD;
              if (lastCmd != LAMP_GET) queuedCmd = lastCmd;
              mqttTryAt = 0;
            } else {
              link = LINK_NONE;
              if (lastCmd != LAMP_GET) queuedCmd = lastCmd;
              startWifi(); // เดินออกนอกระยะ -> ไปทาง Cloud (ส่งคำสั่งค้างให้ตอนต่อได้)
            }
          }
        }
        if (waiting && waitingCloud && millis() - sentAt > 6000) {
          waiting = waitingCloud = false; // Cloud ไม่ตอบ - ไฟอาจไม่ได้ต่อเน็ต
          Serial.println("[Lamp] Cloud ไม่ตอบ (ไฟออนไลน์อยู่ไหม?)");
        }
        // ESP-NOW: ถามสถานะทุก 5 วิ (Cloud ไม่ต้อง - ไฟส่ง state มาเองทุกครั้งที่เปลี่ยน)
        if (localKnown && !waiting && millis() - pollAt > 5000) {
          pollAt = millis();
          command(LAMP_GET);
        }
        break;

      case PH_LOST:
        if (btnOk.consumeJustPressed()) {
          // เริ่มใหม่ทั้งหมด: ตัด WiFi แล้วหา ESP-NOW ทุก channel อีกรอบ
          lampMqtt.disconnect();
          WiFi.disconnect();
          searchIdx = 0;
          stepAt = 0;
          localKnown = false;
          link = LINK_NONE;
          phase = PH_SEARCH;
        }
        break;
    }

    // ---------- วาด ----------
    if (millis() - drawAt > 100 && displayReady) {
      drawAt = millis();
      display.clearDisplay();
      display.setTextSize(1);
      display.setTextColor(SSD1306_WHITE);
      display.setCursor(0, 0);
      display.print("Lamp");
      if (LAMP_SECRET_MISSING) {
        display.setCursor(30, 0);
        display.print("no secrets");
      }
      if (link == LINK_LOCAL) drawLocalIcon(116, 1);
      if (link == LINK_CLOUD) drawCloudIcon(115, 1);
      display.drawFastHLine(0, 10, 128, SSD1306_WHITE);

      if (phase == PH_SEARCH) {
        display.setCursor(0, 20);
        display.println("Searching nearby...");
        display.printf("channel %d\n", channel);
        display.setCursor(0, 56);
        display.print("BACK: home");
      } else if (phase == PH_WIFI) {
        display.setCursor(0, 18);
        display.println("Not nearby.");
        display.println("WiFi:");
        display.println(WIFI_NETWORKS[wifiIdx].ssid);
        display.setCursor(0, 56);
        display.print("BACK: home");
      } else if (phase == PH_CLOUD_CONNECT) {
        display.setCursor(0, 20);
        display.println("Connecting cloud...");
        display.setCursor(0, 56);
        display.print("BACK: home");
      } else if (phase == PH_LOST) {
        display.setCursor(0, 18);
        display.println("Lamp not found");
        display.println(lostReason);
        if (mqttFailState != 0 && strcmp(lostReason, "cloud login failed") == 0) {
          display.printf("(mqtt state %d)\n", mqttFailState);
        }
        display.setCursor(0, 56);
        display.print("OK: retry BACK: home");
      } else { // PH_READY
        drawBulb(28, 32, lampState == 1);
        display.setTextSize(2);
        display.setCursor(64, 20);
        if (waiting && lastCmd != LAMP_GET) display.print("...");
        else display.print(lampState == 1 ? "ON" : (lampState == 0 ? "OFF" : "?"));
        display.setTextSize(1);
        display.setCursor(64, 40);
        display.print(link == LINK_LOCAL ? "nearby" : (link == LINK_CLOUD ? "via cloud" : ""));
        display.setCursor(0, 56);
        display.print("OK:switch <off >on");
      }
      display.display();
    }
    delay(10);
  }

  lampMqtt.disconnect();
  WiFi.disconnect(true);
  esp_now_deinit();
  WiFi.mode(WIFI_OFF); // ปิดวิทยุตอนออก - ประหยัดไฟ
  Serial.println("[Lamp] ออกจากโหมด Lamp");
}
