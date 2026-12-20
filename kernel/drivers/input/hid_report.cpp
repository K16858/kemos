#include "drivers/input/hid_report.hpp"

namespace {

constexpr int kMaxUsages = 16;
constexpr int kMaxIds = 8;
constexpr int kMaxDepth = 8;
constexpr uint32_t kMaxFieldBits = 16;

constexpr uint32_t kPageGenericDesktop = 0x01;
constexpr uint32_t kPageButton = 0x09;
constexpr uint32_t kUsageMouse = 0x02;
constexpr uint32_t kUsageX = 0x30;
constexpr uint32_t kUsageY = 0x31;
constexpr uint32_t kUsageWheel = 0x38;
constexpr uint32_t kCollectionApplication = 1;

constexpr uint32_t kInputConstant = 1u << 0;
constexpr uint32_t kInputVariable = 1u << 1;

struct Globals {
  uint32_t page;
  int32_t logical_min;
  uint32_t size;
  uint32_t count;
  uint32_t id;
};

struct Locals {
  uint32_t usages[kMaxUsages];
  uint32_t usage_count;
  uint32_t usage_min;
  uint32_t usage_max;
  bool has_range;
};

struct IdBits {
  uint32_t id;
  uint32_t bits;
};

uint32_t UsageAt(const Locals& l, uint32_t i) {
  if (l.has_range) {
    return l.usage_min + i <= l.usage_max ? l.usage_min + i : l.usage_max;
  }
  if (l.usage_count == 0) {
    return 0;
  }
  return l.usages[i < l.usage_count ? i : l.usage_count - 1];
}

void SetField(HidField* f, uint32_t offset, const Globals& g) {
  f->present = true;
  f->is_signed = g.logical_min < 0;
  f->bit_size = static_cast<uint8_t>(g.size);
  f->bit_offset = static_cast<uint16_t>(offset);
}

uint32_t GetBits(const uint8_t* data, uint32_t offset, uint32_t size) {
  uint32_t v = 0;
  for (uint32_t i = 0; i < size; ++i) {
    const uint32_t bit = offset + i;
    v |= static_cast<uint32_t>((data[bit / 8] >> (bit % 8)) & 1) << i;
  }
  return v;
}

int GetField(const HidField& f, const uint8_t* data) {
  if (!f.present) {
    return 0;
  }
  const uint32_t v = GetBits(data, f.bit_offset, f.bit_size);
  if (f.is_signed && (v >> (f.bit_size - 1)) != 0) {
    return static_cast<int>(v) - (1 << f.bit_size);
  }
  return static_cast<int>(v);
}

class Parser {
 public:
  explicit Parser(HidMouse* out) : out_(out) {}

  HidParseResult Run(const uint8_t* desc, uint32_t len) {
    *out_ = {};
    uint32_t i = 0;
    while (i < len) {
      const uint8_t prefix = desc[i++];
      if (prefix == 0xfe) {
        if (i >= len || i + 1 + desc[i] > len) {
          return HidParseResult::kMalformed;
        }
        i += 1 + desc[i];
        continue;
      }
      const uint32_t size = (prefix & 3) == 3 ? 4 : (prefix & 3);
      if (i + size > len) {
        return HidParseResult::kMalformed;
      }
      uint32_t value = 0;
      for (uint32_t b = 0; b < size; ++b) {
        value |= static_cast<uint32_t>(desc[i + b]) << (8 * b);
      }
      i += size;
      const int32_t svalue =
          size == 0 || size == 4
              ? static_cast<int32_t>(value)
              : static_cast<int32_t>(value << (32 - 8 * size)) >> (32 - 8 * size);
      const uint32_t tag = prefix >> 4;
      bool ok = true;
      switch ((prefix >> 2) & 3) {
        case 0:
          ok = Main(tag, value);
          local_ = {};
          break;
        case 1:
          Global(tag, value, svalue);
          break;
        case 2:
          Local(tag, value);
          break;
        default:
          break;
      }
      if (!ok) {
        return HidParseResult::kMalformed;
      }
    }
    if (depth_ != 0) {
      return HidParseResult::kMalformed;
    }
    if (!found_ || !out_->x.present || !out_->y.present) {
      return HidParseResult::kNoMouse;
    }
    return HidParseResult::kOk;
  }

 private:
  void Global(uint32_t tag, uint32_t value, int32_t svalue) {
    switch (tag) {
      case 0:
        global_.page = value;
        break;
      case 1:
        global_.logical_min = svalue;
        break;
      case 7:
        global_.size = value;
        break;
      case 8:
        global_.id = value;
        break;
      case 9:
        global_.count = value;
        break;
    }
  }

