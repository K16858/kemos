#include "shell/pipeline.hpp"

#include <cstring>

#include "memory/heap.hpp"
#include "proc/pipe.hpp"
#include "proc/process.hpp"
#include "proc/programs.hpp"
#include "proc/syscall_numbers.h"

namespace {

constexpr size_t kCaptureMax = 64 * 1024;
constexpr char kBinDir[] = "/bin/";

bool IsEscape(const char* p) {
  return p[0] == '\\' && (p[1] == '"' || p[1] == '\\');
}

void TrimEnd(char* text) {
  size_t n = strlen(text);
  while (n > 0 && text[n - 1] == ' ') {
    text[--n] = '\0';
  }
}

// Reads the redirection target at p into dst. Returns the end of the word or
// nullptr (with *error set).
char* ReadTarget(char* p, char* dst, const char** error) {
  size_t n = 0;
  bool quoted = false;
  while (*p != '\0' &&
         (quoted || (*p != ' ' && *p != '|' && *p != '<' && *p != '>'))) {
    if (*p == '"') {
      quoted = !quoted;
      ++p;
      continue;
    }
    if (IsEscape(p)) {
      ++p;
    }
    if (n + 1 >= kVfsPathMax) {
      *error = "redirection path too long";
      return nullptr;
    }
    dst[n++] = *p++;
  }
  dst[n] = '\0';
  if (quoted) {
    *error = "unterminated quote";
  } else if (n == 0) {
    *error = "missing file name after redirection";
  }
  return *error == nullptr ? p : nullptr;
}

struct Resolved {
  const char* argv[kMaxArgs];
  int argc;
  char path[kVfsPathMax];
  const Program* program;
};

// Splits text in place into words; "..." groups, \" and \\ are escapes.
const char* SplitWords(char* text, const char** argv, int* argc) {
  *argc = 0;
  char* r = text;
  for (;;) {
    while (*r == ' ') {
      ++r;
    }
    if (*r == '\0') {
      return nullptr;
    }
    if (*argc == kMaxArgs) {
      return "too many arguments";
    }
    char* w = r;
    argv[(*argc)++] = w;
    bool quoted = false;
    while (*r != '\0' && (quoted || *r != ' ')) {
      if (*r == '"') {
        quoted = !quoted;
        ++r;
      } else {
        if (IsEscape(r)) {
          ++r;
        }
        *w++ = *r++;
      }
    }
    if (quoted) {
      return "unterminated quote";
    }
    if (*r != '\0') {
      ++r;
    }
    *w = '\0';
  }
}

bool HasSlash(const char* s) {
  return strchr(s, '/') != nullptr;
}

// A name with a slash is a file path; otherwise /bin/<name> if it exists,
// else the embedded program of that name.
Status Resolve(Resolved* r) {
  const char* name = r->argv[0];
  if (HasSlash(name)) {
    if (strlen(name) >= sizeof(r->path)) {
      return Failure("path too long");
    }
    strcpy(r->path, name);
    return Ok();
  }
  if (strlen(name) + sizeof(kBinDir) > sizeof(r->path)) {
    return Failure("name too long");
  }
  strcpy(r->path, kBinDir);
  strcpy(r->path + sizeof(kBinDir) - 1, name);
  VfsStatInfo info;
  const FsError err = VfsStat(r->path, &info);
  if (err == FsError::kOk) {
    return Ok();
  }
  if (err != FsError::kNotFound) {
    return Failure(FsErrorMessage(err));
  }
  r->path[0] = '\0';
  r->program = FindProgram(name);
  return r->program != nullptr ? Ok()
                               : Failure("no such program", ErrorKind::kNotFound);
}

void CloseEntry(FdEntry* entry) {
  if (entry->kind == FdKind::kFile) {
    VfsClose(entry->handle);
  } else if (entry->kind == FdKind::kPipeRead) {
    PipeCloseReader(entry->pipe);
  } else if (entry->kind == FdKind::kPipeWrite) {
    PipeCloseWriter(entry->pipe);
  }
  entry->kind = FdKind::kFree;
}

Status OpenRedirect(const char* path, uint32_t flags, FdEntry* entry) {
  int vfd;
  const FsError err = VfsOpen(path, flags, &vfd);
  if (err != FsError::kOk) {
    return Failure(FsErrorMessage(err), err == FsError::kNotFound
                                            ? ErrorKind::kNotFound
                                            : ErrorKind::kFailed);
  }
  *entry = {FdKind::kFile, vfd, nullptr, 0, nullptr};
  return Ok();
}

struct SinkState {
  FdEntry* fd;
  bool failed;
  const char* error;
};

void SinkWrite(void* ctx, const char* text) {
  SinkState* sink = static_cast<SinkState*>(ctx);
  const size_t len = strlen(text);
  if (sink->failed || len == 0) {
    return;
  }
  if (sink->fd->kind == FdKind::kPipeWrite) {
    sink->failed = PipeWrite(sink->fd->pipe, text, len) < 0;
    return;
  }
  uint32_t done = 0;
  const FsError err = VfsWrite(sink->fd->handle, text,
                               static_cast<uint32_t>(len), &done);
  if (err != FsError::kOk || done != len) {
    sink->failed = true;
    sink->error = FsErrorMessage(err != FsError::kOk ? err : FsError::kNoSpace);
  }
}

int Spawn(const Resolved& r, bool background, ProcessCapture* capture,
          const ProcessStdio& stdio, const PciDevice* grant, bool console,
          const char** error) {
  return r.program == nullptr
             ? ProcessSpawnFile(r.path, r.argc, r.argv, background, nullptr,
                                capture, error, grant, console, &stdio)
             : ProcessSpawn(r.program->name, r.program->begin,
                            r.program->size(), r.argc, r.argv, background,
                            nullptr, capture, error, grant, console, &stdio);
}

ErrorKind SpawnErrorKind(int pid) {
  return pid == -EBUSY    ? ErrorKind::kBusy
         : pid == -EACCES ? ErrorKind::kRefused
                          : ErrorKind::kFailed;
}

Status PrepareProgram(char* text, bool allow_background, bool* background,
                      Resolved* r) {
  r->program = nullptr;
  if (const char* error = SplitWords(text, r->argv, &r->argc)) {
    return Failure(error);
  }
  if (r->argc > 0 && StrEq(r->argv[0], "-b")) {
    if (!allow_background) {
      return Failure("-b cannot be used with a pipe or redirection",
                     ErrorKind::kUsage);
    }
    *background = true;
    --r->argc;
    for (int i = 0; i < r->argc; ++i) {
      r->argv[i] = r->argv[i + 1];
    }
  }
  if (r->argc == 0) {
    return Failure("missing program name", ErrorKind::kUsage);
  }
  return Resolve(r);
}

Status RunStages(Pipeline& pl, bool builtin_first, const PciDevice* grant,
                 bool console, Output& out) {
  const int n = pl.count;
  const int first = builtin_first ? 1 : 0;
  Resolved resolved[kMaxStages];
  bool background = false;
  const Command* command = nullptr;
  char* command_args = nullptr;

  if (builtin_first) {
    char* text = pl.stages[0].text;
    char* space = strchr(text, ' ');
    if (space != nullptr) {
      *space = '\0';
      command_args = space + 1;
      while (*command_args == ' ') {
        ++command_args;
      }
    } else {
      command_args = text + strlen(text);
    }
    command = ShellFindCommand(text);
    if (command == nullptr) {
      return Failure("unknown command", ErrorKind::kNotFound);
    }
    if (pl.has_in) {
      return Failure("a built-in command has no input to redirect",
                     ErrorKind::kUsage);
    }
  }
  for (int i = first; i < n; ++i) {
    const Status status = PrepareProgram(pl.stages[i].text, n == 1,
                                         &background, &resolved[i]);
    if (status.code != StatusCode::kOk) {
      return status;
    }
  }

  FdEntry next_in{};
  FdEntry final_out{};
  if (pl.has_in) {
    const Status status = OpenRedirect(pl.in, kVfsRead, &next_in);
    if (status.code != StatusCode::kOk) {
      return status;
    }
  }
  if (pl.has_out) {
    const Status status = OpenRedirect(
        pl.out,
        kVfsWrite | kVfsCreate | (pl.append ? kVfsAppend : kVfsTruncate),
        &final_out);
    if (status.code != StatusCode::kOk) {
      CloseEntry(&next_in);
      return status;
    }
  }

  char* output = nullptr;
  if (out.json() && !background && n > first) {
    output = static_cast<char*>(KMalloc(kCaptureMax));
    if (output == nullptr) {
      CloseEntry(&next_in);
      CloseEntry(&final_out);
      return Failure("out of memory", ErrorKind::kNoMemory);
    }
  }
  ProcessCapture capture{output, kCaptureMax, 0, false};

  FdEntry builtin_out{};
  uint32_t pids[kMaxStages];
  int spawned = 0;
  Status result = Ok();
  for (int i = 0; i < n && result.code == StatusCode::kOk; ++i) {
    const bool last = i == n - 1;
    ProcessStdio stdio{next_in, final_out};
    next_in.kind = FdKind::kFree;
    if (!last) {
      Pipe* pipe = PipeCreate();
      if (pipe == nullptr) {
        CloseEntry(&stdio.in);
        result = Failure("out of memory", ErrorKind::kNoMemory);
        break;
      }
      stdio.out = {FdKind::kPipeWrite, 0, nullptr, 0, pipe};
      next_in = {FdKind::kPipeRead, 0, nullptr, 0, pipe};
    } else {
      final_out.kind = FdKind::kFree;
    }
    if (i < first) {
      builtin_out = stdio.out;
      continue;
    }
    const char* error = nullptr;
    const int pid = Spawn(resolved[i], background,
                          last && output != nullptr ? &capture : nullptr, stdio,
                          grant, console, &error);
    if (pid < 0) {
      CloseEntry(&stdio.in);
      CloseEntry(&stdio.out);
      result = Failure(error, SpawnErrorKind(pid));
    } else {
      pids[spawned++] = static_cast<uint32_t>(pid);
    }
  }
  CloseEntry(&next_in);
  CloseEntry(&final_out);

  if (builtin_first) {
    if (result.code == StatusCode::kOk) {
      SinkState state{&builtin_out, false, nullptr};
      Output body = Output::Sink(SinkWrite, &state);
      result = command->handler(command_args, body);
      if (result.code == StatusCode::kUsage) {
        result = Failure(command->usage, ErrorKind::kUsage);
      } else if (result.code == StatusCode::kOk && state.error != nullptr) {
        result = Failure(state.error, ErrorKind::kIo);
      }
    }
    CloseEntry(&builtin_out);
  }

  ProcessResult last_result{};
  if (!background) {
    for (int i = 0; i < spawned; ++i) {
      last_result = {};
      ProcessWait(pids[i], &last_result);
    }
    ProcessDetachCapture(&capture);
  }
  if (result.code == StatusCode::kOk && spawned > 0) {
    out.Uint("pid", pids[spawned - 1]);
    if (!background) {
      out.Uint("exit_code", static_cast<uint32_t>(last_result.exit_code));
      out.Bool("faulted", last_result.faulted);
      if (output != nullptr) {
        out.BeginStr("output");
        out.StrChunk(output, capture.len);
        out.EndStr();
        out.Bool("truncated", capture.truncated);
      }
    }
  }
  KFree(output);
  return result;
}

}  // namespace

