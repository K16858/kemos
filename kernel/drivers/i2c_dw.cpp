#include "drivers/i2c_dw.hpp"

#include "interrupt/timer.hpp"
#include "memory/paging.hpp"
#include "pci/pci.hpp"
#include "task/task.hpp"

namespace {

constexpr uint16_t kVendorIntel = 0x8086;
constexpr uint16_t kDeviceFirst = 0x9d60;
constexpr uint16_t kDeviceLast = 0x9d65;
constexpr int kMaxControllers = 6;

constexpr uint32_t kRegCon = 0x00;
constexpr uint32_t kRegTar = 0x04;
constexpr uint32_t kRegData = 0x10;
constexpr uint32_t kRegSsHcnt = 0x14;
constexpr uint32_t kRegSsLcnt = 0x18;
constexpr uint32_t kRegFsHcnt = 0x1c;
constexpr uint32_t kRegFsLcnt = 0x20;
constexpr uint32_t kRegIntrMask = 0x30;
constexpr uint32_t kRegRawIntr = 0x34;
constexpr uint32_t kRegRxTl = 0x38;
constexpr uint32_t kRegTxTl = 0x3c;
constexpr uint32_t kRegClrIntr = 0x40;
constexpr uint32_t kRegClrTxAbrt = 0x54;
constexpr uint32_t kRegEnable = 0x6c;
constexpr uint32_t kRegStatus = 0x70;
constexpr uint32_t kRegTxflr = 0x74;
constexpr uint32_t kRegRxflr = 0x78;
constexpr uint32_t kRegTxAbrtSource = 0x80;
constexpr uint32_t kRegEnableStatus = 0x9c;
constexpr uint32_t kRegCompParam1 = 0xf4;
constexpr uint32_t kRegCompVersion = 0xf8;
constexpr uint32_t kRegCompType = 0xfc;
constexpr uint32_t kRegLpssResets = 0x204;

constexpr uint32_t kCompTypeDw = 0x44570140;
constexpr uint32_t kLpssResetsRelease = 0x3;

constexpr uint32_t kConMaster = 1u << 0;
constexpr uint32_t kConSpeedFast = 2u << 1;
constexpr uint32_t kConRestartEn = 1u << 5;
constexpr uint32_t kConSlaveDisable = 1u << 6;
constexpr uint32_t kConTxEmptyCtrl = 1u << 8;

constexpr uint32_t kDataRead = 1u << 8;
constexpr uint32_t kDataStop = 1u << 9;
constexpr uint32_t kDataRestart = 1u << 10;

constexpr uint32_t kIntrTxAbrt = 1u << 6;
constexpr uint32_t kStatusActivity = 1u << 0;
constexpr uint32_t kStatusTfe = 1u << 2;
constexpr uint32_t kAbrtAddrNoAck = 1u << 0;

constexpr uint32_t kTimeoutMs = 100;

struct Controller {
  const PciDevice* pci;
  volatile uint8_t* regs;
  bool ready;
  uint32_t pm_state;
  uint32_t resets;
  uint32_t comp_version;
  uint32_t comp_type;
  uint32_t tx_depth;
  uint32_t rx_depth;
};

Controller g_ctrl[kMaxControllers];
int g_count = 0;
Mutex g_mutex;
bool g_scanned = false;

uint32_t Read(const Controller& c, uint32_t off) {
  return *reinterpret_cast<volatile uint32_t*>(c.regs + off);
}

void Write(const Controller& c, uint32_t off, uint32_t v) {
  *reinterpret_cast<volatile uint32_t*>(c.regs + off) = v;
}

uint64_t Deadline() {
  return TimerGetTicks() + kTimeoutMs * TimerFrequency() / 1000 + 1;
}

void Scan() {
  if (g_scanned) {
    return;
  }
  g_scanned = true;
  for (int i = 0; i < PciDeviceCount() && g_count < kMaxControllers; ++i) {
    const PciDevice& d = PciDeviceAt(i);
    if (d.vendor_id == kVendorIntel && d.device_id >= kDeviceFirst &&
        d.device_id <= kDeviceLast) {
      g_ctrl[g_count++].pci = &d;
    }
  }
}

bool SetEnabled(const Controller& c, bool on) {
  const uint64_t deadline = Deadline();
  Write(c, kRegEnable, on ? 1 : 0);
  while (TimerGetTicks() < deadline) {
    if ((Read(c, kRegEnableStatus) & 1) == (on ? 1u : 0u)) {
      return true;
    }
  }
  return false;
}

bool Bringup(Controller& c) {
  const PciDevice& d = *c.pci;
  const PciBar& bar = d.bars[0];
  if (bar.type != PciBarType::kMemory || bar.base == 0 || bar.size < 0x1000) {
    return false;
  }
  PciEnableMemoryAndBusMaster(d);
  const uint8_t pm = PciFindCapability(d, 0x01);
  if (pm != 0) {
    const uint16_t pmcsr =
        PciRead16(d.segment, d.bus, d.device, d.function, pm + 4);
    c.pm_state = pmcsr & 3;
    if (c.pm_state != 0) {
      PciWrite16(d.segment, d.bus, d.device, d.function, pm + 4,
                 pmcsr & ~3u);
      SleepMs(10);
    }
  }
  c.regs = static_cast<volatile uint8_t*>(MapMmio(bar.base, bar.size));
  if (c.regs == nullptr) {
    return false;
  }
  Write(c, kRegLpssResets, kLpssResetsRelease);
  c.resets = Read(c, kRegLpssResets);
  c.comp_type = Read(c, kRegCompType);
  c.comp_version = Read(c, kRegCompVersion);
  if (c.comp_type != kCompTypeDw) {
    return false;
  }
  const uint32_t param = Read(c, kRegCompParam1);
  c.rx_depth = ((param >> 8) & 0xff) + 1;
  c.tx_depth = ((param >> 16) & 0xff) + 1;
  if (!SetEnabled(c, false)) {
    return false;
  }

  constexpr uint32_t kClkKhz = kI2cInputClockHz / 1000;
  constexpr uint32_t kSsHcnt = kClkKhz * 4000 / 1000000 + 1;
  constexpr uint32_t kSsLcnt = kClkKhz * 4700 / 1000000 + 1;
  constexpr uint32_t kFsHcnt = kClkKhz * 600 / 1000000 + 1;
  constexpr uint32_t kFsLcnt = kClkKhz * 1300 / 1000000 + 1;
  static_assert(kI2cBusHz == 400000, "SCL counts are computed for 400 kHz");
  Write(c, kRegSsHcnt, kSsHcnt);
  Write(c, kRegSsLcnt, kSsLcnt);
  Write(c, kRegFsHcnt, kFsHcnt);
  Write(c, kRegFsLcnt, kFsLcnt);
  Write(c, kRegCon, kConMaster | kConSpeedFast | kConRestartEn |
                        kConSlaveDisable | kConTxEmptyCtrl);
  Write(c, kRegIntrMask, 0);
  Write(c, kRegRxTl, 0);
  Write(c, kRegTxTl, 0);
  return true;
}

Controller* Open(int ctrl, I2cResult* result) {
  Scan();
  if (ctrl < 0 || ctrl >= g_count) {
    *result = I2cResult::kNoController;
    return nullptr;
  }
  Controller& c = g_ctrl[ctrl];
  if (!c.ready) {
    if (!Bringup(c)) {
      *result = I2cResult::kInitFailed;
      return nullptr;
    }
    c.ready = true;
  }
  *result = I2cResult::kOk;
  return &c;
}

I2cResult Abort(const Controller& c, uint32_t* abort_src) {
  const uint32_t src = Read(c, kRegTxAbrtSource);
  Read(c, kRegClrTxAbrt);
  *abort_src = src;
  return (src & kAbrtAddrNoAck) != 0 ? I2cResult::kNoAck : I2cResult::kAbort;
}

}  // namespace

