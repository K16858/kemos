#include "drivers/serial.hpp"

#include <stdint.h>

#include <stddef.h>

#include "interrupt/apic.hpp"
#include "interrupt/asmfunc.h"
#include "interrupt/interrupt.hpp"
#include "interrupt/ioapic.hpp"
#include "shell/printk.hpp"
#include "shell/shell.hpp"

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
constexpr uint8_t kIerRxAvailable = 0x01;
constexpr uint8_t kMcrDtrRtsOut2 = 0x0B;
constexpr uint8_t kMcrLoopback = 0x1E;
constexpr uint8_t kLoopbackProbe = 0xAE;
constexpr uint8_t kCom1Irq = 4;
constexpr size_t kRxSize = 1024;

uint8_t g_rx[kRxSize];
volatile size_t g_rx_head = 0;
volatile size_t g_rx_tail = 0;
volatile bool g_console_mirror = true;
bool g_present = false;

void DrainFifo() {
  while (IoIn8(kLineStatus) & kLsrDataReady) {
    const uint8_t c = IoIn8(kData);
    const size_t next = (g_rx_head + 1) % kRxSize;
    if (next != g_rx_tail) {
      g_rx[g_rx_head] = c;
      g_rx_head = next;
    }
  }
}

void IrqHandler(void* /*ctx*/) {
  DrainFifo();
  ShellWake();
}

}  // namespace

void SerialInit() {
  IoOut8(kIntEnable, 0x00);
  IoOut8(kLineCtrl, 0x80);  // DLAB
  IoOut8(kData, 0x01);      // divisor 1 = 115200 baud
  IoOut8(kIntEnable, 0x00);
  IoOut8(kLineCtrl, 0x03);  // 8N1
  IoOut8(kFifoCtrl, 0xC7);  // enable and clear FIFOs
  IoOut8(kModemCtrl, kMcrLoopback);
  IoOut8(kData, kLoopbackProbe);
  g_present = IoIn8(kData) == kLoopbackProbe;
  IoOut8(kModemCtrl, 0x03);  // DTR | RTS
}

void SerialPutRaw(char c) {
  if (!g_present) {
    return;
  }
  while ((IoIn8(kLineStatus) & kLsrTxEmpty) == 0) {
  }
  IoOut8(kData, static_cast<uint8_t>(c));
}

void SerialWriteRaw(const char* s) {
  for (; *s != '\0'; ++s) {
    SerialPutRaw(*s);
  }
}

void SerialSetConsoleMirror(bool enabled) {
  g_console_mirror = enabled;
}

void SerialPutChar(char c) {
  if (g_console_mirror) {
    SerialPutRaw(c);
  }
}

void SerialEnableRx() {
  if (!g_present) {
    printk("serial: COM1 not present\n");
    return;
  }
  const int vector = AllocateInterruptVector(IrqHandler, nullptr);
  if (vector < 0 || !IoApicRouteIsaIrq(kCom1Irq, static_cast<uint8_t>(vector))) {
    printk("serial IRQ routing failed\n");
    return;
  }
  IoOut8(kModemCtrl, kMcrDtrRtsOut2);
  IoOut8(kIntEnable, kIerRxAvailable);
  DrainFifo();
}

bool SerialRxEmpty() {
  return g_rx_head == g_rx_tail;
}

bool SerialRxPop(char* c) {
  if (g_rx_head == g_rx_tail) {
    return false;
  }
  *c = static_cast<char>(g_rx[g_rx_tail]);
  g_rx_tail = (g_rx_tail + 1) % kRxSize;
  return true;
}
