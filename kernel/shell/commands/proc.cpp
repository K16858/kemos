#include <cstring>

#include "fs/vfs.hpp"
#include "pci/pci.hpp"
#include "proc/process.hpp"
#include "proc/programs.hpp"
#include "proc/syscall_numbers.h"
#include "shell/command.hpp"

namespace {

constexpr size_t kLineMax = 128;
constexpr size_t kCaptureMax = 2048;
constexpr char kBinDir[] = "/bin/";

bool HasSlash(const char* s) {
  for (; *s != '\0'; ++s) {
    if (*s == '/') {
      return true;
    }
  }
  return false;
}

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

Status RunLine(const char* args, const PciDevice* grant, Output& out) {
  char line[kLineMax];
  size_t n = 0;
  for (; args[n] != '\0' && n + 1 < sizeof(line); ++n) {
    line[n] = args[n];
  }
  line[n] = '\0';

  const char* argv[kMaxArgs];
  int argc = 0;
  for (char* p = line; *p != '\0';) {
    if (*p == ' ') {
      *p++ = '\0';
      continue;
    }
    if (argc == kMaxArgs) {
      return Failure("too many arguments");
    }
    argv[argc++] = p;
    while (*p != '\0' && *p != ' ') {
      ++p;
    }
  }

  bool background = false;
  if (argc > 0 && StrEq(argv[0], "-b")) {
    background = true;
    --argc;
    for (int i = 0; i < argc; ++i) {
      argv[i] = argv[i + 1];
    }
  }
  if (argc == 0) {
    return UsageError();
  }

  // パス(/を含む)はそのまま、名前は/bin/<名前>があればそれ、無ければ組み込みから探す
  char path[kVfsPathMax];
  const Program* program = nullptr;
  bool from_file = HasSlash(argv[0]);
  if (from_file) {
    if (strlen(argv[0]) >= sizeof(path)) {
      return Failure("path too long");
    }
    strcpy(path, argv[0]);
  } else {
    if (strlen(argv[0]) + sizeof(kBinDir) > sizeof(path)) {
      return Failure("name too long");
    }
    strcpy(path, kBinDir);
    strcpy(path + sizeof(kBinDir) - 1, argv[0]);
    VfsStatInfo info;
    const FsError err = VfsStat(path, &info);
    if (err == FsError::kOk) {
      from_file = true;
    } else if (err != FsError::kNotFound) {
      return Failure(FsErrorMessage(err));
    } else if ((program = FindProgram(argv[0])) == nullptr) {
      return Failure("no such program", ErrorKind::kNotFound);
    }
  }

  // JSONでは出力が文書を壊さないよう、前景プロセスの出力は溜めてoutputに入れる
  char output[kCaptureMax + 1];
  ProcessCapture capture{output, kCaptureMax, 0, false};
  ProcessCapture* sink = out.json() && !background ? &capture : nullptr;

  const char* error = nullptr;
  const int pid =
      from_file ? ProcessSpawnFile(path, argc, argv, background, nullptr, sink, &error, grant)
                : ProcessSpawn(program->name, program->begin, program->size(),
                               argc, argv, background, nullptr, sink, &error,
                               grant);
  if (pid < 0) {
    return Failure(error, pid == -EBUSY ? ErrorKind::kBusy : ErrorKind::kFailed);
  }
  if (background) {
    out.Uint("pid", static_cast<uint32_t>(pid));
    return Ok();
  }
  ProcessResult result{};
  ProcessWait(static_cast<uint32_t>(pid), &result);
  ProcessDetachCapture(&capture);
  out.Uint("pid", static_cast<uint32_t>(pid));
  out.Uint("exit_code", static_cast<uint32_t>(result.exit_code));
  out.Bool("faulted", result.faulted);
  if (sink != nullptr) {
    out.BeginStr("output");
    out.StrChunk(output, capture.len);
    out.EndStr();
    out.Bool("truncated", capture.truncated);
  }
  return Ok();
}

// run [-b] <prog> [args...]
Status CmdRun(const char* args, Output& out) {
  return RunLine(args, nullptr, out);
}

bool ParseHex(const char** s, unsigned max, unsigned* value) {
  unsigned v = 0;
  const char* p = *s;
  for (; (*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'f'); ++p) {
    v = v * 16 + (*p <= '9' ? *p - '0' : *p - 'a' + 10);
    if (v > max) {
      return false;
    }
  }
  if (p == *s) {
    return false;
  }
  *s = p;
  *value = v;
  return true;
}

// drvrun <bus:dev.fn> [-b] <prog> [args...]
Status CmdDrvrun(const char* args, Output& out) {
  unsigned bus, dev, fn;
  const char* p = args;
  if (!ParseHex(&p, 0xff, &bus) || *p++ != ':' ||
      !ParseHex(&p, 0x1f, &dev) || *p++ != '.' || !ParseHex(&p, 7, &fn) ||
      *p != ' ') {
    return UsageError();
  }
  const PciDevice* device = PciFindDevice(0, bus, dev, fn);
  if (device == nullptr) {
    return Failure("no such device", ErrorKind::kNotFound);
  }
  return RunLine(p + 1, device, out);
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
