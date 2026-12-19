#!/usr/bin/env python3
"""Builds a reproducible test disk image with one FAT32 partition.

usage: make_test_disk.py IMAGE [--size-mib N] [--mbr]

The image has a protective MBR + GPT (primary and backup) by default, or a
plain MBR with --mbr. The single partition starts at LBA 2048 and is formatted
with mkfs.fat (no root needed). Check it from the host by extracting the
partition (dd bs=512 skip=2048 count=SECTORS) and running fsck.fat -n on it.
"""
import argparse
import struct
import subprocess
import zlib

SECTOR = 512
FIRST_LBA = 2048
ENTRY_COUNT = 128
ENTRY_SIZE = 128
ESP_TYPE = bytes.fromhex("28732ac11ff8d211ba4b00a0c93ec93b")  # EFI System, mixed-endian
DISK_GUID = bytes(range(1, 17))
PART_GUID = bytes(range(17, 33))


def chs_dummy():
    return b"\xfe\xff\xff"


def mbr(total, part_type, part_sectors):
    entry = (b"\x00" + chs_dummy() + bytes([part_type]) + chs_dummy()
             + struct.pack("<II", FIRST_LBA if part_type != 0xEE else 1, part_sectors))
    sector = bytearray(SECTOR)
    sector[446:446 + 16] = entry
    sector[510:512] = b"\x55\xaa"
    return bytes(sector)


def gpt_header(total, my_lba, other_lba, entries_lba, entries_crc):
    h = bytearray(92)
    h[0:8] = b"EFI PART"
    struct.pack_into("<IIII", h, 8, 0x00010000, 92, 0, 0)
    struct.pack_into("<QQQQ", h, 24, my_lba, other_lba, FIRST_LBA, total - 34)
    h[56:72] = DISK_GUID
    struct.pack_into("<QIII", h, 72, entries_lba, ENTRY_COUNT, ENTRY_SIZE,
                     entries_crc)
    struct.pack_into("<I", h, 16, zlib.crc32(bytes(h)))
    return bytes(h).ljust(SECTOR, b"\x00")


def write_gpt(f, total):
    last = total - 34
    entry = bytearray(ENTRY_SIZE)
    entry[0:16] = ESP_TYPE
    entry[16:32] = PART_GUID
    struct.pack_into("<QQQ", entry, 32, FIRST_LBA, last, 0)
    entry[56:56 + 2 * 8] = "KEMOSTEST"[:8].encode("utf-16-le")
    entries = bytes(entry).ljust(ENTRY_COUNT * ENTRY_SIZE, b"\x00")
    crc = zlib.crc32(entries)
    f.seek(0)
    f.write(mbr(total, 0xEE, min(total - 1, 0xFFFFFFFF)))
    f.write(gpt_header(total, 1, total - 1, 2, crc))
    f.write(entries)
    f.seek((total - 33) * SECTOR)
    f.write(entries)
    f.write(gpt_header(total, total - 1, 1, total - 33, crc))
    return last - FIRST_LBA + 1


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("image")
    ap.add_argument("--size-mib", type=int, default=64)
    ap.add_argument("--mbr", action="store_true", help="plain MBR instead of GPT")
    args = ap.parse_args()

    total = args.size_mib * 1024 * 1024 // SECTOR
    with open(args.image, "wb") as f:
        f.truncate(total * SECTOR)
        if args.mbr:
            part_sectors = total - FIRST_LBA
            f.write(mbr(total, 0x0C, part_sectors))
        else:
            part_sectors = write_gpt(f, total)
    subprocess.run(["mkfs.fat", "-F", "32", "-n", "KEMOSTEST", "-i", "4B454D4F",
                    "--offset", str(FIRST_LBA), args.image,
                    str(part_sectors // 2)], check=True)


if __name__ == "__main__":
    main()
