#pragma once

#include <cstdint>

#include "graphics/console.hpp"

const int kInterruptVectorNumber = 0x40;
const int kInterruptVectorTimer = 0x20;
const int kInterruptVectorKeyboard = 0x21;
const int kInterruptVectorPicSpurious1 = 0x37;
const int kInterruptVectorPicSpurious2 = 0x3f;

void SetupInterrupt(Console* console);
