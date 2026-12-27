#!/usr/bin/env python3
"""Drives KEMOS over the serial machine protocol (docs/machine-protocol.md).

Library:
    with Kemos("q35-full") as k:
        doc = k.call("ls / --json")       # -> {"id": 1, "ok": true, ...}
        k.events                          # async {"event": ...} records

CLI: kemos.py [-m MACHINE] [-t SECONDS] [-f FILE] [-q=ARG ...] [command ...]
Boots QEMU, enters machine mode and prints every received record (responses
and events, in arrival order) as one JSON line each.

Exit codes: 0 ok, 1 timeout, 2 kernel exception, 3 QEMU died, 4 QEMU failed
to start (same as test_qemu.py). 5: a command returned ok=false.
"""
import argparse
import json
import re
import socket
import sys
import time

from vm import MACHINES, StartError, Vm

FRAME = b"\x1e"
PROMPT = re.compile(rb"\n/[^ \n]*> \Z")
EXCEPTION = re.compile(rb"(^|\n)EXCEPTION \d+")
GRACE = 0.5


def _no_duplicates(pairs):
    keys = [k for k, _ in pairs]
    if len(set(keys)) != len(keys):
        raise ProtocolError("duplicate keys in %r" % (keys,))
    return dict(pairs)


class KemosError(Exception):
    code = 1


class ProtocolError(KemosError):
    code = 1


class Timeout(KemosError):
    code = 1


class Crash(KemosError):
    code = 2


class VmDied(KemosError):
    code = 3


class Kemos:
    def __init__(self, machine="pc", disk_image=None, qemu_arg=(), timeout=30,
                 boot_image=None):
        self.timeout = timeout
        self.events = []
        self.responses = []
        self.stray = bytearray()
        self._vm = Vm(machine, disk_image, qemu_arg, boot_image)
        self._buf = bytearray()
        self._next_id = 1

    def __enter__(self):
        self._vm.__enter__()
        try:
            self._enter_machine_mode()
        except BaseException:
            self._vm.__exit__()
            raise
        return self

    def __exit__(self, *exc):
        self._vm.__exit__()

    def _recv(self, deadline, what):
        sock = self._vm.sock
        sock.settimeout(max(deadline - time.monotonic(), 0.001))
        try:
            data = sock.recv(4096)
        except socket.timeout:
            raise Timeout("timeout waiting for " + what)
        if not data:
            raise VmDied("QEMU exited unexpectedly during " + what)
        return data

    def _check_crash(self, text):
        if not EXCEPTION.search(text):
            return
        sock = self._vm.sock
        while True:
            sock.settimeout(GRACE)
            try:
                data = sock.recv(4096)
            except socket.timeout:
                break
            if not data:
                break
            text += data
        raise Crash("kernel exception: " + text.decode(errors="replace").strip())

    def _enter_machine_mode(self):
        deadline = time.monotonic() + self.timeout
        seen = bytearray()
        while not PROMPT.search(seen):
            seen += self._recv(deadline, "boot prompt")
            self._check_crash(bytes(seen))
        self._vm.sock.sendall(b"mode machine\r")
        self._read_frame_until(deadline, "mode event",
                               lambda r: r.get("event") == "mode")
        self.stray.clear()

    def reenter_machine_mode(self):
        """Back to machine mode after `mode human` and raw console I/O."""
        self._vm.sock.sendall(b"mode machine\r")
        self._read_frame_until(time.monotonic() + self.timeout, "mode event",
                               lambda r: r.get("event") == "mode")
        self.stray.clear()

    def _read_frame(self, deadline, what):
        while True:
            start = self._buf.find(FRAME)
            if start < 0:
                self.stray += self._buf
                self._check_crash(bytes(self.stray))
                self._buf.clear()
            else:
                end = self._buf.find(b"\n", start)
                if end >= 0:
                    self.stray += self._buf[:start]
                    self._check_crash(bytes(self.stray))
                    record = json.loads(self._buf[start + 1:end],
                                        object_pairs_hook=_no_duplicates)
                    del self._buf[:end + 1]
                    return record
            self._buf += self._recv(deadline, what)

    def _file(self, record):
        (self.events if "event" in record else self.responses).append(record)

    def _read_frame_until(self, deadline, what, match):
        while True:
            record = self._read_frame(deadline, what)
            self._file(record)
            if match(record):
                return record

    def call(self, command, timeout=None):
        """Sends '<id> <command>' and returns its response document."""
        request_id = self._next_id
        self._next_id += 1
        return self.call_raw("%d %s" % (request_id, command), request_id,
                             timeout)

    def call_raw(self, line, request_id=None, timeout=None):
        """Sends a line as is; returns the response with the given id."""
        self._vm.sock.sendall(line.encode() + b"\n")
        deadline = time.monotonic() + (timeout or self.timeout)
        record = self._read_frame_until(
            deadline, "response to %r" % line[:40],
            lambda r: "event" not in r and r.get("id") == request_id)
        self.responses.remove(record)
        return record

    def send(self, data):
        self._vm.sock.sendall(data)

    def read_until(self, marker, timeout=None):
        """Raw bytes up to marker (for checking human mode after 'mode human')."""
        deadline = time.monotonic() + (timeout or self.timeout)
        data = bytes(self._buf)
        self._buf.clear()
        while marker not in data:
            data += self._recv(deadline, repr(marker))
        end = data.index(marker) + len(marker)
        self._buf += data[end:]
        return data[:end]

    def read_quiet(self, quiet=0.4):
        """Raw bytes received until the console has been silent for `quiet` seconds."""
        data = bytes(self._buf)
        self._buf.clear()
        while True:
            try:
                data += self._recv(time.monotonic() + quiet, "console output")
            except Timeout:
                return data

    def wait_event(self, match, timeout=None):
        """Returns the first not yet consumed event for which match is true."""
        deadline = time.monotonic() + (timeout or self.timeout)
        while True:
            for event in self.events:
                if match(event):
                    self.events.remove(event)
                    return event
            self._file(self._read_frame(deadline, "event"))

    def take_events(self):
        events, self.events = self.events, []
        return events


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("-f", "--file", help="file with one command per line")
    ap.add_argument("-t", "--timeout", type=float, default=30)
    ap.add_argument("-m", "--machine", choices=MACHINES, default="pc")
    ap.add_argument("--disk-image", help="disk image for the q35-fs machine")
    ap.add_argument("-q", "--qemu-arg", action="append", default=[])
    ap.add_argument("commands", nargs="*")
    args = ap.parse_args()

    commands = list(args.commands)
    if args.file:
        with open(args.file) as f:
            commands += [l.rstrip("\n") for l in f if l.strip()]

    code = 0
    try:
        with Kemos(args.machine, args.disk_image, args.qemu_arg,
                   args.timeout) as k:
            for command in commands:
                doc = k.call(command)
                for event in k.take_events():
                    print(json.dumps(event))
                print(json.dumps(doc))
                if not doc.get("ok"):
                    code = 5
    except StartError as e:
        print("error: %s" % e, file=sys.stderr)
        sys.exit(4)
    except KemosError as e:
        print("error: %s" % e, file=sys.stderr)
        sys.exit(e.code)
    sys.exit(code)


if __name__ == "__main__":
    main()
