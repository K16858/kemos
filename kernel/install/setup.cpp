#include "install/setup.hpp"

#include <cstring>

#include "block/block.hpp"
#include "block/partition.hpp"
#include "input/readline.hpp"
#include "shell/printk.hpp"
#include "shell/shell.hpp"

namespace {

constexpr size_t kLineMax = 128;
constexpr size_t kConfigMax = 1024;
constexpr uint64_t kMinDiskBytes = 1024ull * 1024 * 1024;
constexpr const char* kQuit = "quit";
const char* const kYesNo[] = {"yes", "no", nullptr};

char g_config[kConfigMax];
size_t g_config_len;
bool g_config_overflow;

void Wipe(volatile char* p, size_t n) {
  for (size_t i = 0; i < n; ++i) {
    p[i] = 0;
  }
}

char* Trim(char* s) {
  while (*s == ' ') {
    ++s;
  }
  char* end = s + strlen(s);
  while (end > s && end[-1] == ' ') {
    *--end = '\0';
  }
  return s;
}

// Reads one answer into `answer`. Returns false if the user typed "quit".
// A hidden answer is not echoed.
bool Ask(const char* question, char* answer, size_t cap, bool hidden = false) {
  char line[kLineMax];
  printk("%s", question);
  Console* console = ReadLineConsole();
  if (hidden) {
    ReadLineSetConsole(nullptr);
  }
  ShellReadLine(line, sizeof(line));
  if (hidden) {
    ReadLineSetConsole(console);
    printk("\n");
  }
  char* text = Trim(line);
  const bool quit = strcmp(text, kQuit) == 0;
  const size_t n = strlen(text) < cap - 1 ? strlen(text) : cap - 1;
  memcpy(answer, text, n);
  answer[n] = '\0';
  Wipe(line, sizeof(line));
  return !quit;
}

bool OneOf(const char* s, const char* const* choices) {
  for (; *choices != nullptr; ++choices) {
    if (strcmp(s, *choices) == 0) {
      return true;
    }
  }
  return false;
}

bool AskChoice(const char* question, const char* const* choices, char* answer,
               size_t cap) {
  for (;;) {
    if (!Ask(question, answer, cap)) {
      return false;
    }
    if (OneOf(answer, choices)) {
      return true;
    }
    printk("  please type one of:");
    for (const char* const* c = choices; *c != nullptr; ++c) {
      printk(" %s", *c);
    }
    printk("\n");
  }
}

bool IsDigit(char c) { return c >= '0' && c <= '9'; }

bool ValidTimezone(const char* s) {
  if (strlen(s) != 6 || (s[0] != '+' && s[0] != '-') || !IsDigit(s[1]) ||
      !IsDigit(s[2]) || s[3] != ':' || !IsDigit(s[4]) || !IsDigit(s[5])) {
    return false;
  }
  const int hours = (s[1] - '0') * 10 + (s[2] - '0');
  const int minutes = (s[4] - '0') * 10 + (s[5] - '0');
  return hours <= 14 && (minutes == 0 || minutes == 15 || minutes == 30 ||
                         minutes == 45);
}

bool ValidEndpoint(const char* s) {
  const size_t scheme = strncmp(s, "https://", 8) == 0  ? 8
                        : strncmp(s, "http://", 7) == 0 ? 7
                                                        : 0;
  return scheme != 0 && s[scheme] != '\0';
}

bool ValidPositiveInt(const char* s) {
  if (s[0] == '\0' || s[0] == '0' || strlen(s) > 9) {
    return false;
  }
  for (; *s != '\0'; ++s) {
    if (!IsDigit(*s)) {
      return false;
    }
  }
  return true;
}

bool AskValid(const char* question, bool (*valid)(const char*), const char* hint,
              char* answer, size_t cap, bool hidden = false) {
  for (;;) {
    if (!Ask(question, answer, cap, hidden)) {
      return false;
    }
    if (valid(answer)) {
      return true;
    }
    printk("  %s\n", hint);
  }
}

bool NotEmpty(const char* s) { return s[0] != '\0'; }

void AddConfig(const char* key, const char* value) {
  const size_t need = strlen(key) + strlen(value) + 2;
  if (g_config_len + need >= kConfigMax) {
    g_config_overflow = true;
    return;
  }
  g_config_len += static_cast<size_t>(
      snprintk(g_config + g_config_len, kConfigMax - g_config_len, "%s=%s\n",
               key, value));
}

void PrintSize(uint64_t bytes) {
  const uint64_t mb = bytes / 1000000;
  if (mb >= 1000) {
    printk("%lu GB", mb / 1000);
  } else {
    printk("%lu MB", mb);
  }
}

BlockDevice* AskDisk() {
  printk("\nDisks:\n");
  int listed = 0;
  for (int i = 0; i < BlockDeviceCount(); ++i) {
    const BlockDevice* d = BlockDeviceAt(i);
    if (PartitionParent(d) != nullptr) {
      continue;
    }
    printk("  %s  ", d->name);
    PrintSize(d->sector_count * d->sector_size);
    printk("  %s\n", d->model != nullptr && d->model[0] != '\0' ? d->model : "-");
    ++listed;
  }
  if (listed == 0) {
    printk("  (none)\n");
    return nullptr;
  }
  for (;;) {
    char name[16];
    if (!Ask("Install to which disk? ", name, sizeof(name))) {
      return nullptr;
    }
    BlockDevice* disk = FindBlockDevice(name);
    if (disk == nullptr || PartitionParent(disk) != nullptr) {
      printk("  no such disk\n");
    } else if (disk->sector_count * disk->sector_size < kMinDiskBytes) {
      printk("  that disk is too small (need 1 GiB)\n");
    } else {
      return disk;
    }
  }
}

const char* Cancelled(ErrorKind* kind) {
  *kind = ErrorKind::kRefused;
  return "setup cancelled, nothing was changed";
}

// Runs a shell command and returns whether it succeeded.
bool RunQuietly(const char* command) {
  char line[32];
  snprintk(line, sizeof(line), "%s", command);
  char reply[256];
  size_t len;
  return ShellRunCaptured(line, reply, sizeof(reply), &len) &&
         strncmp(reply, "{\"ok\":true", 10) == 0;
}

bool SwitchKeyboard(const char* layout) {
  char command[24];
  snprintk(command, sizeof(command), "kbd %s", layout);
  return RunQuietly(command);
}

// Returns false if the user cancelled; *configured tells whether the agent
// keys were added.
bool AskAi(bool* configured) {
  static const char* const kProviders[] = {"claude", "openai", "gemini",
                                           "openai_compat", nullptr};
  static const char* const kApproval[] = {"required", "none", nullptr};
  char provider[16];
  char model[kLineMax];
  char endpoint[kLineMax];
  char key[kLineMax];
  char tokens[16];
  char approval[16];
  printk("\nAI agent (optional; skip it and `run agent` will name the missing keys)\n");
  *configured = false;
  if (!AskChoice("Set up the AI agent now? (yes/no) ", kYesNo, model,
                 sizeof(model))) {
    return false;
  }
  if (strcmp(model, "no") == 0) {
    return true;
  }
  const bool ok =
      AskChoice("Provider (claude/openai/gemini/openai_compat): ", kProviders,
                provider, sizeof(provider)) &&
      AskValid("Model name: ", NotEmpty, "the model name cannot be empty", model,
               sizeof(model)) &&
      AskValid("Endpoint (http:// or https:// URL): ", ValidEndpoint,
               "the endpoint must start with http:// or https://", endpoint,
               sizeof(endpoint)) &&
      Ask("API key (hidden; empty only for openai_compat): ", key, sizeof(key),
          true) &&
      AskValid("Max tokens per reply: ", ValidPositiveInt,
               "type a positive whole number", tokens, sizeof(tokens)) &&
      AskChoice("Tool approval (required = ask before each tool, none): ",
                kApproval, approval, sizeof(approval));
  if (ok && key[0] == '\0' && strcmp(provider, "openai_compat") != 0) {
    printk("  this provider needs an API key; the agent will refuse to start without one\n");
  }
  if (ok) {
    AddConfig("ai_provider", provider);
    AddConfig("ai_model", model);
    AddConfig("ai_endpoint", endpoint);
    AddConfig("ai_api_key", key);
    AddConfig("ai_max_tokens", tokens);
    AddConfig("ai_tool_approval", approval);
    printk("  AI agent: %s / %s, key %s\n", provider, model,
           key[0] != '\0' ? "set (hidden)" : "empty");
    *configured = true;
  }
  Wipe(key, sizeof(key));
  return ok;
}

}  // namespace

