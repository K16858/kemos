#include "drivers/i2c_dw.hpp"
#include "interrupt/timer.hpp"
#include "shell/command.hpp"

namespace {

constexpr uint32_t kHidDescLen = 30;
constexpr uint32_t kMaxReport = 64;
constexpr uint32_t kMaxReportDesc = 1024;
constexpr int kMaxReports = 8;
constexpr uint32_t kReportWaitMs = 3000;
constexpr uint8_t kAddrFirst = 0x08;
constexpr uint8_t kAddrLast = 0x77;

bool ParseNumber(const char* s, unsigned base, uint32_t* out) {
  if (base == 16 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
    s += 2;
  }
  if (*s == '\0') {
    return false;
  }
  uint32_t v = 0;
  for (; *s != '\0' && *s != ' '; ++s) {
    uint32_t d;
    if (*s >= '0' && *s <= '9') {
      d = static_cast<uint32_t>(*s - '0');
    } else if (base == 16 && *s >= 'a' && *s <= 'f') {
      d = static_cast<uint32_t>(*s - 'a') + 10;
    } else if (base == 16 && *s >= 'A' && *s <= 'F') {
      d = static_cast<uint32_t>(*s - 'A') + 10;
    } else {
      return false;
    }
    if (v > 0xfffff) {
      return false;
    }
    v = v * base + d;
  }
  *out = v;
  return true;
}

const char* NextToken(const char* s) {
  while (*s != '\0' && *s != ' ') {
    ++s;
  }
  while (*s == ' ') {
    ++s;
  }
  return s;
}

void HexLine(char* dst, const uint8_t* data, uint32_t len) {
  static const char kHex[] = "0123456789abcdef";
  for (uint32_t i = 0; i < len; ++i) {
    dst[3 * i] = kHex[data[i] >> 4];
    dst[3 * i + 1] = kHex[data[i] & 0xf];
    dst[3 * i + 2] = ' ';
  }
  dst[len == 0 ? 0 : 3 * len - 1] = '\0';
}

uint16_t Le16(const uint8_t* p) {
  return static_cast<uint16_t>(p[0] | (p[1] << 8));
}

I2cResult ReadReg(int ctrl, uint8_t addr, uint16_t reg, uint8_t* buf,
                  uint32_t len) {
  const uint8_t w[2] = {static_cast<uint8_t>(reg), static_cast<uint8_t>(reg >> 8)};
  uint32_t abrt;
  return I2cTransfer(ctrl, addr, w, 2, buf, len, &abrt);
}

Status CmdI2cScan(const char* args, Output& out) {
  uint32_t only = 0;
  const bool one = args[0] != '\0';
  if (one && (!ParseNumber(args, 10, &only) || *NextToken(args) != '\0')) {
    return UsageError();
  }
  if (one && only >= static_cast<uint32_t>(I2cControllerCount())) {
    return Failure("no such controller", ErrorKind::kNoDevice);
  }

  out.BeginArray("controllers");
  for (int i = 0; i < I2cControllerCount(); ++i) {
    I2cInfo info = {};
    const I2cResult r = I2cGetInfo(i, &info);
    out.BeginObject();
    out.Uint("index", i);
    out.Uint("bus", info.bus);
    out.Uint("device", info.device);
    out.Uint("function", info.function);
    out.Hex("device_id", info.device_id);
    out.Hex("bar0", info.bar0);
    out.Hex("bar0_size", info.bar0_size);
    out.Uint("pm_state", info.pm_state);
    out.Hex("lpss_resets", info.resets);
    out.Hex("comp_type", info.comp_type);
    out.Hex("comp_version", info.comp_version);
    out.Uint("tx_depth", info.tx_depth);
    out.Uint("rx_depth", info.rx_depth);
    out.Bool("ready", info.ready);
    out.Str("status", I2cResultName(r));
    out.EndObject();
  }
  out.EndArray();

  out.BeginArray("acks");
  for (int i = 0; i < I2cControllerCount(); ++i) {
    if (one && i != static_cast<int>(only)) {
      continue;
    }
    for (uint8_t addr = kAddrFirst; addr <= kAddrLast; ++addr) {
      uint8_t byte;
      uint32_t abrt;
      const I2cResult r = I2cTransfer(i, addr, nullptr, 0, &byte, 1, &abrt);
      if (r == I2cResult::kInitFailed || r == I2cResult::kNoController) {
        break;
      }
      if (r != I2cResult::kNoAck) {
        out.BeginObject();
        out.Uint("ctrl", i);
        out.Hex("addr", addr);
        out.Str("result", I2cResultName(r));
        out.Hex("abort_src", r == I2cResult::kAbort ? abrt : 0);
        out.EndObject();
      }
    }
  }
  out.EndArray();
  return Ok();
}

Status CmdI2cHid(const char* args, Output& out) {
  uint32_t ctrl;
  uint32_t addr;
  uint32_t hidreg = 0;
  const char* p = args;
  if (!ParseNumber(p, 10, &ctrl)) {
    return UsageError();
  }
  p = NextToken(p);
  if (!ParseNumber(p, 16, &addr) || addr < kAddrFirst || addr > kAddrLast) {
    return UsageError();
  }
  p = NextToken(p);
  const bool given = *p != '\0';
  if (given && (!ParseNumber(p, 16, &hidreg) || hidreg > 0xffff ||
                *NextToken(p) != '\0')) {
    return UsageError();
  }
  I2cInfo info = {};
  const I2cResult ir = I2cGetInfo(static_cast<int>(ctrl), &info);
  if (ir != I2cResult::kOk) {
    return Failure(I2cResultName(ir), ErrorKind::kNoDevice);
  }

  static uint8_t desc[2][kHidDescLen];
  static char line[3 * kMaxReportDesc];
  const uint16_t regs[2] = {0x0020, 0x0001};
  I2cResult dr[2];
  int pick = -1;
  out.BeginArray("descriptors");
  for (int i = 0; i < 2; ++i) {
    if (given && i == 1) {
      break;
    }
    const uint16_t reg = given ? static_cast<uint16_t>(hidreg) : regs[i];
    dr[i] = ReadReg(ctrl, addr, reg, desc[i], kHidDescLen);
    out.BeginObject();
    out.Hex("reg", reg);
    out.Str("result", I2cResultName(dr[i]));
    if (dr[i] == I2cResult::kOk) {
      HexLine(line, desc[i], kHidDescLen);
      out.Str("raw", line);
      if (pick < 0 && Le16(desc[i]) == kHidDescLen) {
        pick = i;
      }
    }
    out.EndObject();
  }
  out.EndArray();
  if (pick < 0) {
    out.Str("hid", "no valid HID descriptor");
    return Ok();
  }

  const uint8_t* d = desc[pick];
  const uint16_t cmd_reg = Le16(d + 16);
  const uint16_t in_reg = Le16(d + 8);
  uint32_t in_len = Le16(d + 10);
  const uint32_t rd_len = Le16(d + 4);
  out.BeginObject("hid");
  out.Hex("bcd_version", Le16(d + 2));
  out.Uint("report_desc_len", rd_len);
  out.Hex("report_desc_reg", Le16(d + 6));
  out.Hex("input_reg", in_reg);
  out.Uint("max_input_len", in_len);
  out.Hex("output_reg", Le16(d + 12));
  out.Uint("max_output_len", Le16(d + 14));
  out.Hex("command_reg", cmd_reg);
  out.Hex("data_reg", Le16(d + 18));
  out.Hex("vendor", Le16(d + 20));
  out.Hex("product", Le16(d + 22));
  out.Hex("version", Le16(d + 24));
  out.EndObject();

  if (rd_len > 0 && rd_len <= kMaxReportDesc) {
    static uint8_t rd[kMaxReportDesc];
    const I2cResult r = ReadReg(ctrl, addr, Le16(d + 6), rd, rd_len);
    out.Str("report_desc_result", I2cResultName(r));
    if (r == I2cResult::kOk) {
      HexLine(line, rd, rd_len);
      out.Str("report_desc", line);
    }
  }

  uint32_t abrt;
  const uint8_t power_on[4] = {static_cast<uint8_t>(cmd_reg),
                               static_cast<uint8_t>(cmd_reg >> 8), 0x00, 0x08};
  const uint8_t reset[4] = {static_cast<uint8_t>(cmd_reg),
                            static_cast<uint8_t>(cmd_reg >> 8), 0x00, 0x01};
  out.Str("set_power",
          I2cResultName(I2cTransfer(ctrl, addr, power_on, 4, nullptr, 0, &abrt)));
  out.Str("reset",
          I2cResultName(I2cTransfer(ctrl, addr, reset, 4, nullptr, 0, &abrt)));
  SleepMs(100);

  if (in_len > kMaxReport) {
    in_len = kMaxReport;
  }
  uint32_t empty = 0;
  uint32_t errors = 0;
  int shown = 0;
  I2cResult last = I2cResult::kOk;
  const uint64_t end = TimerGetTicks() + kReportWaitMs * TimerFrequency() / 1000;
  out.BeginArray("reports");
  while (TimerGetTicks() < end && shown < kMaxReports) {
    uint8_t buf[kMaxReport];
    const I2cResult r = I2cTransfer(ctrl, addr, nullptr, 0, buf, in_len, &abrt);
    if (r != I2cResult::kOk) {
      ++errors;
      last = r;
    } else if (Le16(buf) <= 2) {
      ++empty;
    } else {
      HexLine(line, buf, Le16(buf) < in_len ? Le16(buf) : in_len);
      out.Str(nullptr, line);
      ++shown;
    }
    SleepMs(5);
  }
  out.EndArray();
  out.Uint("empty_reads", empty);
  out.Uint("failed_reads", errors);
  out.Str("last_read_error", I2cResultName(last));
  return Ok();
}

const Command kCommands[] = {
    {"i2cscan", "list LPSS I2C controllers and probe for devices",
     "i2cscan [ctrl]", CmdI2cScan},
    {"i2chid", "read HID-over-I2C descriptors and input reports",
     "i2chid <ctrl> <addr hex> [hidreg hex]", CmdI2cHid},
};

}  // namespace

const CommandTable kI2cCommands = {kCommands,
                                   sizeof(kCommands) / sizeof(kCommands[0])};
