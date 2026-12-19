#pragma once

#include <cstddef>
#include <cstdint>

struct Program {
  const char* name;
  const uint8_t* data;
  size_t size;
};

size_t ProgramCount();
const Program& ProgramAt(size_t index);
const Program* FindProgram(const char* name);
