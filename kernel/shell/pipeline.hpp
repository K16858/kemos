#pragma once

#include "fs/vfs.hpp"
#include "shell/command.hpp"

struct PciDevice;

constexpr int kMaxStages = 4;

struct PipelineStage {
  char* text;
  // run stage (text is "<prog> [args...]") or a built-in command line
  bool program;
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
// the pipe or file input of the rest), the others are "run" programs.
Status RunPipeline(Pipeline& pl, Output& out);

// Runs the single program stage `args` ("[-b] <prog> [args...]", edited in
// place) as `run` and `drvrun` do.
Status RunProgram(char* args, const PciDevice* grant, bool console, Output& out);
