#!/usr/bin/env python3
"""Packs the on-device toolchain into a tar archive.

usage: make_sdk.py OUT DEST=SRC ...

DEST is a slash-separated path inside the archive, SRC a host file. Parent
directories are added as entries. Fixed metadata keeps the archive
reproducible. The loader passes the archive to the kernel, and make_disk.py
--sdk unpacks it into a test image.
"""
import io
import sys
import tarfile


def main():
    out, items = sys.argv[1], sys.argv[2:]
    files = {}
    for item in items:
        dest, src = item.split("=", 1)
        with open(src, "rb") as f:
            files[dest] = f.read()
    dirs = sorted({"/".join(p.split("/")[:i])
                   for p in files for i in range(1, len(p.split("/")))})
    with tarfile.open(out, "w", format=tarfile.USTAR_FORMAT) as tar:
        for d in dirs:
            info = tarfile.TarInfo(d)
            info.type = tarfile.DIRTYPE
            info.mode = 0o755
            tar.addfile(info)
        for path in sorted(files):
            info = tarfile.TarInfo(path)
            info.size = len(files[path])
            info.mode = 0o644
            tar.addfile(info, io.BytesIO(files[path]))


if __name__ == "__main__":
    main()
