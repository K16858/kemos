#pragma once

#include <cstdint>

#include "pci/pci.hpp"

struct Process;
struct UserDriver;

// devを占有してプロセスに割り当てる。他が占有中ならnullptr
UserDriver* UdrvCreate(const PciDevice& dev);
// 割り当てを解く。マップ・DMA・MSI・バスマスタを全て解放する。プロセスのアドレス空間が生きている間に呼ぶ
void UdrvRelease(Process* proc);
int64_t UdrvSyscall(Process* proc, uint64_t number, uint64_t a1, uint64_t a2,
                    uint64_t a3, uint64_t a4);
