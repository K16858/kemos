#pragma once

#include <cstdint>

struct HidField {
  bool present;
  bool is_signed;
  uint8_t bit_size;
  uint16_t bit_offset;
};

// Bit offsets count from the first byte after the report ID.
struct HidMouse {
  uint8_t report_id;
  uint8_t button_count;
  uint16_t button_offset;
  HidField x;
  HidField y;
  HidField wheel;
  uint16_t needed_bits;
};

enum class HidParseResult : uint8_t { kOk, kMalformed, kNoMouse };

struct HidMouseSample {
  int dx;
  int dy;
  int wheel;
  uint8_t buttons;
};

// Finds the first Generic Desktop Mouse application collection.
HidParseResult HidParseMouse(const uint8_t* desc, uint32_t len, HidMouse* out);
// report starts at the report ID byte (or the data when report_id is 0).
bool HidDecodeMouse(const HidMouse& mouse, const uint8_t* report, uint32_t len,
                    HidMouseSample* out);
