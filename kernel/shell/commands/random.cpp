#include "crypto/random.hpp"
#include "shell/command.hpp"

namespace {

constexpr unsigned kMaxBytes = 64;
constexpr unsigned kDefaultBytes = 16;

bool ParseCount(const char* s, unsigned* out) {
  if (*s == '\0') {
    return false;
  }
  unsigned v = 0;
  for (; *s != '\0'; ++s) {
    if (*s < '0' || *s > '9' || v > kMaxBytes) {
      return false;
    }
    v = v * 10 + static_cast<unsigned>(*s - '0');
  }
  *out = v;
  return v >= 1 && v <= kMaxBytes;
}

Status CmdRandom(const char* args, Output& out) {
  unsigned n = kDefaultBytes;
  if (args[0] != '\0' && !ParseCount(args, &n)) {
    return UsageError();
  }
  uint8_t bytes[kMaxBytes];
  if (!RandomBytes(bytes, n)) {
    return Failure("entropy pool not seeded", ErrorKind::kNoDevice);
  }
  static const char kHex[] = "0123456789abcdef";
  char hex[2 * kMaxBytes + 1];
  for (unsigned i = 0; i < n; ++i) {
    hex[2 * i] = kHex[bytes[i] >> 4];
    hex[2 * i + 1] = kHex[bytes[i] & 0xf];
  }
  hex[2 * n] = '\0';
  const RandomStatus s = RandomGetStatus();
  out.Text("%s\n", hex);
  out.Text("entropy %u bits, rdseed %s, rdrand %s, reseeds %lu\n",
           s.entropy_bits, s.rdseed ? "yes" : "no", s.rdrand ? "yes" : "no",
           s.reseeds);
  out.Str("hex", hex);
  out.Uint("bytes", n);
  out.Uint("entropy_bits", s.entropy_bits);
  out.Bool("rdseed", s.rdseed);
  out.Bool("rdrand", s.rdrand);
  out.Uint("reseeds", s.reseeds);
  return Ok();
}

const Command kCommands[] = {
    {"random", "random bytes from the CSPRNG (hex)", "random [bytes 1-64]",
     CmdRandom},
};

}  // namespace

const CommandTable kRandomCommands = {
    kCommands, sizeof(kCommands) / sizeof(kCommands[0])};
