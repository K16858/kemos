#include "lib/config.hpp"

#include <cstring>

#include "fs/vfs.hpp"
#include "memory/heap.hpp"

namespace {

bool IsBlank(char c) { return c == ' ' || c == '\t' || c == '\r'; }

struct Line {
  const char* key;
  size_t key_len;
  const char* value;
  size_t value_len;
};

// Calls on_line for each entry; stops with kMalformed on a bad line. `text`
// is modified in place (lines are split at '\n').
template <typename F>
ConfigStatus ForEachLine(char* text, size_t len, F on_line) {
  char* end = text + len;
  while (text < end) {
    char* eol = static_cast<char*>(memchr(text, '\n', static_cast<size_t>(end - text)));
    char* next = eol != nullptr ? eol + 1 : end;
    char* stop = eol != nullptr ? eol : end;
    while (text < stop && IsBlank(*text)) {
      ++text;
    }
    while (stop > text && IsBlank(stop[-1])) {
      --stop;
    }
    if (text < stop && *text != '#') {
      char* eq = static_cast<char*>(memchr(text, '=', static_cast<size_t>(stop - text)));
      if (eq == nullptr) {
        return ConfigStatus::kMalformed;
      }
      char* key_end = eq;
      while (key_end > text && IsBlank(key_end[-1])) {
        --key_end;
      }
      char* value = eq + 1;
      while (value < stop && IsBlank(*value)) {
        ++value;
      }
      if (key_end == text) {
        return ConfigStatus::kMalformed;
      }
      on_line(Line{text, static_cast<size_t>(key_end - text), value,
                   static_cast<size_t>(stop - value)});
    }
    text = next;
  }
  return ConfigStatus::kOk;
}

void Wipe(volatile char* p, size_t n) {
  for (size_t i = 0; i < n; ++i) {
    p[i] = 0;
  }
}

template <typename F>
ConfigStatus WithFile(F use) {
  char* buf = static_cast<char*>(KMalloc(kConfigMaxBytes));
  if (buf == nullptr) {
    return ConfigStatus::kNoMemory;
  }
  uint32_t size = 0;
  const FsError e = VfsReadFileTrusted(kConfigPath, buf, kConfigMaxBytes, &size);
  ConfigStatus status;
  if (e == FsError::kOk) {
    status = use(buf, size);
  } else if (e == FsError::kNotFound) {
    status = ConfigStatus::kNoFile;
  } else if (e == FsError::kNoSpace) {
    status = ConfigStatus::kTooLarge;
  } else {
    status = ConfigStatus::kIo;
  }
  Wipe(buf, kConfigMaxBytes);
  KFree(buf);
  return status;
}

}  // namespace

const char* ConfigStatusMessage(ConfigStatus status) {
  switch (status) {
    case ConfigStatus::kOk:
      return "ok";
    case ConfigStatus::kNoFile:
      return "no /etc/kemos.conf";
    case ConfigStatus::kIo:
      return "cannot read /etc/kemos.conf";
    case ConfigStatus::kTooLarge:
      return "/etc/kemos.conf is larger than 4096 bytes";
    case ConfigStatus::kNoMemory:
      return "out of memory";
    case ConfigStatus::kMalformed:
      return "malformed line in /etc/kemos.conf";
    case ConfigStatus::kMissing:
      return "key not set";
    case ConfigStatus::kTooLong:
      return "value too long";
  }
  return "config error";
}

ConfigStatus ConfigGet(const char* key, char* value, size_t cap) {
  const size_t key_len = strlen(key);
  bool found = false;
  bool too_long = false;
  const ConfigStatus status = WithFile([&](char* text, size_t len) {
    return ForEachLine(text, len, [&](const Line& line) {
      if (line.key_len != key_len || memcmp(line.key, key, key_len) != 0) {
        return;
      }
      too_long = line.value_len >= cap;
      if (!too_long) {
        memcpy(value, line.value, line.value_len);
        value[line.value_len] = '\0';
      }
      found = true;
    });
  });
  if (status != ConfigStatus::kOk) {
    return status;
  }
  if (!found) {
    return ConfigStatus::kMissing;
  }
  return too_long ? ConfigStatus::kTooLong : ConfigStatus::kOk;
}

ConfigStatus ConfigKeys(void (*visit)(void* ctx, const char* key), void* ctx) {
  return WithFile([&](char* text, size_t len) {
    return ForEachLine(text, len, [&](const Line& line) {
      char name[64];
      const size_t n = line.key_len < sizeof(name) - 1 ? line.key_len : sizeof(name) - 1;
      memcpy(name, line.key, n);
      name[n] = '\0';
      visit(ctx, name);
    });
  });
}
