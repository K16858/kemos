#!/usr/bin/env python3
"""Builds a reproducible test disk image with one FAT32 partition.

usage: make_disk.py IMAGE [--size-mib N] [--mbr] [--bin-dir DIR]
                         [--file DEST=SRC ...] [--sdk TAR]
                         [--config KEY=VALUE ...] [--guid-seed N] [--live]

The image has a protective MBR + GPT (primary and backup) by default, or a
plain MBR with --mbr. The single partition starts at LBA 2048 and is formatted
with mkfs.fat (no root needed). Check it from the host by extracting the
partition (dd bs=512 skip=2048 count=SECTORS) and running fsck.fat -n on it.

--file DEST=SRC stores a host file at a root or nested path, for example
kernel.elf or EFI/BOOT/BOOTX64.EFI.

--sdk TAR (from make_sdk.py) unpacks the on-device toolchain files.

--live stores the /kemos-live marker: the loader tells the kernel it booted
from live media, which then offers `setup` instead of acting as an install.

Every *.elf in --bin-dir (default user/build) is stored as /bin/<name without
.elf>. There is no mtools here, so the FAT32 structures are written directly:
all names get long-name entries and a fixed timestamp keeps the image
reproducible.
"""
import glob
import os
import argparse
import tarfile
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
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FAT_DATE = ((2024 - 1980) << 9) | (1 << 5) | 1
ATTR_DIR = 0x10
ATTR_LFN = 0x0F
EOC = 0x0FFFFFFF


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


def write_gpt(f, total, guid_seed, label):
    last = total - 34
    entry = bytearray(ENTRY_SIZE)
    entry[0:16] = ESP_TYPE
    entry[16:32] = PART_GUID[:-1] + bytes([PART_GUID[-1] + guid_seed])
    struct.pack_into("<QQQ", entry, 32, FIRST_LBA, last, 0)
    entry[56:56 + 2 * len(label)] = label.encode("utf-16-le")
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


