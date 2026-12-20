#pragma once

#include <cstdint>

constexpr uint8_t kMouseButtonLeft = 1;
constexpr uint8_t kMouseButtonRight = 2;
constexpr uint8_t kMouseButtonMiddle = 4;

enum class MouseSource { kPs2, kUsb, kI2c };

// dy is positive downwards
struct MouseEvent {
  int dx;
  int dy;
  uint8_t buttons;
};

struct MouseStats {
  int x;
  int y;
  uint8_t buttons;
  bool ps2;
  uint64_t ps2_packets;
  uint64_t usb_reports;
  uint64_t i2c_reports;
  uint64_t dropped;
};

void InitializeMouse(int width, int height);
// IRQ/タスクのどちらからも呼べる
void MouseReport(MouseSource source, int dx, int dy, uint8_t buttons);
bool MousePop(MouseEvent* event);
// 位置と未取得イベントを現在値へ合わせる
void MouseFlush(int* x, int* y);
// MouseReport 内から呼ばれる。IRQ文脈で動くので軽い処理だけにすること
void SetMouseListener(void (*listener)());
MouseStats MouseGetStats();
