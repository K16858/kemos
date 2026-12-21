#!/usr/bin/env python3
"""Build the compact Unifont subset table (unifont.bin) from a BDF file.

Layout (little endian): u32 run_count, then runs of
{u16 first, u16 last, u16 cells, u16 pad, u32 offset}, then glyph bitmaps.
A glyph is 16 bytes for 1 cell and 32 bytes (2 bytes per row) for 2 cells.
"""

import struct
import sys
import unicodedata

RANGES = [
    (0x0100, 0x04FF),
    (0x2000, 0x206F),
    (0x20A0, 0x20CF),
    (0x2100, 0x214F),
    (0x2190, 0x22FF),
    (0x2460, 0x24FF),
    (0x2500, 0x26FF),
    (0x3000, 0x30FF),
    (0x31F0, 0x31FF),
    (0x3200, 0x33FF),
    (0x4E00, 0x9FFF),
    (0xF900, 0xFAFF),
    (0xFF00, 0xFFEF),
    (0xFFFD, 0xFFFD),
]


def wanted(code):
    return any(lo <= code <= hi for lo, hi in RANGES)


def parse_bdf(path):
    glyphs = {}
    code = None
    rows = None
    with open(path, encoding="utf-8") as f:
        for line in f:
            line = line.strip()
            if line.startswith("ENCODING "):
                code = int(line.split()[1])
            elif line == "BITMAP":
                rows = []
            elif line == "ENDCHAR":
                if code is not None and wanted(code):
                    glyphs[code] = rows
                code = None
                rows = None
            elif rows is not None:
                rows.append(line)
    return glyphs


def main():
    glyphs = parse_bdf(sys.argv[1])
    entries = []
    dropped = 0
    for code in sorted(glyphs):
        rows = glyphs[code]
        assert len(rows) == 16
        glyph_cells = len(rows[0]) // 2
        width_class = unicodedata.east_asian_width(chr(code))
        cells = 2 if width_class in "WF" or (width_class == "A" and glyph_cells == 2) else 1
        if glyph_cells > cells:
            dropped += 1
            continue
        if cells == 2:
            data = b"".join(int(r.ljust(4, "0"), 16).to_bytes(2, "big") for r in rows)
        else:
            data = bytes(int(r, 16) for r in rows)
        entries.append((code, cells, data))

    runs = []
    blob = bytearray()
    for code, cells, data in entries:
        if runs and runs[-1][1] == code - 1 and runs[-1][2] == cells:
            runs[-1][1] = code
        else:
            runs.append([code, code, cells, len(blob)])
        blob += data

    out = bytearray(struct.pack("<I", len(runs)))
    for first, last, cells, offset in runs:
        out += struct.pack("<HHHHI", first, last, cells, 0, offset)
    out += blob
    with open(sys.argv[2], "wb") as f:
        f.write(out)
    print(f"{len(entries)} glyphs, {len(runs)} runs, {len(out)} bytes, "
          f"{dropped} dropped (wider than cell width)")


main()
