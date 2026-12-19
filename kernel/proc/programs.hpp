#pragma once

#include <cstddef>
#include <cstdint>

struct Program {
  const char* name;
  // 実行時でなくリンク時に確定させるため、サイズではなく終端を持つ
  const uint8_t* begin;
  const uint8_t* end;

  size_t size() const { return static_cast<size_t>(end - begin); }
};

size_t ProgramCount();
const Program& ProgramAt(size_t index);
const Program* FindProgram(const char* name);
