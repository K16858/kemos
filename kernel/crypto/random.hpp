#pragma once

#include <cstddef>
#include <cstdint>

struct RandomStatus {
  bool seeded;
  bool rdseed;
  bool rdrand;
  uint32_t entropy_bits;
  uint64_t reseeds;
};

// Collects the boot-time seed (RDSEED/RDRAND when CPUID reports them, TSC
// jitter, RTC) and starts the pool. Must run after the RTC is readable.
void InitializeRandom();

// Mixes the TSC at an externally timed event (device interrupt) into the pool
// and credits one bit. Safe in interrupt context.
void RandomAddInterruptTiming();

// Fills buf with ChaCha20 CSPRNG output. Returns false (buf untouched) while
// the pool is not seeded. Interrupt-safe via InterruptGuard.
bool RandomBytes(uint8_t* buf, size_t len);

RandomStatus RandomGetStatus();
