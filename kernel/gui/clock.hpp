#pragma once

#include "gui/compositor.hpp"

// 稼働時間と日時を毎秒更新するデモウィンドウ
bool ClockStart(Compositor& compositor, int x, int y, void (*on_update)());
void ClockStop(Compositor& compositor);
