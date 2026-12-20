#pragma once

#include <cstdint>

#include "graphics/console.hpp"

const int kInterruptVectorNumber = 0x40;
const int kInterruptVectorTimer = 0x20;
const int kInterruptVectorKeyboard = 0x21;
const int kInterruptVectorPicSpurious1 = 0x37;
const int kInterruptVectorPicSpurious2 = 0x3f;

void SetupInterrupt(Console* console);

constexpr int kDynamicVectorFirst = 0x50;
constexpr int kDynamicVectorLast = 0xef;

using InterruptHandler = void (*)(void* ctx);

struct DynamicVector {
  InterruptHandler handler;
  void* ctx;
  uint64_t count;
};

// Allocates a free vector in [kDynamicVectorFirst, kDynamicVectorLast] and
// binds `handler` to it. Returns the vector, or -1 if none is free.
int AllocateInterruptVector(InterruptHandler handler, void* ctx);
void FreeInterruptVector(int vector);
// `vector` must be in the dynamic range. handler == nullptr means free.
const DynamicVector& DynamicVectorAt(int vector);
