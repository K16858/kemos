#pragma once

#include <cstdint>

// Intel LPSS (Sunrise Point-LP, 8086:9d60-9d65) DesignWare I2C master, polling.
// Controllers are brought up on first use, never at boot.
constexpr uint32_t kI2cInputClockHz = 120000000;
constexpr uint32_t kI2cBusHz = 400000;

enum class I2cResult : uint8_t {
  kOk,
  kNoController,
  kInitFailed,
  kNoAck,
  kAbort,
  kTimeout,
};

const char* I2cResultName(I2cResult r);

struct I2cInfo {
  uint8_t bus;
  uint8_t device;
  uint8_t function;
  uint16_t device_id;
  uint64_t bar0;
  uint64_t bar0_size;
  uint32_t pm_state;
  uint32_t resets;
  uint32_t comp_version;
  uint32_t comp_type;
  uint32_t tx_depth;
  uint32_t rx_depth;
  bool ready;
};

int I2cControllerCount();
// Brings the controller up if needed and fills info (partly filled on failure).
I2cResult I2cGetInfo(int ctrl, I2cInfo* info);

// Writes wlen bytes, then (after a repeated start) reads rlen bytes. Either
// may be zero. abort_src receives IC_TX_ABRT_SOURCE on kNoAck/kAbort.
I2cResult I2cTransfer(int ctrl, uint8_t addr, const uint8_t* wbuf,
                      uint32_t wlen, uint8_t* rbuf, uint32_t rlen,
                      uint32_t* abort_src);
