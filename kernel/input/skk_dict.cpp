#include "input/skk_dict.hpp"

#include <cstring>

#include "fs/vfs.hpp"
#include "memory/frame.hpp"
#include "memory/memory.hpp"

namespace {

const char* g_data = nullptr;
size_t g_size = 0;

}  // namespace

bool SkkLoad() {
  if (g_data != nullptr) {
    return true;
  }
  VfsStatInfo info;
  if (VfsStat(kSkkDictionaryPath, &info) != FsError::kOk || info.size == 0) {
    return false;
  }
  const unsigned long long pages = (info.size + kPageSize - 1) / kPageSize;
  const unsigned long long phys = AllocPages(pages);
  if (phys == 0) {
    return false;
  }
  char* data = static_cast<char*>(PhysToVirt(phys));
  uint32_t size;
  if (VfsReadFile(kSkkDictionaryPath, data, info.size, &size) != FsError::kOk ||
      data[size - 1] != '\n') {
    for (unsigned long long i = 0; i < pages; ++i) {
      FreePage(phys + i * kPageSize);
    }
    return false;
  }
  g_data = data;
  g_size = size;
  return true;
}

const char* SkkLookup(const char* reading, size_t* len) {
  const size_t n = strlen(reading);
  size_t low = 0;
  size_t high = g_size;
  // Both bounds stay at the start of a line.
  while (low < high) {
    size_t start = low + (high - low) / 2;
    while (start > low && g_data[start - 1] != '\n') {
      --start;
    }
    size_t end = start;
    size_t key = 0;
    while (g_data[end] != '\n') {
      if (g_data[end] == ' ' && key == 0) {
        key = end - start;
      }
      ++end;
    }
    int order = memcmp(g_data + start, reading, key < n ? key : n);
    if (order == 0) {
      order = key < n ? -1 : key > n ? 1 : 0;
    }
    if (order == 0) {
      *len = end - start - key - 1;
      return g_data + start + key + 1;
    }
    if (order < 0) {
      low = end + 1;
    } else {
      high = start;
    }
  }
  return nullptr;
}
