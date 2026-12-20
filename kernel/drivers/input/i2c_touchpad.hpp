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

// Bounded probe at boot; power-up and polling run in a task.
void InitializeI2cTouchpad();
I2cTouchpadStatus I2cTouchpadGetStatus();
