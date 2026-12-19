#pragma once

// Scans every block device registered so far for a GPT or MBR partition table
// and registers each partition as a child device named "<disk>p<N>" (N is the
// table slot, starting at 1). Run it once after the disk drivers.
void InitializePartitions();
