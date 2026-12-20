#include "drivers/input/i2c_touchpad.hpp"

#include "drivers/input/hid_report.hpp"
#include "drivers/input/i2c_hid.hpp"
#include "input/mouse.hpp"
#include "interrupt/timer.hpp"
#include "shell/printk.hpp"
#include "task/task.hpp"

namespace {

constexpr uint8_t kAddrs[] = {0x15, 0x2c, 0x2a, 0x20};
constexpr uint32_t kResetWaitMs = 100;
constexpr uint32_t kPollMs = 8;

I2cTouchpadStatus g_status = {"probing", 0, 0, 0, 0, 0};
I2cHidDesc g_desc;
HidMouse g_mouse;
uint8_t g_report_desc[kI2cHidMaxReportDesc];

bool ReadDesc(int ctrl, uint8_t addr) {
  uint8_t raw[kI2cHidDescLen];
  for (const uint16_t reg : kI2cHidDescRegs) {
    if (I2cHidReadReg(ctrl, addr, reg, raw, kI2cHidDescLen) == I2cResult::kOk &&
        I2cHidDecodeDesc(raw, &g_desc)) {
      return g_desc.max_input_len >= 2 &&
             g_desc.report_desc_len <= kI2cHidMaxReportDesc;
    }
  }
  return false;
}

bool Probe() {
  bool hid_seen = false;
  const int count = I2cControllerCount();
  for (int ctrl = 0; ctrl < count; ++ctrl) {
    I2cInfo info;
    if (I2cGetInfo(ctrl, &info) != I2cResult::kOk) {
      continue;
    }
    for (const uint8_t addr : kAddrs) {
      if (!ReadDesc(ctrl, addr)) {
        continue;
      }
      hid_seen = true;
      g_status.ctrl = ctrl;
      g_status.addr = addr;
      g_status.vendor = g_desc.vendor;
      g_status.product = g_desc.product;
      if (I2cHidReadReg(ctrl, addr, g_desc.report_desc_reg, g_report_desc,
                        g_desc.report_desc_len) != I2cResult::kOk ||
          HidParseMouse(g_report_desc, g_desc.report_desc_len, &g_mouse) !=
              HidParseResult::kOk) {
        printk("i2c-hid: %04x:%04x at ctrl %d addr 0x%02x has no mouse report\n",
               g_desc.vendor, g_desc.product, ctrl, addr);
        continue;
      }
      if (I2cHidSetPowerOn(ctrl, addr, g_desc) != I2cResult::kOk ||
          I2cHidReset(ctrl, addr, g_desc) != I2cResult::kOk) {
        printk("i2c-hid: %04x:%04x at ctrl %d addr 0x%02x init failed\n",
               g_desc.vendor, g_desc.product, ctrl, addr);
        continue;
      }
      SleepMs(kResetWaitMs);
      printk("i2c-hid: touchpad %04x:%04x at ctrl %d addr 0x%02x (mouse mode)\n",
             g_desc.vendor, g_desc.product, ctrl, addr);
      g_status.state = "active";
      return true;
    }
  }
  g_status.state = hid_seen ? "no usable device" : "not found";
  if (!hid_seen) {
    printk("i2c-hid: not found\n");
  }
  return false;
}

void TouchpadMain(void* /*arg*/) {
  if (!Probe()) {
    return;
  }
  uint8_t buf[kI2cHidMaxInput];
  for (;;) {
    uint32_t len;
    if (I2cHidReadInput(g_status.ctrl, g_status.addr, g_desc, buf, &len) !=
        I2cResult::kOk) {
      ++g_status.read_errors;
    } else if (len > 2) {
      HidMouseSample s;
      if (HidDecodeMouse(g_mouse, buf + 2, len - 2, &s)) {
        MouseReport(MouseSource::kI2c, s.dx, s.dy, s.buttons);
      }
    }
    SleepMs(kPollMs);
  }
}

}  // namespace

void InitializeI2cTouchpad() {
  TaskCreate("i2c-hid", TouchpadMain, nullptr);
}

I2cTouchpadStatus I2cTouchpadGetStatus() {
  return g_status;
}
