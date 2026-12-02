// ไฟตั้งโต๊ะแตะบัตร v4: OTA + Master card + รีโมท ESP-NOW + Cloud MQTT (HiveMQ Cloud)
// บอร์ด: NodeMCU 1.0 (ESP-12E) + RC522 + Relay
// ไลบรารี: MFRC522 (GithubCommunity), PubSubClient (Nick O'Leary) — ที่เหลือมากับ ESP8266 core อยู่แล้ว
//
// v4 (2026-12-02): เพิ่ม Cloud MQTT ให้รีโมท (PocketGadget) สั่งจากนอกบ้านได้ - ใช้ ESP-NOW ก่อน ไม่ตอบค่อยไป Cloud
//   topic (MQTT_TOPIC = "home/lamp"):  home/lamp/set   <- รับ ON / OFF / TOGGLE
//                                       home/lamp/state -> ส่ง ON / OFF (retained = เปิดแอปมาเห็นสถานะล่าสุดเลย)
//                                       home/lamp/online-> 1 ตอนต่อ, 0 ตอนหลุด (LWT)
//   ใส่ MQTT_HOST เป็น "" ใน secrets.h = ปิด Cloud (ทำงานแบบ v3 ทุกอย่าง)
//   TLS ตรวจใบรับรองจริง (cloud_ca.h) - BearSSL ต้องรู้เวลาจริงก่อน จึงดึงเวลาจาก NTP ก่อนต่อ Cloud
//
// v3 (2026-12-01): เพิ่มรับคำสั่งจากรีโมท ESP32 ผ่าน ESP-NOW + ย้ายค่าลับไป secrets.h
//   ส่วนบัตร/บัตรแม่/OTA/EEPROM เหมือน v2 ทุกอย่าง
//   ครั้งแรก: copy secrets.h.example เป็น secrets.h แล้วใส่ค่าจริง (LAMP_SECRET ต้องตรงกับฝั่งรีโมท)
//   อัปโหลดผ่าน OTA ได้ตามเดิม (Tools -> Port -> rfid-lamp)
//
// การต่อสายเหมือนเดิม:
//   RC522: SDA->D8, SCK->D5, MOSI->D7, MISO->D6, RST->D3, 3.3V->3V, GND->G
//   Relay: IN->D1
//
// วิธีใช้บัตรแม่:
//   แตะแล้วยกออก = เปิด/ปิดไฟเหมือนบัตรปกติ
//   วางค้างไว้ 2 วินาที (ไฟกะพริบ 1 ที) = เข้าโหมดลงทะเบียน 10 วินาที
//   ยกบัตรแม่ออก แล้วแตะบัตรที่ต้องการ:
//     - บัตรใหม่      -> เพิ่มเข้ารายการ (ไฟกะพริบ 2 ที)
//     - บัตรที่มีแล้ว -> ลบออกจากรายการ (ไฟกะพริบ 3 ที)
//   แตะบัตรแม่ซ้ำ = ยกเลิก
//
// รีโมท (ESP-NOW): รับ PING/GET/ON/OFF/TOGGLE แล้วตอบสถานะไฟกลับทุกครั้ง + แจ้งรีโมทตัวล่าสุดเองเมื่อมีคนแตะบัตร
//   ESP-NOW ใช้ channel เดียวกับ WiFi บ้าน (รีโมทหา channel เอง) - ถ้า WiFi บ้านต่อไม่ติด วิทยุจะวนหา
//   เราเตอร์ไปเรื่อยๆ รีโมทอาจหาไฟไม่เจอเป็นช่วงๆ
//
// คำสั่งใน Serial Monitor (115200, เลือก "Newline"):
//   list  = ดูรายการบัตรที่ลงทะเบียนไว้
//   clear = ลบบัตรทั้งหมด (บัตรแม่ไม่ถูกลบ)