const char* I2cResultName(I2cResult r) {
  switch (r) {
    case I2cResult::kOk:
      return "ok";
    case I2cResult::kNoController:
      return "no controller";
    case I2cResult::kInitFailed:
      return "controller init failed";
    case I2cResult::kNoAck:
      return "no ack";
    case I2cResult::kAbort:
      return "transfer aborted";
    case I2cResult::kTimeout:
      return "timeout";
  }
  return "";
}

int I2cControllerCount() {
  MutexLock lock(g_mutex);
  Scan();
  return g_count;
}

I2cResult I2cGetInfo(int ctrl, I2cInfo* info) {
  MutexLock lock(g_mutex);
  I2cResult result;
  Controller* c = Open(ctrl, &result);
  if (result == I2cResult::kNoController) {
    return result;
  }
  const Controller& cc = g_ctrl[ctrl];
  const PciDevice& d = *cc.pci;
  info->bus = d.bus;
  info->device = d.device;
  info->function = d.function;
  info->device_id = d.device_id;
  info->bar0 = d.bars[0].base;
  info->bar0_size = d.bars[0].size;
  info->pm_state = cc.pm_state;
  info->resets = cc.resets;
  info->comp_version = cc.comp_version;
  info->comp_type = cc.comp_type;
  info->tx_depth = cc.tx_depth;
  info->rx_depth = cc.rx_depth;
  info->ready = c != nullptr;
  return result;
}

