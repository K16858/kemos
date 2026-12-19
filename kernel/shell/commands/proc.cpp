#include "proc/process.hpp"
#include "proc/programs.hpp"
#include "shell/command.hpp"

namespace {

constexpr size_t kLineMax = 128;
constexpr size_t kCaptureMax = 2048;

Status CmdProgs(const char* /*args*/, Output& out) {
  out.BeginArray("programs");
  for (size_t i = 0; i < ProgramCount(); ++i) {
    const Program& program = ProgramAt(i);
    PrintPadded(out, program.name, 10);
    out.Text("%lu bytes\n", static_cast<unsigned long>(program.size()));
    out.BeginObject();
    out.Str("name", program.name);
    out.Uint("size", program.size());
    out.EndObject();
  }
  out.EndArray();
  return Ok();
}

// run [-b] <prog> [args...]
Status CmdRun(const char* args, Output& out) {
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
  const Program* program = FindProgram(argv[0]);
  if (program == nullptr) {
    return Failure("no such program");
  }

  // JSONでは出力が文書を壊さないよう、前景プロセスの出力は溜めてoutputに入れる
  char output[kCaptureMax + 1];
  ProcessCapture capture{output, kCaptureMax, 0, false};
  ProcessCapture* sink = out.json() && !background ? &capture : nullptr;

  const char* error = nullptr;
  const int pid = ProcessSpawn(program->name, program->begin, program->size(),
                               argc, argv, background, sink, &error);
  if (pid < 0) {
    return Failure(error);
  }
  if (background) {
    out.Text("started %d\n", pid);
    out.Uint("pid", static_cast<uint32_t>(pid));
    return Ok();
  }
  ProcessResult result{};
  ProcessWait(static_cast<uint32_t>(pid), &result);
  out.Text("exit code: %d\n", result.exit_code);
  out.Uint("pid", static_cast<uint32_t>(pid));
  out.Uint("exit_code", static_cast<uint32_t>(result.exit_code));
  out.Bool("faulted", result.faulted);
  output[capture.len] = '\0';
  out.Str("output", output);
  out.Bool("truncated", capture.truncated);
  return Ok();
}

const Command kCommands[] = {
    {"progs", "list embedded user programs", "progs", CmdProgs},
    {"run", "run a user program and wait (-b: in background)",
     "run [-b] <prog> [args...]", CmdRun},
};

}  // namespace

const CommandTable kProcCommands = {kCommands,
                                    sizeof(kCommands) / sizeof(kCommands[0])};
