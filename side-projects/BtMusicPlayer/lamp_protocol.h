// ข้อความ ESP-NOW ระหว่างรีโมท (PocketGadget/BtMusicPlayer, ESP32) กับไฟ (RfidLamp, ESP8266)
// ⚠️ ไฟล์นี้มี 3 สำเนา: side-projects/PocketGadget/, BtMusicPlayer/ และ RfidLamp/ - แก้ต้องแก้ให้เหมือนกันทุกตัว
//    (Arduino IDE ดึงไฟล์ข้ามโฟลเดอร์ sketch ไม่ได้)
//
// ความปลอดภัย: ทุกข้อความต้องมี LAMP_SECRET ตรงกัน (ตั้งใน secrets.h ทั้งสองฝั่ง) + ไฟเลือกรับเฉพาะ MAC
// ของรีโมทได้ (REMOTE_MAC) - กันคนทั่วไป/ของเล่น ESP-NOW ตัวอื่นแถวบ้าน แต่ไม่กันคนที่ตั้งใจดักจับแล้วส่งซ้ำ

#pragma once
#include <stdint.h>
#include <string.h>

const uint8_t LAMP_MAGIC[4] = {'L', 'M', 'P', '1'};
const int LAMP_SECRET_LEN = 16;

enum LampCmd : uint8_t {
  LAMP_PING = 1,   // รีโมทหาไฟ (ส่ง broadcast ทีละ channel) - ไฟตอบ LAMP_STATE
  LAMP_GET = 2,    // ขอสถานะ
  LAMP_TOGGLE = 3, // สลับ (รีโมทไม่ใช้ เพราะส่งซ้ำตอน retry แล้วจะสลับ 2 รอบ - ใช้ ON/OFF แทน)
  LAMP_ON = 4,
  LAMP_OFF = 5,
  LAMP_STATE = 0x80 // ไฟตอบ/แจ้งสถานะ (state = 1 เปิด, 0 ปิด) - ส่งเองด้วยเมื่อมีคนแตะบัตร
};

struct __attribute__((packed)) LampMsg {
  uint8_t magic[4];
  char secret[LAMP_SECRET_LEN];
  uint8_t cmd;
  uint8_t state;
};

inline void lampMsgInit(LampMsg& m, const char* secret, uint8_t cmd, uint8_t state) {
  memcpy(m.magic, LAMP_MAGIC, 4);
  memset(m.secret, 0, LAMP_SECRET_LEN);
  strncpy(m.secret, secret, LAMP_SECRET_LEN);
  m.cmd = cmd;
  m.state = state;
}

inline bool lampMsgValid(const uint8_t* data, int len, const char* secret) {
  if (len != (int)sizeof(LampMsg)) return false;
  const LampMsg* m = (const LampMsg*)data;
  if (memcmp(m->magic, LAMP_MAGIC, 4) != 0) return false;
  char s[LAMP_SECRET_LEN];
  memset(s, 0, LAMP_SECRET_LEN);
  strncpy(s, secret, LAMP_SECRET_LEN);
  return memcmp(m->secret, s, LAMP_SECRET_LEN) == 0;
}
