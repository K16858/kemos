#pragma once

#include "memory/memory_map.hpp"

void InitializeMemoryMap(const MemoryMap& map);
const MemoryMap* GetMemoryMap();
const char* MemoryTypeName(uint32_t type);