class Fat32:
    """Minimal writer for a freshly formatted FAT32 volume."""

    def __init__(self, f, offset):
        self.f = f
        self.offset = offset
        f.seek(offset)
        bpb = f.read(SECTOR)
        self.bps, self.spc, reserved, nfats = struct.unpack_from("<HBHB", bpb, 11)
        self.fat_sectors, = struct.unpack_from("<I", bpb, 36)
        self.root, = struct.unpack_from("<I", bpb, 44)
        self.fsinfo, = struct.unpack_from("<H", bpb, 48)
        self.nfats = nfats
        self.fat_start = reserved
        self.data_start = reserved + nfats * self.fat_sectors
        self.cluster_bytes = self.bps * self.spc
        f.seek(offset + self.fat_start * self.bps)
        self.fat = bytearray(f.read(self.fat_sectors * self.bps))
        self.allocated = 0

    def entry(self, c):
        return struct.unpack_from("<I", self.fat, c * 4)[0] & 0x0FFFFFFF

    def set_entry(self, c, v):
        struct.pack_into("<I", self.fat, c * 4, v)

    def alloc(self, nbytes):
        count = max(1, -(-nbytes // self.cluster_bytes))
        chain = []
        c = 2
        while len(chain) < count:
            if self.entry(c) == 0:
                chain.append(c)
            c += 1
        for a, b in zip(chain, chain[1:]):
            self.set_entry(a, b)
        self.set_entry(chain[-1], EOC)
        self.allocated += count
        return chain

    def chain_of(self, first):
        chain = [first]
        while self.entry(chain[-1]) < 0x0FFFFFF8:
            chain.append(self.entry(chain[-1]))
        return chain

    def write_chain(self, chain, data):
        for i, c in enumerate(chain):
            self.f.seek(self.offset + (self.data_start + (c - 2) * self.spc) * self.bps)
            piece = data[i * self.cluster_bytes:(i + 1) * self.cluster_bytes]
            self.f.write(piece.ljust(self.cluster_bytes, b"\x00"))

    def finish(self):
        for i in range(self.nfats):
            self.f.seek(self.offset + (self.fat_start + i * self.fat_sectors) * self.bps)
            self.f.write(self.fat)
        self.f.seek(self.offset + self.fsinfo * self.bps)
        info = bytearray(self.f.read(self.bps))
        free, = struct.unpack_from("<I", info, 488)
        struct.pack_into("<I", info, 488, free - self.allocated)
        self.f.seek(self.offset + self.fsinfo * self.bps)
        self.f.write(info)


def short_entry(short, attr, cluster, size):
    return (short + struct.pack("<BBBHHHHHHHI", attr, 0, 0, 0, FAT_DATE, FAT_DATE,
                                cluster >> 16, 0, FAT_DATE, cluster & 0xFFFF, size))


def dir_entries(name, short, attr, cluster, size):
    """Long-name entries followed by the short entry, for one directory item."""
    csum = 0
    for b in short:
        csum = (((csum & 1) << 7) + (csum >> 1) + b) & 0xFF
    units = list(name.encode("utf-16-le"))
    chars = [units[i] | units[i + 1] << 8 for i in range(0, len(units), 2)] + [0]
    chars += [0xFFFF] * (-len(chars) % 13)
    out = []
    for seq in range(len(chars) // 13, 0, -1):
        part = chars[(seq - 1) * 13:seq * 13]
        e = bytearray(32)
        e[0] = seq | (0x40 if seq == len(chars) // 13 else 0)
        e[11] = ATTR_LFN
        e[13] = csum
        for i, off in enumerate([1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30]):
            struct.pack_into("<H", e, off, part[i])
        out.append(bytes(e))
    return out + [short_entry(short, attr, cluster, size)]


def short_name(name, used):
    base = name.upper().split(".")[0].replace(" ", "")
    ext = name.upper().rsplit(".", 1)[1][:3] if "." in name else ""
    base, ext = ("".join(c if c.isascii() else "_" for c in part) for part in (base, ext))
    if len(base) > 8:
        base = base[:6] + "~1"
    short = (base.ljust(8) + ext.ljust(3)).encode("ascii")
    assert short not in used, name
    used.add(short)
    return short


def bin_files(bin_dir):
    files = {}
    for path in sorted(glob.glob(os.path.join(bin_dir, "*.elf"))):
        with open(path, "rb") as g:
            files["bin/" + os.path.basename(path)[:-len(".elf")]] = g.read()
    return files


def build_tree(files):
    tree = {}
    for path, data in files.items():
        *dirs, name = path.split("/")
        node = tree
        for d in dirs:
            node = node.setdefault(d, {})
        node[name] = data
    return tree


def write_dir(fat, tree, parent):
    """Writes the items of tree, returns their directory entries."""
    used = set()
    entries = []
    for name, item in tree.items():
        short = short_name(name, used)
        if isinstance(item, dict):
            bound = sum(len(n) // 13 + 2 for n in item) + 2
            chain = fat.alloc(bound * 32)
            body = [short_entry(b".".ljust(11), ATTR_DIR, chain[0], 0),
                    short_entry(b"..".ljust(11), ATTR_DIR, parent, 0)]
            body += write_dir(fat, item, chain[0])
            fat.write_chain(chain, b"".join(body))
            entries += dir_entries(name, short, ATTR_DIR, chain[0], 0)
        else:
            chain = fat.alloc(len(item))
            fat.write_chain(chain, item)
            entries += dir_entries(name, short, 0x20, chain[0], len(item))
    return entries


def populate(f, offset, files):
    """files maps a slash-separated path to its contents."""
    fat = Fat32(f, offset)
    root_chain = fat.chain_of(fat.root)
    root = bytearray()
    for c in root_chain:
        f.seek(offset + (fat.data_start + (c - 2) * fat.spc) * fat.bps)
        root += f.read(fat.cluster_bytes)
    slot = 0
    while root[slot * 32] != 0:
        slot += 1
    new = b"".join(write_dir(fat, build_tree(files), 0))
    missing = slot * 32 + len(new) - len(root)
    if missing > 0:
        more = fat.alloc(missing)
        fat.set_entry(root_chain[-1], more[0])
        root_chain += more
        root += bytes(len(more) * fat.cluster_bytes)
    root[slot * 32:slot * 32 + len(new)] = new
    fat.write_chain(root_chain, bytes(root))
    fat.finish()


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("image")
    ap.add_argument("--size-mib", type=int, default=64)
    ap.add_argument("--bin-dir", default=os.path.join(ROOT, "user", "build"))
    ap.add_argument("--mbr", action="store_true", help="plain MBR instead of GPT")
    ap.add_argument("--file", action="append", default=[], metavar="DEST=SRC",
                    help="store the host file SRC at DEST (slash-separated path)")
    ap.add_argument("--sdk", metavar="TAR",
                    help="unpack this make_sdk.py archive into the volume")
    ap.add_argument("--config", action="append", default=[], metavar="KEY=VALUE",
                    help="write /etc/kemos.conf with these lines (test values "
                         "only, never a real key)")
    ap.add_argument("--guid-seed", type=int, default=0,
                    help="make the partition GUID differ between images")
    ap.add_argument("--live", action="store_true",
                    help="mark the image as live media (/kemos-live)")
    args = ap.parse_args()

    total = args.size_mib * 1024 * 1024 // SECTOR
    label = "KEMOSLIVE" if args.live else "KEMOSTEST"
    with open(args.image, "wb") as f:
        f.truncate(total * SECTOR)
        if args.mbr:
            part_sectors = total - FIRST_LBA
            f.write(mbr(total, 0x0C, part_sectors))
        else:
            part_sectors = write_gpt(f, total, args.guid_seed, label)
    subprocess.run(["mkfs.fat", "-F", "32", "-n", label, "-i", "4B454D4F",
                    "--offset", str(FIRST_LBA), args.image,
                    str(part_sectors // 2)], check=True)
    with open(args.image, "r+b") as f:
        files = bin_files(args.bin_dir)
        for item in args.file:
            dest, src = item.split("=", 1)
            with open(src, "rb") as g:
                files[dest] = g.read()
        if args.sdk:
            with tarfile.open(args.sdk) as tar:
                for member in tar:
                    if member.isfile():
                        files[member.name] = tar.extractfile(member).read()
        if args.live:
            files["kemos-live"] = b"KEMOS live media\n"
        if args.config:
            files["etc/kemos.conf"] = "".join(l + "\n" for l in args.config).encode()
        populate(f, FIRST_LBA * SECTOR, files)


if __name__ == "__main__":
    main()
