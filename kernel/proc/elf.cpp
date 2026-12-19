#include "proc/elf.hpp"

#include "memory/frame.hpp"
#include "memory/memory.hpp"

extern "C" void* memset(void*, int, size_t);
extern "C" void* memcpy(void*, const void*, size_t);

namespace {

struct Elf64Header {
  uint8_t ident[16];
  uint16_t type;
  uint16_t machine;
  uint32_t version;
  uint64_t entry;
  uint64_t phoff;
  uint64_t shoff;
  uint32_t flags;
  uint16_t ehsize;
  uint16_t phentsize;
  uint16_t phnum;
  uint16_t shentsize;
  uint16_t shnum;
  uint16_t shstrndx;
};

struct Elf64Phdr {
  uint32_t type;
  uint32_t flags;
  uint64_t offset;
  uint64_t vaddr;
  uint64_t paddr;
  uint64_t filesz;
  uint64_t memsz;
  uint64_t align;
};

constexpr uint16_t kEtExec = 2;
constexpr uint16_t kEmX86_64 = 62;
constexpr uint32_t kPtLoad = 1;
constexpr uint32_t kPfX = 1;
constexpr uint32_t kPfW = 2;
constexpr uint64_t kUserMin = 0x1000;
constexpr uint64_t kUserStackBottom = kUserStackTop - kUserStackSize;
constexpr size_t kMaxPhdrs = 32;

const char* LoadSegment(AddressSpace* as, const uint8_t* data, size_t len,
                        const Elf64Phdr& ph) {
  if (ph.filesz > ph.memsz || ph.offset > len || ph.filesz > len - ph.offset) {
    return "segment outside file";
  }
  if (ph.memsz == 0) {
    return nullptr;
  }
  if (ph.vaddr < kUserMin || ph.vaddr >= kUserStackBottom ||
      ph.memsz > kUserStackBottom - ph.vaddr) {
    return "segment address out of range";
  }
  uint64_t flags = 0;
  if ((ph.flags & kPfW) != 0) {
    flags |= kPageWritable;
  }
  if ((ph.flags & kPfX) == 0) {
    flags |= kPageNoExecute;
  }
  const uint64_t first = ph.vaddr & ~(kPageSize - 1);
  const uint64_t last = (ph.vaddr + ph.memsz + kPageSize - 1) & ~(kPageSize - 1);
  for (uint64_t page = first; page < last; page += kPageSize) {
    const uint64_t frame = AllocPage();
    if (frame == 0) {
      return "out of memory";
    }
    uint8_t* dst = static_cast<uint8_t*>(PhysToVirt(frame));
    memset(dst, 0, kPageSize);
    // このページに掛かるファイル内容の範囲 [from, to) (仮想アドレス)
    const uint64_t from = page > ph.vaddr ? page : ph.vaddr;
    const uint64_t file_end = ph.vaddr + ph.filesz;
    const uint64_t to = page + kPageSize < file_end ? page + kPageSize : file_end;
    if (from < to) {
      memcpy(dst + (from - page), data + ph.offset + (from - ph.vaddr),
             to - from);
    }
    if (!MapUserPage(as, page, frame, flags)) {
      FreePage(frame);
      return "overlapping segments";
    }
  }
  return nullptr;
}

}  // namespace

const char* ElfLoad(AddressSpace* as, const uint8_t* data, size_t len,
                    uint64_t* entry) {
  if (len < sizeof(Elf64Header)) {
    return "not an ELF file";
  }
  const Elf64Header& eh = *reinterpret_cast<const Elf64Header*>(data);
  if (eh.ident[0] != 0x7f || eh.ident[1] != 'E' || eh.ident[2] != 'L' ||
      eh.ident[3] != 'F') {
    return "not an ELF file";
  }
  if (eh.ident[4] != 2 || eh.ident[5] != 1 || eh.machine != kEmX86_64) {
    return "not a 64-bit x86_64 ELF";
  }
  if (eh.type != kEtExec) {
    return "not a static executable";
  }
  if (eh.phentsize != sizeof(Elf64Phdr) || eh.phnum == 0 ||
      eh.phnum > kMaxPhdrs || eh.phoff > len ||
      eh.phnum * sizeof(Elf64Phdr) > len - eh.phoff) {
    return "bad program header table";
  }

  bool entry_executable = false;
  for (uint16_t i = 0; i < eh.phnum; ++i) {
    Elf64Phdr ph;
    memcpy(&ph, data + eh.phoff + i * sizeof(Elf64Phdr), sizeof(ph));
    if (ph.type != kPtLoad) {
      continue;
    }
    const char* error = LoadSegment(as, data, len, ph);
    if (error != nullptr) {
      return error;
    }
    if ((ph.flags & kPfX) != 0 && eh.entry >= ph.vaddr &&
        eh.entry - ph.vaddr < ph.memsz) {
      entry_executable = true;
    }
  }
  if (!entry_executable) {
    return "entry point not in an executable segment";
  }
  *entry = eh.entry;
  return nullptr;
}
