#include <cstring>

#include "memory/heap.hpp"
#include "pci/pci.hpp"
#include "proc/programs.hpp"
#include "shell/bdf.hpp"
#include "shell/command.hpp"
#include "shell/pipeline.hpp"

namespace {

Status CmdProgs(const char* /*args*/, Output& out) {
  out.BeginArray("programs");
  for (size_t i = 0; i < ProgramCount(); ++i) {
    const Program& program = ProgramAt(i);
    out.BeginObject();
    out.Str("name", program.name);
    out.Size("size", program.size());
    out.EndObject();
  }
  out.EndArray();
  return Ok();
}

Status RunLine(const char* args, const PciDevice* grant, bool console, Output& out) {
  char* line = static_cast<char*>(KMalloc(strlen(args) + 1));
  if (line == nullptr) {
    return Failure("out of memory", ErrorKind::kNoMemory);
  }
  strcpy(line, args);
  const Status status = RunProgram(line, grant, console, out);
  KFree(line);
  return status;
}

// run [-b] <prog> [args...]
Status CmdRun(const char* args, Output& out) {
  return RunLine(args, nullptr, true, out);
}

// drvrun <bus:dev.fn> [-b] <prog> [args...]
Status CmdDrvrun(const char* args, Output& out) {
  unsigned bus, dev, fn;
  const char* p = args;
  if (!ParseBdf(&p, &bus, &dev, &fn) || *p != ' ') {
    return UsageError();
  }
  const PciDevice* device = PciFindDevice(0, bus, dev, fn);
  if (device == nullptr) {
    return Failure("no such device", ErrorKind::kNotFound);
  }
  return RunLine(p + 1, device, false, out);
}

const Command kCommands[] = {
    {"progs", "list embedded user programs", "progs", CmdProgs},
    {"run", "run a user program and wait (-b: in background)",
     "run [-b] <prog> [args...]", CmdRun},
    {"drvrun", "run a user program that owns one PCI device",
     "drvrun <bus:dev.fn> [-b] <prog> [args...]", CmdDrvrun},
};

}  // namespace

const CommandTable kProcCommands = {kCommands,
                                    sizeof(kCommands) / sizeof(kCommands[0])};
