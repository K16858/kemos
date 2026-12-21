#include "drivers/serial.hpp"

#include <stdint.h>

#include <stddef.h>
#include <string.h>

#include "cpu/interrupt_guard.hpp"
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
constexpr size_t kTxFifoSize = 16;

uint8_t g_rx[kRxSize];
volatile size_t g_rx_head = 0;
volatile size_t g_rx_tail = 0;
volatile bool g_console_mirror = true;
bool g_present = false;

volatile bool g_rx_paused = false;

// Moves received bytes into the ring. When the ring is full the rest stays in
// the UART and the RX interrupt is masked until SerialRxPop frees space.
void DrainFifo() {
  while (IoIn8(kLineStatus) & kLsrDataReady) {
    const size_t next = (g_rx_head + 1) % kRxSize;
    if (next == g_rx_tail) {
      g_rx_paused = true;
      IoOut8(kIntEnable, 0x00);
      return;
    }
    g_rx[g_rx_head] = IoIn8(kData);
    g_rx_head = next;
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

void SerialWrite(const char* data, size_t n) {
  if (!g_present) {
    return;
  }
  while (n > 0) {
    while ((IoIn8(kLineStatus) & kLsrTxEmpty) == 0) {
    }
    const size_t burst = n < kTxFifoSize ? n : kTxFifoSize;
    for (size_t i = 0; i < burst; ++i) {
      IoOut8(kData, static_cast<uint8_t>(data[i]));
    }
    data += burst;
    n -= burst;
  }
}

void SerialPutRaw(char c) {
  SerialWrite(&c, 1);
}

void SerialWriteRaw(const char* s) {
  SerialWrite(s, strlen(s));
}

void SerialSetConsoleMirror(bool enabled) {
  g_console_mirror = enabled;
}

void SerialMirror(const char* data, size_t n) {
  if (g_console_mirror) {
    SerialWrite(data, n);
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
  InterruptGuard guard;
  if (g_rx_head == g_rx_tail) {
    return false;
  }
  *c = static_cast<char>(g_rx[g_rx_tail]);
  g_rx_tail = (g_rx_tail + 1) % kRxSize;
  if (g_rx_paused) {
    g_rx_paused = false;
    DrainFifo();
    if (!g_rx_paused) {
      IoOut8(kIntEnable, kIerRxAvailable);
    }
  }
  return true;
}
