#include "proc/programs.hpp"

#define DECLARE_PROGRAM(name)                  \
  extern "C" const uint8_t prog_##name##_start[]; \
  extern "C" const uint8_t prog_##name##_end[]

DECLARE_PROGRAM(hello);
DECLARE_PROGRAM(fault);
DECLARE_PROGRAM(sleeper);
DECLARE_PROGRAM(spin);
DECLARE_PROGRAM(ask);

#define PROGRAM_ENTRY(name) \
  {#name, prog_##name##_start, static_cast<size_t>(prog_##name##_end - prog_##name##_start)}

namespace {

const Program kPrograms[] = {
    PROGRAM_ENTRY(hello),   PROGRAM_ENTRY(fault), PROGRAM_ENTRY(sleeper),
    PROGRAM_ENTRY(spin),    PROGRAM_ENTRY(ask),
};

bool Equal(const char* a, const char* b) {
  while (*a != '\0' && *a == *b) {
    ++a;
    ++b;
  }
  return *a == *b;
}

}  // namespace

size_t ProgramCount() {
  return sizeof(kPrograms) / sizeof(kPrograms[0]);
}

const Program& ProgramAt(size_t index) {
  return kPrograms[index];
}

const Program* FindProgram(const char* name) {
  for (const Program& program : kPrograms) {
    if (Equal(name, program.name)) {
      return &program;
    }
  }
  return nullptr;
}
