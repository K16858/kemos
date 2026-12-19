#include "input/ps2_mouse.hpp"

#include <cstdint>

#include "input/mouse.hpp"
#include "interrupt/asmfunc.h"
#include "interrupt/interrupt.hpp"
#include "interrupt/ioapic.hpp"

namespace {

constexpr uint16_t kDataPort = 0x60;
constexpr uint16_t kStatusPort = 0x64;
constexpr uint16_t kCommandPort = 0x64;
constexpr uint8_t kStatusOutputFull = 1u << 0;
constexpr uint8_t kStatusInputFull = 1u << 1;
constexpr uint8_t kStatusAux = 1u << 5;
constexpr uint8_t kCmdEnableAux = 0xa8;
constexpr uint8_t kCmdReadConfig = 0x20;
constexpr uint8_t kCmdWriteConfig = 0x60;
constexpr uint8_t kCmdToAux = 0xd4;
constexpr uint8_t kConfigAuxIrq = 1u << 1;
constexpr uint8_t kConfigAuxClockOff = 1u << 5;
constexpr uint8_t kMouseSetDefaults = 0xf6;
constexpr uint8_t kMouseEnableStreaming = 0xf4;
constexpr uint8_t kMouseAck = 0xfa;
constexpr int kSpinLimit = 100000;
constexpr uint8_t kIrq = 12;

uint8_t g_packet[3];
int g_count = 0;

bool WaitInputClear() {
  for (int i = 0; i < kSpinLimit; ++i) {
    if ((IoIn8(kStatusPort) & kStatusInputFull) == 0) {
      return true;
    }
  }
  return false;
}

bool WaitOutputFull() {
  for (int i = 0; i < kSpinLimit; ++i) {
    if ((IoIn8(kStatusPort) & kStatusOutputFull) != 0) {
      return true;
    }
  }
  return false;
}

bool WriteCommand(uint8_t cmd) {
  if (!WaitInputClear()) {
    return false;
  }
  IoOut8(kCommandPort, cmd);
  return true;
}

bool WriteData(uint8_t data) {
  if (!WaitInputClear()) {
    return false;
  }
  IoOut8(kDataPort, data);
  return true;
}

bool ReadData(uint8_t* data) {
  if (!WaitOutputFull()) {
    return false;
  }
  *data = IoIn8(kDataPort);
  return true;
}

bool SendToMouse(uint8_t byte) {
  uint8_t reply;
  return WriteCommand(kCmdToAux) && WriteData(byte) && ReadData(&reply) &&
         reply == kMouseAck;
}

void HandlePacket() {
  const uint8_t flags = g_packet[0];
  if ((flags & 0xc0) != 0) {
    return;
  }
  const int dx = static_cast<int>(g_packet[1]) - ((flags & 0x10) ? 256 : 0);
  const int dy = static_cast<int>(g_packet[2]) - ((flags & 0x20) ? 256 : 0);
  MouseReport(MouseSource::kPs2, dx, -dy, flags & 7);
}

void Irq(void* /*ctx*/) {
  while ((IoIn8(kStatusPort) & (kStatusOutputFull | kStatusAux)) ==
         (kStatusOutputFull | kStatusAux)) {
    const uint8_t byte = IoIn8(kDataPort);
    if (g_count == 0 && (byte & 0x08) == 0) {
      continue;
    }
    g_packet[g_count++] = byte;
    if (g_count == 3) {
      g_count = 0;
      HandlePacket();
    }
  }
}

}  // namespace

bool InitializePs2Mouse() {
  const int vector = AllocateInterruptVector(Irq, nullptr);
  if (vector < 0 || !IoApicRouteIsaIrq(kIrq, static_cast<uint8_t>(vector))) {
    return false;
  }
  while ((IoIn8(kStatusPort) & kStatusOutputFull) != 0) {
    IoIn8(kDataPort);
  }
  uint8_t config;
  if (!WriteCommand(kCmdEnableAux) || !WriteCommand(kCmdReadConfig) ||
      !ReadData(&config)) {
    return false;
  }
  config = (config | kConfigAuxIrq) & ~kConfigAuxClockOff;
  return WriteCommand(kCmdWriteConfig) && WriteData(config) &&
         SendToMouse(kMouseSetDefaults) && SendToMouse(kMouseEnableStreaming);
}
