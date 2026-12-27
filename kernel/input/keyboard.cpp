#include "input/keyboard.hpp"

#include "input/ime.hpp"
#include "input/keyboard_queue.hpp"
#include "input/keymap.hpp"
#include "interrupt/asmfunc.h"
#include "interrupt/apic.hpp"
#include "interrupt/interrupt.hpp"
#include "interrupt/ioapic.hpp"
#include "lib/config.hpp"
#include "shell/printk.hpp"
#include "shell/shell.hpp"
#include "task/task.hpp"

namespace {

constexpr uint16_t kKeyboardDataPort = 0x0060;
constexpr uint8_t kKeyLeftShift = 0x2a;
constexpr uint8_t kKeyRightShift = 0x36;
constexpr uint8_t kKeyCtrl = 0x1d;
constexpr uint8_t kKeyExtended = 0xe0;
constexpr uint8_t kKeyRelease = 0x80;

void (*g_key_listener)(char) = nullptr;
bool shift_pressed = false;
bool ctrl_pressed = false;
bool extended = false;
bool num_lock = true;

const KeyLayout* g_layout = nullptr;

// Keeps the bytes of one key together for readers that poll concurrently.
Mutex g_key_lock;

void EmitUsage(uint8_t usage, bool shift, bool ctrl);

void Emit(char c) {
  if (g_key_listener != nullptr) {
    g_key_listener(c);
  }
}

// Delivers the bytes of one key press, through the input method if it is on.
void EmitKey(const char* key) {
  if (ImeEnabled()) {
    ImeKey(key, Emit);
    return;
  }
  for (; *key != '\0'; ++key) {
    Emit(*key);
  }
}

void EmitKeyChar(char c) {
  const char key[] = {c, '\0'};
  EmitKey(key);
}

// VT100 sequence for a navigation key, or nullptr.
const char* NavigationSequence(uint8_t usage, bool shift) {
  switch (usage) {
    case 0x49: return "\x1b[2~";
    case 0x4a: return "\x1b[H";
    case 0x4b: return shift ? "\x1b[5;2~" : "\x1b[5~";
    case 0x4c: return "\x1b[3~";
    case 0x4d: return "\x1b[F";
    case 0x4e: return shift ? "\x1b[6;2~" : "\x1b[6~";
    case 0x4f: return "\x1b[C";
    case 0x50: return "\x1b[D";
    case 0x51: return "\x1b[B";
    case 0x52: return "\x1b[A";
    default: return nullptr;
  }
}

// Navigation usage of a keypad digit key while NumLock is off (0 = none).
uint8_t KeypadNavigationUsage(uint8_t usage) {
  constexpr uint8_t kNav[] = {0x4d, 0x51, 0x4e, 0x50, 0, 0x4f,
                              0x4a, 0x52, 0x4b, 0x49, 0x4c};
  return kNav[usage - 0x59];
}

uint8_t Ps2ExtendedToUsage(uint8_t scancode) {
  switch (scancode) {
    case 0x1c: return 0x58;
    case 0x35: return 0x54;
    case 0x47: return 0x4a;
    case 0x48: return 0x52;
    case 0x49: return 0x4b;
    case 0x4b: return 0x50;
    case 0x4d: return 0x4f;
    case 0x4f: return 0x4d;
    case 0x50: return 0x51;
    case 0x51: return 0x4e;
    case 0x52: return 0x49;
    case 0x53: return 0x4c;
    default: return 0;
  }
}

void ProcessScancode(uint8_t keycode) {
  if (keycode == kKeyExtended) {
    extended = true;
    return;
  }
  const bool was_extended = extended;
  extended = false;
  const bool release = (keycode & kKeyRelease) != 0;
  const uint8_t code = keycode & static_cast<uint8_t>(~kKeyRelease);
  if (code == kKeyCtrl) {
    ctrl_pressed = !release;
    return;
  }
  if (!was_extended && (code == kKeyLeftShift || code == kKeyRightShift)) {
    shift_pressed = !release;
    return;
  }
  if (release) {
    return;
  }
  EmitUsage(was_extended ? Ps2ExtendedToUsage(code)
                                 : Ps2ScancodeToUsage(code),
                    shift_pressed, ctrl_pressed);
  ShellWake();
}

}  // namespace

extern "C" void IntHandlerKeyboard_C() {
  KeyboardQueuePush(IoIn8(kKeyboardDataPort));
  LocalApicEoi();
  ShellWake();
}

void InitializeKeyboard() {
  shift_pressed = false;
  ctrl_pressed = false;
  extended = false;
  g_layout = &DefaultKeyLayout();
  if (!IoApicRouteIsaIrq(1, kInterruptVectorKeyboard)) {
    printk("keyboard IRQ routing failed\n");
  }
}

const char* KeyboardLayoutName() { return g_layout->name; }

bool KeyboardSetLayout(const char* name) {
  const KeyLayout* layout = FindKeyLayout(name);
  if (layout == nullptr) {
    return false;
  }
  g_layout = layout;
  return true;
}

namespace {

void EmitUsage(uint8_t usage, bool shift, bool ctrl) {
  // The JIS Hankaku/Zenkaku key sits where US keyboards have the backquote.
  if ((usage == kUsageGrave && KeyLayoutChar(*g_layout, usage, shift) == 0) ||
      (usage == kUsageSpace && ctrl)) {
    ImeToggle(Emit);
    return;
  }
  if (usage == kUsageNumLock) {
    num_lock = !num_lock;
    return;
  }
  if (usage >= 0x59 && usage <= kUsageKeypadLast && !num_lock) {
    usage = KeypadNavigationUsage(usage);
  }
  const char* seq = NavigationSequence(usage, shift);
  if (seq != nullptr) {
    EmitKey(seq);
    return;
  }
  if (usage == kUsageEscape) {
    EmitKeyChar('\x1b');
    return;
  }
  if (usage == kUsageTab) {
    EmitKeyChar('\t');
    return;
  }
  const char c = KeyLayoutChar(*g_layout, usage, shift);
  if (ctrl && ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))) {
    EmitKeyChar(static_cast<char>(c & 0x1f));
  } else if (c != 0) {
    EmitKeyChar(c);
  }
}

}  // namespace

void KeyboardEmitUsage(uint8_t usage, bool shift, bool ctrl) {
  MutexLock lock(g_key_lock);
  EmitUsage(usage, shift, ctrl);
}

void KeyboardApplyConfig() {
  char name[16];
  const ConfigStatus status = ConfigGet("keyboard_layout", name, sizeof(name));
  if (status == ConfigStatus::kOk) {
    if (!KeyboardSetLayout(name)) {
      printk("keyboard: invalid keyboard_layout (us mapping)\n");
    }
  } else if (status == ConfigStatus::kMissing ||
             status == ConfigStatus::kNoFile) {
    printk("keyboard: keyboard_layout is not set (us mapping)\n");
  } else {
    printk("keyboard: %s (us mapping)\n", ConfigStatusMessage(status));
  }
}

void SetKeyListener(void (*listener)(char c)) {
  g_key_listener = listener;
}

void KeyboardPoll() {
  MutexLock lock(g_key_lock);
  uint8_t keycode;
  while (KeyboardQueuePop(&keycode)) {
    ProcessScancode(keycode);
  }
}
