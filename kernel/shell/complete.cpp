#include "shell/complete.hpp"

#include <cstring>

#include "fs/vfs.hpp"
#include "input/readline.hpp"
#include "shell/command.hpp"
#include "shell/printk.hpp"

namespace {

constexpr size_t kLineMax = 4096;
constexpr size_t kMaxCandidates = 64;
constexpr size_t kCandidateMax = kVfsNameMax + 2;

char g_line[kLineMax];
char g_candidates[kMaxCandidates][kCandidateMax];
size_t g_count = 0;
bool g_more = false;

char Lower(char c) { return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c; }

bool HasPrefix(const char* name, const char* prefix, size_t n) {
  for (size_t i = 0; i < n; ++i) {
    if (Lower(name[i]) != Lower(prefix[i])) {
      return false;
    }
  }
  return true;
}

void AddCandidate(const char* name, bool dir) {
  if (g_count == kMaxCandidates) {
    g_more = true;
    return;
  }
  const size_t n = strlen(name);
  if (n + 2 > kCandidateMax || strchr(name, ' ') != nullptr) {
    return;
  }
  memcpy(g_candidates[g_count], name, n);
  g_candidates[g_count][n] = dir ? '/' : '\0';
  g_candidates[g_count][n + dir] = '\0';
  ++g_count;
}

void CollectCommands(const char* prefix, size_t n) {
  for (size_t i = 0; i < CommandCount(); ++i) {
    if (HasPrefix(CommandAt(i).name, prefix, n) &&
        strlen(CommandAt(i).name) >= n) {
      AddCandidate(CommandAt(i).name, false);
    }
  }
}

// Returns the length of the last path component (the part being completed).
size_t CollectPaths(const char* word, size_t length) {
  const char* base = word;
  for (const char* c = word; c < word + length; ++c) {
    if (*c == '/') {
      base = c + 1;
    }
  }
  char dir[kVfsPathMax];
  const size_t dir_len = static_cast<size_t>(base - word);
  const size_t base_len = length - dir_len;
  if (dir_len >= sizeof(dir)) {
    return base_len;
  }
  if (dir_len == 0) {
    strcpy(dir, ".");
  } else {
    memcpy(dir, word, dir_len);
    dir[dir_len] = '\0';
  }
  int fd;
  if (VfsOpen(dir, kVfsRead, &fd) != FsError::kOk) {
    return base_len;
  }
  VfsDirEntry entry;
  bool got;
  while (VfsReadDir(fd, &entry, &got) == FsError::kOk && got) {
    if (strcmp(entry.name, ".") != 0 && strcmp(entry.name, "..") != 0 &&
        strlen(entry.name) >= base_len &&
        HasPrefix(entry.name, base, base_len)) {
      AddCandidate(entry.name, entry.is_dir);
    }
  }
  VfsClose(fd);
  return base_len;
}

size_t CommonPrefix() {
  size_t n = strlen(g_candidates[0]);
  for (size_t i = 1; i < g_count; ++i) {
    size_t k = 0;
    while (k < n && Lower(g_candidates[0][k]) == Lower(g_candidates[i][k])) {
      ++k;
    }
    n = k;
  }
  return n;
}

}  // namespace

void ShellCompleteTab(void (*print_prompt)()) {
  size_t cursor;
  if (!ReadLineTakeTab(g_line, sizeof(g_line), &cursor)) {
    return;
  }
  size_t start = cursor;
  while (start > 0 && g_line[start - 1] != ' ') {
    --start;
  }
  size_t length = cursor - start;
  size_t lead = 0;
  while (lead < start && g_line[lead] == ' ') {
    ++lead;
  }

  g_count = 0;
  g_more = false;
  if (lead == start) {
    CollectCommands(g_line + start, length);
  } else {
    length = CollectPaths(g_line + start, length);
  }
  if (g_count == 0) {
    return;
  }

  size_t common = CommonPrefix();
  if (common > length) {
    char text[kCandidateMax + 1];
    memcpy(text, g_candidates[0] + length, common - length);
    text[common - length] = '\0';
    if (g_count == 1 && text[common - length - 1] != '/') {
      text[common - length] = ' ';
      text[common - length + 1] = '\0';
    }
    ReadLineInsert(text);
    return;
  }
  if (g_count == 1) {
    if (g_candidates[0][common - 1] != '/') {
      ReadLineInsert(" ");
    }
    return;
  }
  printk_console("\n");
  for (size_t i = 0; i < g_count; ++i) {
    printk_console("%s  ", g_candidates[i]);
  }
  printk_console(g_more ? "...\n" : "\n");
  print_prompt();
  ReadLineReprint();
}
