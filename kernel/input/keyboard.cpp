#include "input/keyboard.hpp"

#include "input/keyboard_queue.hpp"
#include "input/keymap.hpp"
#include "interrupt/asmfunc.h"
#include "interrupt/apic.hpp"
#include "interrupt/interrupt.hpp"
#include "interrupt/ioapic.hpp"
#include "lib/config.hpp"
#include "shell/printk.hpp"
#include "shell/shell.hpp"

namespace {

constexpr uint16_t kKeyboardDataPort = 0x0060;
constexpr uint8_t kKeyLeftShift = 0x2a;
constexpr uint8_t kKeyRightShift = 0x36;

void (*g_key_listener)(char) = nullptr;
bool shift_pressed = false;

const KeyLayout* g_layout = nullptr;

char KeycodeToChar(uint8_t keycode) {
  if (keycode >= 0x80) {
    return 0;
  }
  return KeyboardUsageChar(Ps2ScancodeToUsage(keycode), shift_pressed);
}

bool UpdateShiftState(uint8_t keycode) {
  if (keycode == kKeyLeftShift || keycode == kKeyRightShift) {
    shift_pressed = true;
    return true;
  }
  if (keycode == static_cast<uint8_t>(kKeyLeftShift | 0x80) ||
      keycode == static_cast<uint8_t>(kKeyRightShift | 0x80)) {
    shift_pressed = false;
    return true;
  }
  return false;
}

void ProcessScancode(uint8_t keycode) {
  if (UpdateShiftState(keycode)) {
    return;
  }
  const char c = KeycodeToChar(keycode);
  if (c != 0 && g_key_listener != nullptr) {
    g_key_listener(c);
  }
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

char KeyboardUsageChar(uint8_t usage, bool shift) {
  return KeyLayoutChar(*g_layout, usage, shift);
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
  uint8_t keycode;
  while (KeyboardQueuePop(&keycode)) {
    ProcessScancode(keycode);
  }
}

void KeyboardInjectChar(char c) {
  if (g_key_listener != nullptr) {
    g_key_listener(c);
  }
}
