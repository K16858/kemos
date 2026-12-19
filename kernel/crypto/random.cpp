#include "crypto/random.hpp"

#include "cpu/interrupt_guard.hpp"
#include "drivers/rtc.hpp"
#include "interrupt/timer.hpp"

// Entropy estimate (deliberately conservative, bits are credited, not proven):
//  - RDSEED: 256 bits when four 64-bit draws succeed.
//  - RDRAND only: 128 bits for four draws (DRBG output, not a raw source).
//  - TSC jitter: each boot sample times a CPUID (a serializing, variable
//    latency instruction) and mixes the delta; 1/4 bit credited per sample.
//  - Device interrupt arrival times: 1 bit per event.
//  - Timer ticks and RTC time are mixed but credited 0 (they are derived from
//    the same clock as the TSC, or are guessable).
// The pool counts as seeded at 256 credited bits.
namespace {

constexpr uint32_t kSeededBits = 256;
constexpr size_t kPoolWords = 8;
constexpr int kJitterSamples = 1024;
constexpr uint32_t kJitterSamplesPerBit = 4;
constexpr uint32_t kReseedEvents = 32;

struct Pool {
  uint64_t word[kPoolWords];
  size_t next;
  uint32_t credit;
  uint32_t events;
  uint32_t jitter_samples;
};

Pool g_pool;
uint32_t g_key[8];
uint64_t g_counter;
uint64_t g_reseeds;
bool g_seeded;
bool g_rdseed;
bool g_rdrand;

uint32_t Rotl(uint32_t v, int n) { return (v << n) | (v >> (32 - n)); }
uint64_t Rotl64(uint64_t v, int n) { return (v << n) | (v >> (64 - n)); }

uint64_t ReadTsc() {
  uint32_t lo;
  uint32_t hi;
  __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
  return (static_cast<uint64_t>(hi) << 32) | lo;
}

void Cpuid(uint32_t leaf, uint32_t sub, uint32_t& ebx, uint32_t& ecx) {
  uint32_t eax = leaf;
  uint32_t edx;
  ebx = 0;
  ecx = sub;
  __asm__ volatile("cpuid" : "+a"(eax), "+b"(ebx), "+c"(ecx), "=d"(edx));
}

void QuarterRound(uint32_t* x, int a, int b, int c, int d) {
  x[a] += x[b];
  x[d] = Rotl(x[d] ^ x[a], 16);
  x[c] += x[d];
  x[b] = Rotl(x[b] ^ x[c], 12);
  x[a] += x[b];
  x[d] = Rotl(x[d] ^ x[a], 8);
  x[c] += x[d];
  x[b] = Rotl(x[b] ^ x[c], 7);
}

// RFC 8439 block function: 256-bit key, 96-bit nonce, 32-bit counter.
void ChaCha20Block(const uint32_t key[8], uint32_t counter,
                   const uint32_t nonce[3], uint32_t out[16]) {
  uint32_t s[16] = {0x61707865, 0x3320646e, 0x79622d32, 0x6b206574};
  for (int i = 0; i < 8; ++i) {
    s[4 + i] = key[i];
  }
  s[12] = counter;
  for (int i = 0; i < 3; ++i) {
    s[13 + i] = nonce[i];
  }
  for (int i = 0; i < 16; ++i) {
    out[i] = s[i];
  }
  for (int round = 0; round < 10; ++round) {
    QuarterRound(out, 0, 4, 8, 12);
    QuarterRound(out, 1, 5, 9, 13);
    QuarterRound(out, 2, 6, 10, 14);
    QuarterRound(out, 3, 7, 11, 15);
    QuarterRound(out, 0, 5, 10, 15);
    QuarterRound(out, 1, 6, 11, 12);
    QuarterRound(out, 2, 7, 8, 13);
    QuarterRound(out, 3, 4, 9, 14);
  }
  for (int i = 0; i < 16; ++i) {
    out[i] += s[i];
  }
}

void PoolMix(uint64_t value) {
  uint64_t& w = g_pool.word[g_pool.next];
  w = Rotl64(w + value + 0x9e3779b97f4a7c15ull, 27) ^
      g_pool.word[(g_pool.next + 1) % kPoolWords];
  g_pool.next = (g_pool.next + 1) % kPoolWords;
}

void PoolCredit(uint32_t bits) {
  g_pool.credit = g_pool.credit + bits > kSeededBits ? kSeededBits
                                                     : g_pool.credit + bits;
  if (g_pool.credit >= kSeededBits) {
    g_seeded = true;
  }
}

// key' = first half of ChaCha20(key ^ pool-fold, nonce from the pool).
void Reseed() {
  uint32_t k[8];
  uint32_t nonce[3];
  uint32_t out[16];
  for (size_t i = 0; i < kPoolWords; ++i) {
    k[i] = g_key[i] ^ static_cast<uint32_t>(g_pool.word[i]) ^
           static_cast<uint32_t>(g_pool.word[(i + 3) % kPoolWords] >> 32);
  }
  for (int i = 0; i < 3; ++i) {
    nonce[i] = static_cast<uint32_t>(g_pool.word[i] >> 32) ^ ++g_reseeds;
  }
  ChaCha20Block(k, 0, nonce, out);
  for (int i = 0; i < 8; ++i) {
    g_key[i] = out[i];
  }
  g_pool.events = 0;
}

bool HardwareDraw(bool seed, uint64_t& value) {
  for (int attempt = 0; attempt < 10; ++attempt) {
    uint8_t ok;
    if (seed) {
      __asm__ volatile("rdseed %0; setc %1" : "=r"(value), "=qm"(ok)::"cc");
    } else {
      __asm__ volatile("rdrand %0; setc %1" : "=r"(value), "=qm"(ok)::"cc");
    }
    if (ok) {
      return true;
    }
  }
  return false;
}

bool HardwareSeed(bool seed) {
  for (int i = 0; i < 4; ++i) {
    uint64_t v;
    if (!HardwareDraw(seed, v)) {
      return false;
    }
    PoolMix(v);
  }
  return true;
}

void CollectJitter() {
  uint64_t prev = ReadTsc();
  for (int i = 0; i < kJitterSamples; ++i) {
    uint32_t ebx;
    uint32_t ecx;
    Cpuid(0, 0, ebx, ecx);
    const uint64_t now = ReadTsc();
    PoolMix(now - prev);
    prev = now;
    if (++g_pool.jitter_samples % kJitterSamplesPerBit == 0) {
      PoolCredit(1);
    }
  }
}

}  // namespace