#include <ESP8266WiFi.h>
#include <ESP8266mDNS.h>
#include <ArduinoOTA.h>
#include <EEPROM.h>
#include <SPI.h>
#include <MFRC522.h>
#include <espnow.h>
#include <WiFiClientSecure.h>
#include <PubSubClient.h>
#include <time.h>
#include "secrets.h"        // WIFI_SSID, WIFI_PASS, OTA_PASSWORD, MASTER_UID, LAMP_SECRET, REMOTE_MAC, MQTT_*
#include "cloud_ca.h"       // ISRG Root X1 (ต้องเหมือนสำเนาใน PocketGadget)
#include "lamp_protocol.h"  // ต้องเหมือนสำเนาใน BtMusicPlayer

// ===================== ตั้งค่าตรงนี้ =====================
const char* OTA_HOSTNAME  = "rfid-lamp";   // ชื่อที่จะเห็นใน Tools -> Port

#define SS_PIN    D8
#define RST_PIN   D3
#define RELAY_PIN D1
#define RELAY_ACTIVE_HIGH true

const unsigned long COOLDOWN_MS       = 500;
const unsigned long ENROLL_TIMEOUT_MS = 10000;
const unsigned long HOLD_MS           = 2000;  // วางบัตรแม่ค้างกี่ ms ถึงเข้าโหมดลงทะเบียน
// ========================================================

const int  MAX_CARDS    = 20;
const int  UID_MAX      = 10;
const byte EEPROM_MAGIC = 0xA5;
const int  EEPROM_SIZE  = 2 + MAX_CARDS * (UID_MAX + 1);

struct Card {
  byte size;
  byte uid[UID_MAX];
};

MFRC522 rfid(SS_PIN, RST_PIN);
Card cards[MAX_CARDS];
int cardCount = 0;

bool lampOn = false;
bool enrollMode = false;
bool otaStarted = false;
unsigned long enrollStart = 0;
unsigned long lastTap = 0;

// ---------- รีโมท ESP-NOW ----------
// callback รันใน system context ของ ESP8266 -> แค่เก็บข้อความไว้ ให้ loop() จัดการ (สั่งรีเลย์/ตอบกลับ)
volatile bool remoteMsgPending = false;
uint8_t remoteMsgMac[6];
LampMsg remoteMsg;
uint8_t lastRemoteMac[6];
bool hasRemote = false; // เคยมีรีโมทคุยด้วย -> แตะบัตรแล้วแจ้งสถานะไปให้

void sendStateTo(const uint8_t* mac);

// ---------- Cloud MQTT ----------
BearSSL::WiFiClientSecure tlsClient;
BearSSL::X509List cloudCa(CLOUD_ROOT_CA);
PubSubClient mqtt(tlsClient);
bool cloudEnabled() { return MQTT_HOST[0] != '\0'; }
String topicSet, topicState, topicOnline;
bool timeSynced = false;
bool tlsPrepared = false;
unsigned long lastMqttAttempt = 0;
volatile int cloudCmdPending = -1; // 0 OFF, 1 ON, 2 TOGGLE - ตั้งใน callback แล้วทำใน loop

void publishState() {
  if (mqtt.connected()) mqtt.publish(topicState.c_str(), lampOn ? "ON" : "OFF", true);
}

// ---------- รีเลย์ ----------
void setRelay(bool on) {
  bool level = RELAY_ACTIVE_HIGH ? on : !on;
  digitalWrite(RELAY_PIN, level ? HIGH : LOW);
}

/// เปลี่ยนสถานะไฟ (ทุกทาง: บัตร/บัตรแม่/รีโมท) แล้วแจ้งรีโมทตัวล่าสุด จอรีโมทจะได้ตรงกับของจริง
void setLamp(bool on) {
  lampOn = on;
  setRelay(lampOn);
  if (hasRemote) sendStateTo(lastRemoteMac);
  publishState();
}

