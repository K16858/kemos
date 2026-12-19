#!/usr/bin/env python3
"""Runs every shell command with --json under QEMU and validates the output.

usage: test_json.py [--machine pc|q35|q35-full|q35-fs] [--internet]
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
# needs host internet (SLIRP forwards DNS); only run with --internet
INTERNET = object()
NEEDS_FS = object()  # ok only when a FAT volume is mounted (q35-fs)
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
    ("dhcp", True),
    ("dhcp x", False),
    ("ifconfig", True),
    ("ifconfig x", False),
    ("ping 10.0.2.2 1", True),
    ("ping 10.0.2", False),
    ("ping 10.0.2.2 0", False),
    ("ping 10.0.2.2 99", False),
    ("ping", False),
    ("resolve", False),
    ("resolve a..b", False),
    ("resolve a b", False),
    ("resolve example.com", INTERNET),
    ("resolve api.anthropic.com", INTERNET),
    ("tcptest", False),
    ("tcptest 10.0.2.2", False),
    ("tcptest 10.0.2.2 70000 x", False),
    ("tcptest 10.0.2.2 80", False),
    ("http", False),
    ("http ftp://10.0.2.2/", False),
    ("http http://10.0.2.2:0/", False),
    ("http http://example.com/", INTERNET),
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
    ("mount", True),
    ("mount nvme0n1", False),
    ("mount nosuch /x", False),
    ("df", True),
    ("df x", False),
    ("ls", NEEDS_FS),
    ("ls /nosuch", False),
    ("ls /a /b", False),
    ("stat /", NEEDS_FS),
    ("stat", False),
    ("mkdir /jt", NEEDS_FS),
    ("mkdir /jt/.", False),
    ("write /jt/f.txt hello json", NEEDS_FS),
    ("write /jt", False),
    ("cat /jt/f.txt", NEEDS_FS),
    ("cat /jt", False),
    ("cat", False),
    ("stat /jt/f.txt", NEEDS_FS),
    ("cp /jt/f.txt /jt/Copy_With_A_Long_Name.txt", NEEDS_FS),
    ("ls /jt", NEEDS_FS),
    ("rm /jt", False),
    ("rm /jt/f.txt", NEEDS_FS),
    ("rm /jt/Copy_With_A_Long_Name.txt", NEEDS_FS),
    ("rm /jt/", NEEDS_FS),
    ("rm /jt/.", False),
    ("ps", True),
    ("spawn counter", True),
    ("spawn x", False),
    ("kill 1", False),
    ("kill 0", False),
    ("kill zz", False),
    ("kill 99", False),
    ("progs", True),
    ("run hello a b", True),
    ("run fault", True),
    ("run fault ptr", True),
    ("run sleeper", True),
    ("run", False),
    ("run -b", False),
    ("run nosuch", False),
    ("bogus", False),
]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--internet", action="store_true",
                    help="also run cases that need host internet access")
    ap.add_argument("-m", "--machine", default="pc",
                    help="machine preset passed to test_qemu.py")
    args = ap.parse_args()
    cases = [c for c in CASES if args.internet or c[1] is not INTERNET]
    cmds = [c if "--json" in c else c + " --json" for c, _ in cases]
    proc = subprocess.run(
        [sys.executable, os.path.join(ROOT, "scripts", "test_qemu.py"),
         "--machine", args.machine] + cmds,
        capture_output=True, text=True)
    if proc.returncode:
        sys.exit("test_qemu.py exit %d: %s" % (proc.returncode, proc.stderr.strip()))
    out = proc.stdout
    failed = 0
    for cmd, (_, want_ok) in zip(cmds, cases):
        if want_ok is INTERNET:
            want_ok = True
        elif want_ok is NEEDS_MSI:
            want_ok = args.machine != "pc"
        elif want_ok is NEEDS_XHCI:
            want_ok = args.machine in ("q35-full", "q35-fs")
        elif want_ok is NEEDS_NVME:
            want_ok = args.machine in ("q35-full", "q35-fs")
        elif want_ok is NEEDS_FS:
            want_ok = args.machine == "q35-fs"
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
