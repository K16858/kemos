#pragma once

#include "block/block.hpp"

// Scans every block device registered so far for a GPT or MBR partition table
// and registers each partition as a child device named "<disk>p<N>" (N is the
// table slot, starting at 1). Run it once after the disk drivers.
void InitializePartitions();

// Drops the partitions registered for `disk` and scans its table again.
void RescanPartitions(BlockDevice* disk);

// Returns the disk a partition device belongs to, nullptr for anything else.
const BlockDevice* PartitionParent(const BlockDevice* dev);

// Copies a GPT partition's unique GUID (zero for an MBR partition). Returns
// false if `dev` is not a partition.
bool PartitionGuid(const BlockDevice* dev, uint8_t guid[16]);
