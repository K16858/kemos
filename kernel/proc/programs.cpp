#include "proc/programs.hpp"

#define DECLARE_PROGRAM(name)                  \
  extern "C" const uint8_t prog_##name##_start[]; \
  extern "C" const uint8_t prog_##name##_end[]

DECLARE_PROGRAM(hello);
DECLARE_PROGRAM(fault);
DECLARE_PROGRAM(sleeper);
DECLARE_PROGRAM(spin);
DECLARE_PROGRAM(ask);
DECLARE_PROGRAM(fpu);
DECLARE_PROGRAM(libctest);
DECLARE_PROGRAM(cat);
DECLARE_PROGRAM(ls);
DECLARE_PROGRAM(writefile);
DECLARE_PROGRAM(launch);
DECLARE_PROGRAM(mkdir);
DECLARE_PROGRAM(rm);
DECLARE_PROGRAM(tail);
DECLARE_PROGRAM(fsloop);
DECLARE_PROGRAM(errtest);
DECLARE_PROGRAM(nicdrv);
DECLARE_PROGRAM(e1000d);
DECLARE_PROGRAM(rtl8168d);
DECLARE_PROGRAM(httpget);
DECLARE_PROGRAM(svcdemo);
DECLARE_PROGRAM(shellrun);
DECLARE_PROGRAM(cfgtest);
DECLARE_PROGRAM(sockfault);
DECLARE_PROGRAM(edit);
DECLARE_PROGRAM(termtest);
DECLARE_PROGRAM(iobench);
DECLARE_PROGRAM(cwdtest);
DECLARE_PROGRAM(yes);
DECLARE_PROGRAM(head);
DECLARE_PROGRAM(wc);
DECLARE_PROGRAM(more);
DECLARE_PROGRAM(grep);
DECLARE_PROGRAM(sort);
DECLARE_PROGRAM(find);
DECLARE_PROGRAM(du);
DECLARE_PROGRAM(ksh);
DECLARE_PROGRAM(trusttest);
DECLARE_PROGRAM(agent);

#define PROGRAM_ENTRY(name) {#name, prog_##name##_start, prog_##name##_end}

namespace {

const Program kPrograms[] = {
    PROGRAM_ENTRY(hello),   PROGRAM_ENTRY(fault), PROGRAM_ENTRY(sleeper),
    PROGRAM_ENTRY(spin),    PROGRAM_ENTRY(ask),
    PROGRAM_ENTRY(fpu),     PROGRAM_ENTRY(cat),   PROGRAM_ENTRY(ls),
    PROGRAM_ENTRY(writefile), PROGRAM_ENTRY(launch),
    PROGRAM_ENTRY(mkdir),     PROGRAM_ENTRY(rm),      PROGRAM_ENTRY(tail),
    PROGRAM_ENTRY(fsloop),
    PROGRAM_ENTRY(errtest),
    PROGRAM_ENTRY(nicdrv),
    PROGRAM_ENTRY(e1000d),
    PROGRAM_ENTRY(rtl8168d),
    PROGRAM_ENTRY(httpget),
    PROGRAM_ENTRY(svcdemo),
    PROGRAM_ENTRY(libctest),
    PROGRAM_ENTRY(shellrun),
    PROGRAM_ENTRY(cfgtest),
    PROGRAM_ENTRY(sockfault),
    PROGRAM_ENTRY(edit),
    PROGRAM_ENTRY(termtest),
    PROGRAM_ENTRY(iobench),
    PROGRAM_ENTRY(cwdtest),
    PROGRAM_ENTRY(yes),
    PROGRAM_ENTRY(head),
    PROGRAM_ENTRY(wc),
    PROGRAM_ENTRY(more),
    PROGRAM_ENTRY(grep),
    PROGRAM_ENTRY(sort),
    PROGRAM_ENTRY(find),
    PROGRAM_ENTRY(du),
    PROGRAM_ENTRY(ksh),
    PROGRAM_ENTRY(trusttest),
    PROGRAM_ENTRY(agent),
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
