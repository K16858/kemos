#!/usr/bin/env python3
"""Runs every shell command with --json under QEMU and validates the output.

usage: test_json.py [--machine pc|q35|q35-full]
"""
import argparse
import json
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

# (command, expected "ok"); NEEDS_MSI = ok only on machines whose NIC has MSI
NEEDS_MSI = object()
NEEDS_XHCI = object()
NEEDS_NVME = object()
CASES = [
    ("help", True),
    ("echo hi \"q\" --json", True),
    ("heap", True),
    ("uptime", True),
    ("sleep 1", True),
    ("memmap", True),
    ("memmap -a", True),
    ("pages", True),
    ("alloc", True),
    ("free 1234", False),
    ("free zz", False),
    ("paging", True),
    ("map test", True),
    ("map 1000", True),
    ("map ffffc00000000000", True),
    ("memmap x", False),
    ("fault xx", False),
    ("acpi", True),
    ("apic", True),
    ("date", True),
    ("lspci", True),
    ("lspci -v", True),
    ("lspci -x", False),
    ("ifconfig", True),
    ("ifconfig x", False),
    ("arping 10.0.2.2", True),
    ("arping 10.0.2", False),
    ("arping", False),
    ("irqtest", NEEDS_MSI),
    ("irqtest msix", NEEDS_MSI),
    ("irqtest x", False),
    ("usb", NEEDS_XHCI),
    ("usb x", False),
    ("lsblk", True),
    ("dread nvme0n1 0", NEEDS_NVME),
    ("dread nvme0n1 0 2", NEEDS_NVME),
    ("dread nvme0n1 0 9", False),
    ("dread nvme0n1 99999999", False),
    ("dread nosuch 0", False),
    ("dwrite-test nvme0n1 100", NEEDS_NVME),
    ("dwrite-test nvme0n1", False),
    ("ps", True),
    ("spawn counter", True),
    ("spawn x", False),
    ("kill 1", False),
    ("kill 0", False),
    ("kill zz", False),
    ("kill 99", False),
    ("bogus", False),
]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("-m", "--machine", default="pc",
                    help="machine preset passed to test_qemu.py")
    args = ap.parse_args()
    cmds = [c if "--json" in c else c + " --json" for c, _ in CASES]
    proc = subprocess.run(
        [sys.executable, os.path.join(ROOT, "scripts", "test_qemu.py"),
         "--machine", args.machine] + cmds,
        capture_output=True, text=True)
    if proc.returncode:
        sys.exit("test_qemu.py exit %d: %s" % (proc.returncode, proc.stderr.strip()))
    out = proc.stdout
    failed = 0
    for cmd, (_, want_ok) in zip(cmds, CASES):
        if want_ok is NEEDS_MSI:
            want_ok = args.machine != "pc"
        elif want_ok is NEEDS_XHCI or want_ok is NEEDS_NVME:
            want_ok = args.machine == "q35-full"
        lines = out.split("> " + cmd + "\n", 1)[1].split("\n> ", 1)[0]
        lines = lines.strip().split("\n")
        try:
            if len(lines) != 1:
                raise ValueError("expected one line, got %d" % len(lines))
            doc = json.loads(lines[0])
            if doc.get("ok") is not want_ok:
                raise ValueError("ok != %s" % want_ok)
            if not want_ok and "error" not in doc:
                raise ValueError("missing error")
            print("PASS %-28s %s" % (cmd, lines[0][:100]))
        except ValueError as e:
            failed += 1
            print("FAIL %-28s %s: %r" % (cmd, e, lines))
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
