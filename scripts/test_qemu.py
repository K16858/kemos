#!/usr/bin/env python3
"""Headless QEMU test runner: boots the OS, runs shell commands over COM1.

usage: test_qemu.py [-f FILE] [-t SECONDS] [-m pc|q35|q35-full|q35-fs|q35-sata] [--raw]
                    [--disk-image IMAGE] [-q=QEMU_ARG ...] [command ...]

Machines:
  pc        default QEMU machine, ESP on IDE
  q35       q35 machine, ESP as ide-hd (q35 has no legacy IDE controller)
  q35-full  q35 + 64 MiB NVMe disk + qemu-xhci + e1000e
  q35-fs    q35-full with the NVMe disk replaced by a FAT32 GPT image
            (scripts/make_disk.py);
            --disk-image IMAGE uses that file in place (writes persist, so it
            can be checked with fsck.fat afterwards), otherwise a throwaway
            image is built
  q35-sata  q35 + a FAT32 GPT image (scripts/make_disk.py) as a SATA disk next
            to the ESP on the built-in AHCI controller; --disk-image works
            as for q35-fs

By default only the transcript from the kernel banner ("Hello, KEMOS!") on is
printed, with ANSI escape sequences removed. --raw prints the whole serial
stream (firmware and loader output included) unmodified.

Exit codes:
  0  all commands completed and returned to the prompt
  1  timeout waiting for a prompt
  2  kernel exception (EXCEPTION <n> dump); the command is named on stderr
  3  QEMU exited unexpectedly (e.g. triple fault)
  4  QEMU failed to start
"""
import argparse
import re
import socket
import sys
import time

from vm import MACHINES, StartError, Vm

PROMPT = re.compile(rb"\n/[^ \n]*> \Z")
EXCEPTION = re.compile(rb"(^|\n)EXCEPTION \d+")
ANSI = re.compile(r"\x1b\[[0-9;?=]*[A-Za-z]")
ANSI_BYTES = re.compile(ANSI.pattern.encode())
BANNER = re.compile(r"^Hello, KEMOS!$", re.M)
GRACE = 0.5

EXIT_TIMEOUT, EXIT_EXCEPTION, EXIT_QEMU, EXIT_START = 1, 2, 3, 4


class Failure(Exception):
    def __init__(self, code, reason):
        self.code = code
        self.reason = reason


def recv(sock, timeout):
    """Returns received bytes, or None on timeout; raises EOFError on close."""
    sock.settimeout(max(timeout, 0.001))
    try:
        data = sock.recv(4096)
    except socket.timeout:
        return None
    if not data:
        raise EOFError
    return data


def drain(sock, cur):
    """Collects the rest of an exception dump until GRACE seconds of silence."""
    while True:
        try:
            data = recv(sock, GRACE)
        except EOFError:
            return cur
        if data is None:
            return cur
        cur += data


def read_until_prompt(sock, transcript, deadline, what):
    cur = b""
    try:
        while not PROMPT.search(ANSI_BYTES.sub(b"", cur)):
            data = recv(sock, deadline - time.monotonic())
            if data is None:
                raise Failure(EXIT_TIMEOUT, "timeout waiting for prompt after " + what)
            cur += data
            if EXCEPTION.search(cur):
                cur = drain(sock, cur)
                raise Failure(EXIT_EXCEPTION, "kernel exception during " + what)
    except EOFError:
        raise Failure(EXIT_QEMU, "QEMU exited unexpectedly (triple fault?) during " + what)
    finally:
        transcript.extend(cur)


def render(raw, transcript):
    text = transcript.decode(errors="replace")
    if raw:
        return text
    text = ANSI.sub("", text).replace("\r\n", "\n").replace("\r", "")
    m = BANNER.search(text)
    return text[m.start():] if m else text


def run(args, commands, transcript):
    try:
        with Vm(args.machine, args.disk_image, args.qemu_arg) as vm:
            read_until_prompt(vm.sock, transcript,
                              time.monotonic() + args.timeout, "boot")
            for cmd in commands:
                vm.sock.sendall(cmd.encode() + b"\r")
                read_until_prompt(vm.sock, transcript,
                                  time.monotonic() + args.timeout,
                                  "'%s'" % cmd)
    except StartError as e:
        raise Failure(EXIT_START, str(e))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("-f", "--file", help="file with one command per line")
    ap.add_argument("-t", "--timeout", type=float, default=30,
                    help="seconds to wait for each prompt")
    ap.add_argument("-m", "--machine", choices=MACHINES,
                    default="pc", help="machine preset (default: pc)")
    ap.add_argument("--disk-image", help="disk image for the q35-fs and q35-sata machines")
    ap.add_argument("--raw", action="store_true",
                    help="print the whole serial stream unmodified")
    ap.add_argument("-q", "--qemu-arg", action="append", default=[],
                    help="extra QEMU argument (repeatable), e.g. -q=-smp -q=4")
    ap.add_argument("commands", nargs="*")
    args = ap.parse_args()

    commands = list(args.commands)
    if args.file:
        with open(args.file) as f:
            commands += [l.rstrip("\n") for l in f if l.strip()]

    transcript = bytearray()
    code = 0
    reason = None
    try:
        run(args, commands, transcript)
    except Failure as e:
        code = e.code
        reason = e.reason
    sys.stdout.write(render(args.raw, bytes(transcript)))
    print()
    if code:
        print("error: " + reason, file=sys.stderr)
    sys.exit(code)


if __name__ == "__main__":
    main()