const char* PipelineParse(char* line, Pipeline* pl) {
  pl->count = 0;
  pl->has_in = false;
  pl->has_out = false;
  pl->append = false;
  int out_stage = 0;
  char* stage = line;
  bool quoted = false;
  for (char* p = line;;) {
    const char c = *p;
    if (c == '"') {
      quoted = !quoted;
      ++p;
    } else if (IsEscape(p)) {
      p += 2;
    } else if (c == '\0' || (!quoted && c == '|')) {
      if (pl->count == kMaxStages) {
        return "too many pipeline stages";
      }
      while (*stage == ' ') {
        ++stage;
      }
      pl->stages[pl->count].text = stage;
      ++pl->count;
      if (c == '\0') {
        break;
      }
      *p++ = '\0';
      stage = p;
    } else if (!quoted && (c == '<' || c == '>')) {
      char* start = p++;
      const bool input = c == '<';
      const bool append = !input && *p == '>';
      p += append;
      while (*p == ' ') {
        ++p;
      }
      if ((input ? pl->has_in : pl->has_out)) {
        return "duplicate redirection";
      }
      if (input && pl->count != 0) {
        return "input can only be redirected on the first command";
      }
      const char* error = nullptr;
      p = ReadTarget(p, input ? pl->in : pl->out, &error);
      if (p == nullptr) {
        return error;
      }
      if (input) {
        pl->has_in = true;
      } else {
        pl->has_out = true;
        pl->append = append;
        out_stage = pl->count;
      }
      memset(start, ' ', static_cast<size_t>(p - start));
    } else {
      ++p;
    }
  }
  for (int i = 0; i < pl->count; ++i) {
    TrimEnd(pl->stages[i].text);
  }
  if (pl->has_out && out_stage != pl->count - 1) {
    return "output can only be redirected on the last command";
  }
  if (!pl->plain()) {
    for (int i = 0; i < pl->count; ++i) {
      if (pl->stages[i].text[0] == '\0') {
        return "empty command";
      }
    }
  }
  return nullptr;
}