const char* RunSetup(SetupResult* result, ErrorKind* kind) {
  static const char* const kLayouts[] = {"us", "jp", nullptr};
  g_config_len = 0;
  g_config[0] = '\0';
  g_config_overflow = false;

  printk("\nKEMOS setup. Type quit at any prompt to cancel.\n\n");

  char layout[8];
  if (!AskChoice("Keyboard layout (us/jp): ", kLayouts, layout,
                 sizeof(layout))) {
    return Cancelled(kind);
  }
  AddConfig("keyboard_layout", layout);
  if (SwitchKeyboard(layout)) {
    printk("  keyboard layout is now %s\n", layout);
  } else {
    printk("  saved %s; switching the layout at run time is not available in this build\n",
           layout);
  }

  BlockDevice* disk = AskDisk();
  if (disk == nullptr) {
    return Cancelled(kind);
  }
  char again[16];
  printk("\nEVERYTHING on %s will be erased.\n", disk->name);
  if (!Ask("Type the disk name again to confirm: ", again, sizeof(again)) ||
      strcmp(again, disk->name) != 0) {
    return Cancelled(kind);
  }
  printk("Layout: 512 MiB boot partition + data partition (rest of the disk, mounted at /data)\n");

  char timezone[8];
  if (!AskValid("\nTime zone offset from UTC (for example +09:00, -05:00): ",
                ValidTimezone, "use the form +HH:MM or -HH:MM (minutes 00, 15, 30 or 45)",
                timezone, sizeof(timezone))) {
    return Cancelled(kind);
  }
  AddConfig("timezone", timezone);

  bool ai = false;
  if (!AskAi(&ai)) {
    Wipe(g_config, sizeof(g_config));
    return Cancelled(kind);
  }
  if (g_config_overflow) {
    Wipe(g_config, sizeof(g_config));
    *kind = ErrorKind::kFailed;
    return "configuration too large";
  }

  printk("\nSummary\n  disk:       %s (erased)\n  keyboard:   %s\n  time zone:  %s\n  AI agent:   %s\n",
         disk->name, layout, timezone,
         ai ? "configured" : "skipped");
  char confirm[16];
  if (!Ask("Type install to begin: ", confirm, sizeof(confirm)) ||
      strcmp(confirm, "install") != 0) {
    Wipe(g_config, sizeof(g_config));
    return Cancelled(kind);
  }

  const char* error = Install(disk, g_config, &result->report, kind);
  Wipe(g_config, sizeof(g_config));
  result->disk = disk;
  if (error != nullptr) {
    return error;
  }
  printk("\nKEMOS is installed on %s. Remove the live media, then reboot.\n",
         disk->name);
  if (AskChoice("Reboot now? (yes/no) ", kYesNo, confirm, sizeof(confirm)) &&
      strcmp(confirm, "yes") == 0 && !RunQuietly("reboot")) {
    printk("  reboot is not available here: power-cycle the machine\n");
  }
  return nullptr;
}
