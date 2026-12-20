#pragma once

#include <cstddef>
#include <cstdint>

#include "graphics/frame_buffer_config.hpp"

constexpr uint64_t kPagePresent = 1ull;
constexpr uint64_t kPageWritable = 1ull << 1;
constexpr uint64_t kPageUser = 1ull << 2;
constexpr uint64_t kPageWriteThrough = 1ull << 3;
constexpr uint64_t kPageCacheDisable = 1ull << 4;
constexpr uint64_t kPageHuge = 1ull << 7;
// 4KiB PTEのPATビット。PA4=WCなのでこのビットだけでWC属性になる
constexpr uint64_t kPagePat = 1ull << 7;
constexpr uint64_t kPageNoExecute = 1ull << 63;

// ユーザ空間は下位正準アドレス半分(PML4 0-255)。上位半分は全アドレス空間で共有
constexpr uint64_t kUserSpaceEnd = 0x0000800000000000ull;

struct PageMapEntry {
  uint64_t data;

  void Set(uint64_t phys_addr, uint64_t flags) {
    data = (phys_addr & 0x000ffffffffff000ull) | flags;
  }

  uint64_t Pointer() const { return data & 0x000ffffffffff000ull; }

  bool Present() const { return (data & kPagePresent) != 0; }
};

inline int PML4Index(uint64_t addr) { return static_cast<int>((addr >> 39) & 0x1ff); }
inline int PDPTIndex(uint64_t addr) { return static_cast<int>((addr >> 30) & 0x1ff); }
inline int PDIndex(uint64_t addr) { return static_cast<int>((addr >> 21) & 0x1ff); }
inline int PTIndex(uint64_t addr) { return static_cast<int>((addr >> 12) & 0x1ff); }

void InitializePaging(const FrameBufferConfig& frame_buffer_config,
                      uint64_t rsdp_phys);
uint64_t PagingCR3();
uint64_t PagingMapEnd();
bool MapPage(uint64_t virt, uint64_t phys, uint64_t flags);
bool UnmapPage(uint64_t virt);
bool Translate(uint64_t virt, uint64_t* phys);
void* MapMmio(uint64_t phys, uint64_t size);

struct AddressSpace {
  uint64_t pml4_phys;
};

// 上位半分は カーネルPML4 のエントリをコピーして共有する。起動時に上位256個の
// PML4エントリを確保済みなので、後からカーネル側の新規マップが共有を壊さない
AddressSpace* AddressSpaceCreate();
// ユーザ半分のページテーブルと、そこにマップされた全フレームを解放する。
// 葉のフレームはこの空間が所有する前提
void AddressSpaceDestroy(AddressSpace* as);
// 全階層にUserビットを立ててマップする。マップ済みなら失敗
bool MapUserPage(AddressSpace* as, uint64_t virt, uint64_t phys,
                 uint64_t flags);
// virt のページのマップを外す。フレームは解放しない(所有者が別にある時用)
void UnmapUserPage(AddressSpace* as, uint64_t virt);
// ユーザ空間の virt がUserビット付きでマップされているか。write なら書込可も要求
bool UserTranslate(const AddressSpace* as, uint64_t virt, bool write,
                   uint64_t* phys);
// ユーザ空間とカーネルバッファ間のコピー。範囲が全てユーザ権限でマップ済みの時だけ成功
bool UserCopy(const AddressSpace* as, uint64_t user_addr, void* kernel_buf,
              size_t len, bool to_user);