void InitializeRandom() {
  uint32_t ebx;
  uint32_t ecx;
  Cpuid(1, 0, ebx, ecx);
  g_rdrand = (ecx >> 30) & 1;
  Cpuid(7, 0, ebx, ecx);
  g_rdseed = (ebx >> 18) & 1;

  InterruptGuard guard;
  if (g_rdseed && HardwareSeed(true)) {
    PoolCredit(kSeededBits);
  } else if (g_rdrand && HardwareSeed(false)) {
    PoolCredit(kSeededBits / 2);
  }
  CollectJitter();
  PoolMix(DateTimeToUnix(ReadRtc()));
  PoolMix(ReadTsc());
  Reseed();
}

void RandomAddInterruptTiming() {
  InterruptGuard guard;
  PoolMix(ReadTsc());
  ++g_pool.events;
  PoolCredit(1);
}

bool RandomBytes(uint8_t* buf, size_t len) {
  size_t done = 0;
  do {
    InterruptGuard guard;
    if (!g_seeded) {
      return false;
    }
    if (g_pool.events >= kReseedEvents) {
      Reseed();
    }
    const uint32_t nonce[3] = {static_cast<uint32_t>(g_counter),
                               static_cast<uint32_t>(g_counter >> 32), 0};
    ++g_counter;
    uint32_t block[16];
    ChaCha20Block(g_key, 0, nonce, block);
    // fast key erasure: the first 256 bits become the next key
    for (int i = 0; i < 8; ++i) {
      g_key[i] = block[i];
    }
    for (size_t i = 0; i < 32 && done < len; ++i, ++done) {
      buf[done] = static_cast<uint8_t>(block[8 + i / 4] >> (8 * (i % 4)));
    }
  } while (done < len);
  return true;
}

RandomStatus RandomGetStatus() {
  InterruptGuard guard;
  return {g_seeded, g_rdseed, g_rdrand, g_pool.credit, g_reseeds};
}
