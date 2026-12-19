#include <cstring>

#include "lib/config.hpp"
#include "shell/command.hpp"

namespace {

constexpr const char* kMask = "********";
constexpr size_t kMaxKeys = 16;
constexpr size_t kKeyLen = 64;

struct Keys {
  char name[kMaxKeys][kKeyLen];
  size_t count;
  bool overflow;
};

void Collect(void* ctx, const char* key) {
  Keys& keys = *static_cast<Keys*>(ctx);
  if (keys.count == kMaxKeys) {
    keys.overflow = true;
    return;
  }
  strcpy(keys.name[keys.count++], key);
}

Status CmdConfig(const char* args, Output& out) {
  if (args[0] != '\0') {
    return UsageError();
  }
  Keys keys = {};
  const ConfigStatus status = ConfigKeys(Collect, &keys);
  if (status != ConfigStatus::kOk) {
    return Failure(ConfigStatusMessage(status),
                   status == ConfigStatus::kNoFile ? ErrorKind::kNotFound
                                                   : ErrorKind::kIo);
  }
  if (keys.overflow) {
    return Failure("too many keys");
  }
  out.BeginArray("keys");
  for (size_t i = 0; i < keys.count; ++i) {
    out.Text("%s = %s\n", keys.name[i], kMask);
    out.BeginObject();
    out.Str("key", keys.name[i]);
    out.Str("value", kMask);
    out.EndObject();
  }
  out.EndArray();
  return Ok();
}

const Command kCommands[] = {
    {"config", "list the keys in /etc/kemos.conf (values are masked)", "config",
     CmdConfig},
};

}  // namespace

const CommandTable kConfigCommands = {
    kCommands, sizeof(kCommands) / sizeof(kCommands[0])};
