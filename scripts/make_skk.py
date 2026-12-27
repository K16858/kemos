#!/usr/bin/env python3
"""Converts an SKK dictionary into the form the kernel searches.

usage: make_skk.py OUT SRC

OUT holds one "reading candidate/candidate\\n" line per entry in UTF-8, sorted
by the bytes of the reading. A reading of an inflected word ends with the
consonant that starts its okurigana. Annotations, Emacs Lisp candidates and
entries for numbers, prefixes and suffixes are dropped.
"""
import sys


def main():
    out, src = sys.argv[1], sys.argv[2]
    entries = {}
    with open(src, encoding="euc_jp") as f:
        for line in f:
            if line.startswith(";"):
                continue
            reading, rest = line.rstrip("\n").split(" ", 1)
            if reading[0].isascii() or set(reading) & set("#<>"):
                continue
            words = [c.split(";")[0] for c in rest.strip("/").split("/")]
            words = [w for w in words if not w.startswith("(concat")]
            if words:
                entries[reading.encode()] = "/".join(words).encode()
    with open(out, "wb") as f:
        f.writelines(b"%s %s\n" % item for item in sorted(entries.items()))


if __name__ == "__main__":
    main()
