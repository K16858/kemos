#pragma once

#include <cstdint>

#include "drivers/i2c_dw.hpp"

constexpr uint32_t kI2cHidDescLen = 30;
constexpr uint32_t kI2cHidMaxInput = 64;
constexpr uint32_t kI2cHidMaxReportDesc = 1024;
constexpr uint16_t kI2cHidDescRegs[2] = {0x0001, 0x0020};

struct I2cHidDesc {
  uint16_t bcd_version;
  uint16_t report_desc_len;
  uint16_t report_desc_reg;
  uint16_t input_reg;
  uint16_t max_input_len;
  uint16_t output_reg;
  uint16_t max_output_len;
  uint16_t command_reg;
  uint16_t data_reg;
  uint16_t vendor;
  uint16_t product;
  uint16_t version;
};

uint16_t I2cHidLe16(const uint8_t* p);
I2cResult I2cHidReadReg(int ctrl, uint8_t addr, uint16_t reg, uint8_t* buf,
                        uint32_t len);
// raw receives kI2cHidDescLen bytes; false if they are not a HID descriptor.
bool I2cHidDecodeDesc(const uint8_t* raw, I2cHidDesc* desc);
I2cResult I2cHidSetPowerOn(int ctrl, uint8_t addr, const I2cHidDesc& desc);
I2cResult I2cHidReset(int ctrl, uint8_t addr, const I2cHidDesc& desc);
// Reads one input report into buf (at least min(max_input_len, 64) bytes).
// Returns the report length including the 2 length bytes, 0 if none pending.
I2cResult I2cHidReadInput(int ctrl, uint8_t addr, const I2cHidDesc& desc,
                          uint8_t* buf, uint32_t* len);