void blinkLamp(int times) {
  for (int i = 0; i < times; i++) {
    setRelay(!lampOn);
    delay(250);
    setRelay(lampOn);
    delay(250);
  }
}

// ---------- UID ----------
String uidToString(const byte* uid, byte size) {
  String s;
  for (byte i = 0; i < size; i++) {
    if (i) s += ' ';
    if (uid[i] < 0x10) s += '0';
    s += String(uid[i], HEX);
  }
  s.toUpperCase();
  return s;
}

int findCard(const MFRC522::Uid& u) {
  for (int i = 0; i < cardCount; i++) {
    if (cards[i].size == u.size && memcmp(cards[i].uid, u.uidByte, u.size) == 0) {
      return i;
    }
  }
  return -1;
}

// ---------- EEPROM ----------
void saveCards() {
  EEPROM.write(0, EEPROM_MAGIC);
  EEPROM.write(1, cardCount);
  for (int i = 0; i < cardCount; i++) {
    int a = 2 + i * (UID_MAX + 1);
    EEPROM.write(a, cards[i].size);
    for (int j = 0; j < UID_MAX; j++) EEPROM.write(a + 1 + j, cards[i].uid[j]);
  }
  EEPROM.commit();
}

void loadCards() {
  EEPROM.begin(EEPROM_SIZE);
  if (EEPROM.read(0) != EEPROM_MAGIC) {
    cardCount = 0;
    saveCards();
    return;
  }
  cardCount = min((int)EEPROM.read(1), MAX_CARDS);
  for (int i = 0; i < cardCount; i++) {
    int a = 2 + i * (UID_MAX + 1);
    cards[i].size = EEPROM.read(a);
    for (int j = 0; j < UID_MAX; j++) cards[i].uid[j] = EEPROM.read(a + 1 + j);
  }
}

void printCards() {
  Serial.printf("บัตรที่ลงทะเบียน %d/%d ใบ\n", cardCount, MAX_CARDS);
  for (int i = 0; i < cardCount; i++) {
    Serial.printf("  %d) %s\n", i + 1, uidToString(cards[i].uid, cards[i].size).c_str());
  }
}

// ---------- เช็กว่าบัตรยังวางอยู่ไหม ----------
bool cardStillPresent() {
  byte atqa[2];
  byte sz = sizeof(atqa);
  MFRC522::StatusCode st = rfid.PICC_WakeupA(atqa, &sz);
  rfid.PICC_HaltA();
  return st == MFRC522::STATUS_OK || st == MFRC522::STATUS_COLLISION;
}

// คืนค่า true ถ้าวางบัตรค้างไว้นานครบ HOLD_MS
bool masterHeld() {
  unsigned long start = millis();
  int misses = 0;
  while (millis() - start < HOLD_MS) {
    delay(100);
    if (cardStillPresent()) {
      misses = 0;
    } else if (++misses >= 2) {  // อ่านไม่เจอ 2 ครั้งติด = ยกบัตรออกแล้ว
      return false;
    }
  }
  return true;
}

// ---------- จัดการบัตร ----------
void handleEnroll(const MFRC522::Uid& u, const String& uidStr) {
  int idx = findCard(u);
  if (idx >= 0) {
    for (int i = idx; i < cardCount - 1; i++) cards[i] = cards[i + 1];
    cardCount--;
    saveCards();
    Serial.println("-> ลบบัตร " + uidStr);
    blinkLamp(3);
  } else if (cardCount >= MAX_CARDS) {
    Serial.println("-> รายการเต็มแล้ว ลบบัตรเก่าออกก่อน");
    blinkLamp(5);
  } else {
    cards[cardCount].size = u.size;
    memset(cards[cardCount].uid, 0, UID_MAX);
    memcpy(cards[cardCount].uid, u.uidByte, u.size);
    cardCount++;
    saveCards();
    Serial.println("-> เพิ่มบัตร " + uidStr);
    blinkLamp(2);
  }
  enrollMode = false;
}