I2cResult I2cTransfer(int ctrl, uint8_t addr, const uint8_t* wbuf,
                      uint32_t wlen, uint8_t* rbuf, uint32_t rlen,
                      uint32_t* abort_src) {
  MutexLock lock(g_mutex);
  I2cResult result;
  Controller* c = Open(ctrl, &result);
  if (c == nullptr) {
    return result;
  }
  const uint32_t total = wlen + rlen;
  if (total == 0 || !SetEnabled(*c, false)) {
    return I2cResult::kInitFailed;
  }
  Write(*c, kRegTar, addr);
  if (!SetEnabled(*c, true)) {
    return I2cResult::kInitFailed;
  }
  Read(*c, kRegClrIntr);

  const uint64_t deadline = Deadline();
  uint32_t issued = 0;
  uint32_t received = 0;
  while (received < rlen || issued < total) {
    if ((Read(*c, kRegRawIntr) & kIntrTxAbrt) != 0) {
      return Abort(*c, abort_src);
    }
    while (issued < total && Read(*c, kRegTxflr) < c->tx_depth &&
           (issued < wlen || issued - wlen - received < c->rx_depth)) {
      uint32_t word;
      if (issued < wlen) {
        word = wbuf[issued];
      } else {
        word = kDataRead | (issued == wlen && wlen > 0 ? kDataRestart : 0);
      }
      if (issued == total - 1) {
        word |= kDataStop;
      }
      Write(*c, kRegData, word);
      ++issued;
    }
    while (received < rlen && Read(*c, kRegRxflr) > 0) {
      rbuf[received++] = static_cast<uint8_t>(Read(*c, kRegData));
    }
    if (TimerGetTicks() >= deadline) {
      return I2cResult::kTimeout;
    }
  }
  while ((Read(*c, kRegStatus) & kStatusActivity) != 0 ||
         (Read(*c, kRegStatus) & kStatusTfe) == 0) {
    if ((Read(*c, kRegRawIntr) & kIntrTxAbrt) != 0) {
      return Abort(*c, abort_src);
    }
    if (TimerGetTicks() >= deadline) {
      return I2cResult::kTimeout;
    }
  }
  if ((Read(*c, kRegRawIntr) & kIntrTxAbrt) != 0) {
    return Abort(*c, abort_src);
  }
  return I2cResult::kOk;
}
