#pragma once

#include <cstdint>

struct I2cTouchpadStatus {
  const char* state;
  int ctrl;
  uint8_t addr;
  uint16_t vendor;
  uint16_t product;
  uint64_t read_errors;
};

// Probes in a task: nothing blocks the boot when no controller or device exists.
void InitializeI2cTouchpad();
I2cTouchpadStatus I2cTouchpadGetStatus();