void handleSerial() {
  if (!Serial.available()) return;
  String cmd = Serial.readStringUntil('\n');
  cmd.trim();
  cmd.toLowerCase();
  if (cmd == "list") {
    printCards();
  } else if (cmd == "clear") {
    cardCount = 0;
    saveCards();
    Serial.println("ลบบัตรทั้งหมดแล้ว");
  } else if (cmd.length()) {
    Serial.println("คำสั่งที่ใช้ได้: list, clear");
  }
}

// ---------- ESP-NOW ----------
bool remoteMacRestricted() {
  for (int i = 0; i < 6; i++) if (REMOTE_MAC[i] != 0) return true;
  return false; // ทั้งหมดเป็น 0 = รับทุกรีโมทที่รหัสลับถูก
}

void onEspNowRecv(uint8_t* mac, uint8_t* data, uint8_t len) {
  if (remoteMsgPending) return; // อันก่อนยังไม่ได้จัดการ - รีโมทจะส่งซ้ำเองถ้าไม่ได้คำตอบ
  if (!lampMsgValid(data, len, LAMP_SECRET)) return;
  if (remoteMacRestricted() && memcmp(mac, REMOTE_MAC, 6) != 0) return;
  memcpy(remoteMsgMac, mac, 6);
  memcpy(&remoteMsg, data, sizeof(LampMsg));
  remoteMsgPending = true;
}

void sendStateTo(const uint8_t* mac) {
  uint8_t peer[6];
  memcpy(peer, mac, 6);
  // ลบแล้วเพิ่มใหม่ทุกครั้ง: channel ของ peer ต้องตรงกับ channel ปัจจุบัน (เปลี่ยนได้ถ้าเราเตอร์ย้าย channel)
  if (esp_now_is_peer_exist(peer)) esp_now_del_peer(peer);
  esp_now_add_peer(peer, ESP_NOW_ROLE_COMBO, WiFi.channel(), NULL, 0);
  LampMsg reply;
  lampMsgInit(reply, LAMP_SECRET, LAMP_STATE, lampOn ? 1 : 0);
  esp_now_send(peer, (uint8_t*)&reply, sizeof(reply));
}

void handleRemote() {
  if (!remoteMsgPending) return;
  uint8_t mac[6];
  memcpy(mac, remoteMsgMac, 6);
  uint8_t cmd = remoteMsg.cmd;
  remoteMsgPending = false;

  memcpy(lastRemoteMac, mac, 6);
  hasRemote = true;

  switch (cmd) {
    case LAMP_ON:     if (!lampOn) { setLamp(true);  Serial.println("-> เปิดไฟ (รีโมท)"); return; } break;
    case LAMP_OFF:    if (lampOn)  { setLamp(false); Serial.println("-> ปิดไฟ (รีโมท)"); return; } break;
    case LAMP_TOGGLE: setLamp(!lampOn); Serial.println(lampOn ? "-> เปิดไฟ (รีโมท)" : "-> ปิดไฟ (รีโมท)"); return;
    default: break; // PING / GET: แค่ตอบสถานะ
  }
  // ไม่มีการเปลี่ยนสถานะ (setLamp ไม่ได้ส่งให้) -> ตอบสถานะเอง
  sendStateTo(mac);
}

// ---------- Cloud MQTT ----------
void onMqttMessage(char* topic, byte* payload, unsigned int len) {
  String msg;
  for (unsigned int i = 0; i < len; i++) msg += (char)payload[i];
  msg.trim();
  msg.toUpperCase();
  if (msg == "ON") cloudCmdPending = 1;
  else if (msg == "OFF") cloudCmdPending = 0;
  else if (msg == "TOGGLE") cloudCmdPending = 2;
}

