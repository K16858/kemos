#include "shell/program_policy.hpp"

#include <cstddef>
#include <cstring>

#include "shell/command.hpp"

namespace {

const char* Word(const char* args, int index, size_t* len) {
  const char* p = args;
  for (;;) {
    while (*p == ' ') {
      ++p;
    }
    if (*p == '\0') {
      return nullptr;
    }
    const char* start = p;
    while (*p != '\0' && *p != ' ') {
      ++p;
    }
    if (index-- == 0) {
      *len = static_cast<size_t>(p - start);
      return start;
    }
  }
}

bool WordIs(const char* args, int index, const char* expect) {
  size_t len;
  const char* word = Word(args, index, &len);
  return word != nullptr && len == strlen(expect) && memcmp(word, expect, len) == 0;
}

}  // namespace

const char* ProgramOriginRefusal(const char* cmd, const char* args) {
  if (StrEq(cmd, "dread")) {
    return "raw disk reads could expose the config file; run it from the console";
  }
  if (StrEq(cmd, "install") || StrEq(cmd, "upgrade") ||
      StrEq(cmd, "setup")) {
    return "install, upgrade and setup must be run from the console";
  }
  if (StrEq(cmd, "sh")) {
    return "scripts bypass these refusals; run sh from the console";
  }
  if (StrEq(cmd, "svc")) {
    if (WordIs(args, 0, "add")) {
      return "svc add bypasses the trial; run it from the console";
    }
    if (WordIs(args, 0, "commit")) {
      size_t len;
      for (int i = 1; Word(args, i, &len) != nullptr; ++i) {
        if (WordIs(args, i, "approve")) {
          return "svc commit approve needs a human at the console";
        }
      }
    }
  }
  return nullptr;
}
