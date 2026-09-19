#include "memory/paging.hpp"

namespace {

uint64_t g_cr3 = 0;
uint64_t g_map_end = 0;

}  // namespace

uint64_t PagingCR3() {
  return g_cr3;
}

uint64_t PagingMapEnd() {
  return g_map_end;
}

void InitializePaging(const FrameBufferConfig& /*frame_buffer_config*/) {}