/// ต่อ Cloud ใหม่ทุก 10 วิถ้าหลุด - TLS handshake ของ ESP8266 ใช้ ~1-2 วิ ระหว่างนั้นบัตรจะช้านิดหน่อย
void handleCloud() {
  if (!cloudEnabled() || WiFi.status() != WL_CONNECTED) return;

  if (!timeSynced) {
    // BearSSL ตรวจวันหมดอายุใบรับรอง ต้องมีเวลาจริงก่อน (เรียก configTime ไว้ตอนต่อ WiFi แล้ว ใน handleOTA)
    if (time(nullptr) < 1700000000) return;
    timeSynced = true;
    Serial.println("Cloud: ได้เวลาจาก NTP แล้ว");
  }

  if (!tlsPrepared) {
    tlsClient.setTrustAnchors(&cloudCa);
    // ลด buffer TLS ถ้า broker รองรับ (ประหยัด RAM ~20KB) - ไม่รองรับก็ใช้ขนาดปกติ
    if (tlsClient.probeMaxFragmentLength(MQTT_HOST, MQTT_PORT, 1024)) {
      tlsClient.setBufferSizes(1024, 1024);
      Serial.println("Cloud: ใช้ TLS buffer 1KB");
    }
    mqtt.setServer(MQTT_HOST, MQTT_PORT);
    mqtt.setCallback(onMqttMessage);
    mqtt.setKeepAlive(60);
    tlsPrepared = true;
  }

  if (!mqtt.connected()) {
    if (millis() - lastMqttAttempt < 10000 && lastMqttAttempt != 0) return;
    lastMqttAttempt = millis();
    String clientId = "rfid-lamp-" + String(ESP.getChipId(), HEX);
    Serial.print("Cloud: กำลังต่อ MQTT... ");
    if (mqtt.connect(clientId.c_str(), MQTT_USER, MQTT_PASS, topicOnline.c_str(), 1, true, "0")) {
      Serial.println("ต่อแล้ว");
      mqtt.publish(topicOnline.c_str(), "1", true);
      mqtt.subscribe(topicSet.c_str(), 1);
      publishState();
    } else {
      Serial.printf("ไม่สำเร็จ (state %d) free heap %u\n", mqtt.state(), ESP.getFreeHeap());
    }
    return;
  }

  mqtt.loop();
  if (cloudCmdPending >= 0) {
    int cmd = cloudCmdPending;
    cloudCmdPending = -1;
    bool target = (cmd == 2) ? !lampOn : (cmd == 1);
    if (target != lampOn) {
      setLamp(target);
      Serial.println(lampOn ? "-> เปิดไฟ (Cloud)" : "-> ปิดไฟ (Cloud)");
    } else {
      publishState(); // สถานะเดิมอยู่แล้ว - ตอบกลับให้ผู้สั่งรู้ว่าได้รับ
    }
  }
}

// ---------- WiFi / OTA ----------
void handleOTA() {
  if (!otaStarted && WiFi.status() == WL_CONNECTED) {
    ArduinoOTA.setHostname(OTA_HOSTNAME);
    ArduinoOTA.setPassword(OTA_PASSWORD);
    ArduinoOTA.onStart([]() { Serial.println("OTA: เริ่มอัปโหลด..."); });
    ArduinoOTA.onEnd([]() { Serial.println("\nOTA: เสร็จแล้ว กำลังรีสตาร์ท"); });
    ArduinoOTA.onError([](ota_error_t e) { Serial.printf("OTA error: %u\n", e); });
    ArduinoOTA.begin();
    otaStarted = true;
    Serial.print("WiFi ต่อแล้ว IP: ");
    Serial.print(WiFi.localIP());
    Serial.printf("  channel %d (ESP-NOW ใช้ channel นี้)\n", WiFi.channel());
    if (cloudEnabled()) configTime(0, 0, "pool.ntp.org", "time.google.com"); // เวลาสำหรับตรวจใบรับรอง TLS
  }
  if (otaStarted) ArduinoOTA.handle();
}

