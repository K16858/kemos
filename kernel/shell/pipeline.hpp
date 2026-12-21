#pragma once

#include "fs/vfs.hpp"
#include "proc/process.hpp"
#include "shell/command.hpp"

struct PciDevice;

constexpr int kMaxStages = 4;

struct PipelineStage {
  char* text;
};

struct Pipeline {
  PipelineStage stages[kMaxStages];
  int count;
  char in[kVfsPathMax];
  char out[kVfsPathMax];
  bool has_in;
  bool has_out;
  bool append;

  bool plain() const { return count == 1 && !has_in && !has_out; }
};

// Splits `line` at unquoted '|' and takes unquoted "< file", "> file" and
// ">> file" out of it, editing the line in place. "..." quotes a word
// (\" and \\ are escapes). Returns an error message or nullptr.
const char* PipelineParse(char* line, Pipeline* pl);

// Runs the stages: stage 0 may be a built-in command (its text output is
// the pipe or file input of the rest); every other stage is a program, with or
// without a leading "run".
Status RunPipeline(Pipeline& pl, Output& out);

// Runs the single program stage `args` ("[-b] <prog> [args...]", edited in
// place) as `run` and `drvrun` do.
Status RunProgram(char* args, const PciDevice* grant, bool console, Output& out);

// Output sink writing text to a kFile or kPipeWrite fd entry. A write error
// sets failed and, for a file, error.
struct FdSink {
  FdEntry* fd;
  bool failed;
  const char* error;
};

void FdSinkWrite(void* ctx, const char* text);

// Starts the program argv[0] (resolved as in a pipeline stage) with the given
// stdio. Returns the pid or a negative errno with *error set.
int SpawnProgram(int argc, const char* const* argv, bool background,
                 const ProcessStdio& stdio, bool console, const char** error);
