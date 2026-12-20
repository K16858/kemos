#pragma once

#include "memory_map.hpp"

#include <Protocol/SimpleFileSystem.h>
#include <Uefi.h>

EFI_STATUS GetMemoryMap(struct MemoryMap *map);