// ---------- setup / loop ----------
void setup() {
  setRelay(false);
  pinMode(RELAY_PIN, OUTPUT);
  setRelay(false);

  Serial.begin(115200);
  Serial.println();

  loadCards();

  WiFi.mode(WIFI_STA);
  WiFi.hostname(OTA_HOSTNAME);
  WiFi.setAutoReconnect(true);
  WiFi.setSleepMode(WIFI_NONE_SLEEP); // ไม่ให้วิทยุงีบ (modem sleep) ไม่งั้นพลาดข้อความ ESP-NOW จากรีโมท
  WiFi.begin(WIFI_SSID, WIFI_PASS);   // ไม่รอ ต่อไม่ติดก็ยังแตะบัตรได้

  if (esp_now_init() == 0) {
    esp_now_set_self_role(ESP_NOW_ROLE_COMBO);
    esp_now_register_recv_cb(onEspNowRecv);
    Serial.printf("ESP-NOW พร้อม (MAC ไฟ: %s)\n", WiFi.macAddress().c_str());
  } else {
    Serial.println("ESP-NOW init ไม่สำเร็จ - ใช้ได้แค่บัตร");
  }

  topicSet = String(MQTT_TOPIC) + "/set";
  topicState = String(MQTT_TOPIC) + "/state";
  topicOnline = String(MQTT_TOPIC) + "/online";
  Serial.println(cloudEnabled() ? "Cloud: เปิด (" + String(MQTT_HOST) + ")" : "Cloud: ปิด (MQTT_HOST ว่าง)");

  SPI.begin();
  rfid.PCD_Init();

  printCards();
  Serial.println("พร้อมแล้ว แตะบัตรได้เลย");
}

void loop() {
  handleOTA();
  handleSerial();
  handleRemote();
  handleCloud();

  if (enrollMode && millis() - enrollStart > ENROLL_TIMEOUT_MS) {
    enrollMode = false;
    Serial.println("หมดเวลาลงทะเบียน");
  }

  if (!rfid.PICC_IsNewCardPresent() || !rfid.PICC_ReadCardSerial()) {
    delay(20);
    return;
  }

  MFRC522::Uid u = rfid.uid;
  String uidStr = uidToString(u.uidByte, u.size);
  rfid.PICC_HaltA();
  rfid.PCD_StopCrypto1();

  if (millis() - lastTap < COOLDOWN_MS) return;
  lastTap = millis();

  Serial.println("UID: " + uidStr);

  if (uidStr.equalsIgnoreCase(MASTER_UID)) {
    if (enrollMode) {
      // อยู่ในโหมดลงทะเบียน แตะบัตรแม่ = ยกเลิก
      enrollMode = false;
      Serial.println("-> ยกเลิกโหมดลงทะเบียน");
      blinkLamp(1);
    } else if (masterHeld()) {
      // แตะค้าง = เข้าโหมดลงทะเบียน
      enrollMode = true;
      enrollStart = millis();
      Serial.println("-> โหมดลงทะเบียน: ยกบัตรแม่ออก แล้วแตะบัตรที่จะเพิ่ม/ลบ ภายใน 10 วินาที");
      blinkLamp(1);
    } else {
      // แตะแล้วยกออก = เปิด/ปิดไฟเหมือนบัตรปกติ
      setLamp(!lampOn);
      Serial.println(lampOn ? "-> เปิดไฟ (บัตรแม่)" : "-> ปิดไฟ (บัตรแม่)");
    }
    lastTap = millis();
    return;
  }

  if (enrollMode) {
    handleEnroll(u, uidStr);
    return;
  }

  if (findCard(u) >= 0) {
    setLamp(!lampOn);
    Serial.println(lampOn ? "-> เปิดไฟ" : "-> ปิดไฟ");
  } else {
    Serial.println("-> บัตรนี้ไม่ได้รับอนุญาต");
  }
}
