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

bool WordIsAgent(const char* args, int index) {
  size_t len;
  const char* word = Word(args, index, &len);
  if (word == nullptr) {
    return false;
  }
  if (len >= 6 && memcmp(word + len - 6, "/agent", 6) == 0) {
    return true;
  }
  return len == 5 && memcmp(word, "agent", 5) == 0;
}

bool ContainsNoCase(const char* s, const char* needle) {
  const size_t n = strlen(needle);
  for (; *s != '\0'; ++s) {
    size_t i = 0;
    while (i < n && s[i] != '\0' && ((s[i] | 0x20) == needle[i])) {
      ++i;
    }
    if (i == n) {
      return true;
    }
  }
  return false;
}

}  // namespace

const char* ProgramOriginRefusal(const char* cmd, const char* args) {
  if (ContainsNoCase(args, "kemos.con")) {
    return "the config file holds secrets; use the console";
  }
  if (StrEq(cmd, "install")) {
    return "install must be run from the console";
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
  if (StrEq(cmd, "run") && WordIsAgent(args, WordIs(args, 0, "-b") ? 1 : 0)) {
    return "the agent cannot start itself";
  }
  return nullptr;
}