Status RunPipeline(Pipeline& pl, Output& out) {
  bool builtin_first = false;
  for (int i = 0; i < pl.count; ++i) {
    char* text = pl.stages[i].text;
    const bool is_run = strncmp(text, "run", 3) == 0 &&
                        (text[3] == ' ' || text[3] == '\0');
    if (is_run) {
      pl.stages[i].text = text[3] == ' ' ? text + 4 : text + 3;
      continue;
    }
    char name[32];
    size_t n = 0;
    while (text[n] != '\0' && text[n] != ' ' && n + 1 < sizeof(name)) {
      name[n] = text[n];
      ++n;
    }
    name[n] = '\0';
    if (ShellFindCommand(name) == nullptr) {
      continue;
    }
    if (i != 0) {
      return Failure("only the first command of a pipeline can be built in",
                     ErrorKind::kUsage);
    }
    builtin_first = true;
  }
  return RunStages(pl, builtin_first, nullptr, true, out);
}

int SpawnProgram(int argc, const char* const* argv, bool background,
                 const ProcessStdio& stdio, bool console, const char** error) {
  Resolved r;
  r.program = nullptr;
  r.argc = argc;
  for (int i = 0; i < argc; ++i) {
    r.argv[i] = argv[i];
  }
  const Status status = Resolve(&r);
  if (status.code != StatusCode::kOk) {
    *error = status.message;
    return -ENOENT;
  }
  return Spawn(r, background, nullptr, stdio, nullptr, console, error);
}

Status RunProgram(char* args, const PciDevice* grant, bool console, Output& out) {
  Pipeline pl;
  pl.count = 1;
  pl.stages[0] = {args};
  pl.has_in = false;
  pl.has_out = false;
  pl.append = false;
  return RunStages(pl, false, grant, console, out);
}
