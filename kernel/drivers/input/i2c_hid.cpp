#include "drivers/input/i2c_hid.hpp"

namespace {

constexpr uint8_t kOpcodeReset = 0x01;
constexpr uint8_t kOpcodePower = 0x08;

I2cResult SendCommand(int ctrl, uint8_t addr, const I2cHidDesc& desc,
                      uint8_t opcode) {
  const uint8_t cmd[4] = {static_cast<uint8_t>(desc.command_reg),
                          static_cast<uint8_t>(desc.command_reg >> 8), 0x00,
                          opcode};
  uint32_t abrt;
  return I2cTransfer(ctrl, addr, cmd, 4, nullptr, 0, &abrt);
}

}  // namespace

uint16_t I2cHidLe16(const uint8_t* p) {
  return static_cast<uint16_t>(p[0] | (p[1] << 8));
}

I2cResult I2cHidReadReg(int ctrl, uint8_t addr, uint16_t reg, uint8_t* buf,
                        uint32_t len) {
  const uint8_t w[2] = {static_cast<uint8_t>(reg),
                        static_cast<uint8_t>(reg >> 8)};
  uint32_t abrt;
  return I2cTransfer(ctrl, addr, w, 2, buf, len, &abrt);
}

bool I2cHidDecodeDesc(const uint8_t* raw, I2cHidDesc* desc) {
  if (I2cHidLe16(raw) != kI2cHidDescLen) {
    return false;
  }
  desc->bcd_version = I2cHidLe16(raw + 2);
  desc->report_desc_len = I2cHidLe16(raw + 4);
  desc->report_desc_reg = I2cHidLe16(raw + 6);
  desc->input_reg = I2cHidLe16(raw + 8);
  desc->max_input_len = I2cHidLe16(raw + 10);
  desc->output_reg = I2cHidLe16(raw + 12);
  desc->max_output_len = I2cHidLe16(raw + 14);
  desc->command_reg = I2cHidLe16(raw + 16);
  desc->data_reg = I2cHidLe16(raw + 18);
  desc->vendor = I2cHidLe16(raw + 20);
  desc->product = I2cHidLe16(raw + 22);
  desc->version = I2cHidLe16(raw + 24);
  return true;
}

I2cResult I2cHidSetPowerOn(int ctrl, uint8_t addr, const I2cHidDesc& desc) {
  return SendCommand(ctrl, addr, desc, kOpcodePower);
}

I2cResult I2cHidReset(int ctrl, uint8_t addr, const I2cHidDesc& desc) {
  return SendCommand(ctrl, addr, desc, kOpcodeReset);
}

I2cResult I2cHidReadInput(int ctrl, uint8_t addr, const I2cHidDesc& desc,
                          uint8_t* buf, uint32_t* len) {
  const uint32_t want = desc.max_input_len < kI2cHidMaxInput
                            ? desc.max_input_len
                            : kI2cHidMaxInput;
  uint32_t abrt;
  const I2cResult r = I2cTransfer(ctrl, addr, nullptr, 0, buf, want, &abrt);
  if (r != I2cResult::kOk) {
    return r;
  }
  const uint32_t got = I2cHidLe16(buf);
  *len = got <= 2 ? 0 : (got < want ? got : want);
  return I2cResult::kOk;
}
