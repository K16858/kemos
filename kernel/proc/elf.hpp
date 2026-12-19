#pragma once

#include <cstddef>
#include <cstdint>

#include "memory/paging.hpp"

constexpr uint64_t kUserStackTop = 0x7ffffffff000ull;
constexpr uint64_t kUserStackSize = 64 * 1024;

// 静的リンクのELF64 (ET_EXEC, x86_64) のPT_LOADをasへマップする。
// 成功ならnullptrを返してentryを設定し、失敗なら理由を返す。
// 失敗時にマップ済みのページはAddressSpaceDestroyが解放する
const char* ElfLoad(AddressSpace* as, const uint8_t* data, size_t len,
                    uint64_t* entry);