  void Local(uint32_t tag, uint32_t value) {
    switch (tag) {
      case 0:
        if (local_.usage_count < kMaxUsages) {
          local_.usages[local_.usage_count++] = value & 0xffff;
        }
        break;
      case 1:
        local_.usage_min = value & 0xffff;
        local_.has_range = true;
        break;
      case 2:
        local_.usage_max = value & 0xffff;
        local_.has_range = true;
        break;
    }
  }

  bool Main(uint32_t tag, uint32_t value) {
    switch (tag) {
      case 8:
        return Input(value);
      case 0xa:
        if (depth_ == kMaxDepth) {
          return false;
        }
        if (depth_ == 0 && !found_ && value == kCollectionApplication &&
            global_.page == kPageGenericDesktop &&
            UsageAt(local_, 0) == kUsageMouse) {
          found_ = true;
          in_mouse_ = true;
        }
        ++depth_;
        return true;
      case 0xc:
        if (depth_ == 0) {
          return false;
        }
        --depth_;
        if (depth_ == 0) {
          in_mouse_ = false;
        }
        return true;
      default:
        return true;
    }
  }

  bool Input(uint32_t flags) {
    IdBits* slot = nullptr;
    for (int i = 0; i < id_count_; ++i) {
      if (ids_[i].id == global_.id) {
        slot = &ids_[i];
      }
    }
    if (slot == nullptr) {
      if (id_count_ == kMaxIds) {
        return false;
      }
      slot = &ids_[id_count_++];
      *slot = {global_.id, 0};
    }
    const bool track = in_mouse_ && (flags & kInputConstant) == 0 &&
                       (flags & kInputVariable) != 0 &&
                       global_.size <= kMaxFieldBits &&
                       (!has_id_ || out_->report_id == global_.id);
    for (uint32_t i = 0; track && i < global_.count; ++i) {
      Track(UsageAt(local_, i), slot->bits + i * global_.size);
    }
    slot->bits += global_.count * global_.size;
    return true;
  }

  void Track(uint32_t usage, uint32_t offset) {
    HidField* field = nullptr;
    if (global_.page == kPageButton) {
      if (out_->button_count < 8 && global_.size == 1) {
        if (out_->button_count == 0) {
          out_->button_offset = static_cast<uint16_t>(offset);
        }
        ++out_->button_count;
        Claim(offset + 1);
      }
      return;
    }
    if (global_.page != kPageGenericDesktop) {
      return;
    }
    if (usage == kUsageX) {
      field = &out_->x;
    } else if (usage == kUsageY) {
      field = &out_->y;
    } else if (usage == kUsageWheel) {
      field = &out_->wheel;
    }
    if (field != nullptr && !field->present) {
      SetField(field, offset, global_);
      Claim(offset + global_.size);
    }
  }

  void Claim(uint32_t end) {
    has_id_ = true;
    out_->report_id = static_cast<uint8_t>(global_.id);
    if (end > out_->needed_bits) {
      out_->needed_bits = static_cast<uint16_t>(end);
    }
  }

  HidMouse* out_;
  Globals global_ = {};
  Locals local_ = {};
  IdBits ids_[kMaxIds] = {};
  int id_count_ = 0;
  int depth_ = 0;
  bool found_ = false;
  bool in_mouse_ = false;
  bool has_id_ = false;
};

}  // namespace

HidParseResult HidParseMouse(const uint8_t* desc, uint32_t len, HidMouse* out) {
  Parser parser(out);
  return parser.Run(desc, len);
}

bool HidDecodeMouse(const HidMouse& mouse, const uint8_t* report, uint32_t len,
                    HidMouseSample* out) {
  uint32_t skip = 0;
  if (mouse.report_id != 0) {
    if (len == 0 || report[0] != mouse.report_id) {
      return false;
    }
    skip = 1;
  }
  if (len < skip + (mouse.needed_bits + 7u) / 8) {
    return false;
  }
  const uint8_t* data = report + skip;
  out->dx = GetField(mouse.x, data);
  out->dy = GetField(mouse.y, data);
  out->wheel = GetField(mouse.wheel, data);
  out->buttons = mouse.button_count == 0
                     ? 0
                     : static_cast<uint8_t>(
                           GetBits(data, mouse.button_offset, mouse.button_count));
  return true;
}
