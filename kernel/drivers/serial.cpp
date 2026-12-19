#include "drivers/serial.hpp"

#include <stdint.h>

#include "input/readline.hpp"
#include "interrupt/asmfunc.h"

namespace {

constexpr uint16_t kCom1 = 0x3F8;
constexpr uint16_t kData = kCom1 + 0;
constexpr uint16_t kIntEnable = kCom1 + 1;
constexpr uint16_t kFifoCtrl = kCom1 + 2;
constexpr uint16_t kLineCtrl = kCom1 + 3;
constexpr uint16_t kModemCtrl = kCom1 + 4;
constexpr uint16_t kLineStatus = kCom1 + 5;

constexpr uint8_t kLsrDataReady = 0x01;
constexpr uint8_t kLsrTxEmpty = 0x20;

}  // namespace

void SerialInit() {
  IoOut8(kIntEnable, 0x00);
  IoOut8(kLineCtrl, 0x80);  // DLAB
  IoOut8(kData, 0x01);      // divisor 1 = 115200 baud
  IoOut8(kIntEnable, 0x00);
  IoOut8(kLineCtrl, 0x03);  // 8N1
  IoOut8(kFifoCtrl, 0xC7);  // enable and clear FIFOs
  IoOut8(kModemCtrl, 0x03); // DTR | RTS
}

void SerialPutChar(char c) {
  while ((IoIn8(kLineStatus) & kLsrTxEmpty) == 0) {
  }
  IoOut8(kData, static_cast<uint8_t>(c));
}

bool SerialDataReady() {
  return (IoIn8(kLineStatus) & kLsrDataReady) != 0;
}

void SerialPoll() {
  while (IoIn8(kLineStatus) & kLsrDataReady) {
    char c = static_cast<char>(IoIn8(kData));
    if (c == '\r') {
      c = '\n';
    } else if (c == 0x7f) {
      c = '\b';
    }
    ReadLinePushChar(c);
    if (c == '\n') {
      break;
    }
  }
}
