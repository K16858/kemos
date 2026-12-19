#!/usr/bin/env python3
"""Headless QEMU test runner: boots the OS, runs shell commands over COM1.

usage: test_qemu.py [-f FILE] [-t SECONDS] [-m pc|q35|q35-full|q35-fs] [--raw]
                    [--disk-image IMAGE] [-q=QEMU_ARG ...] [command ...]

Machines:
  pc        default QEMU machine, ESP on IDE
  q35       q35 machine, ESP as ide-hd (q35 has no legacy IDE controller)
  q35-full  q35 + 64 MiB NVMe disk + qemu-xhci + e1000e
  q35-fs    q35 + NVMe backed by a FAT32 GPT disk (scripts/make_test_disk.py);
            --disk-image IMAGE uses that file in place (writes persist, so it
            can be checked with fsck.fat afterwards), otherwise a throwaway
            image is built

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
import os
import re
import shutil
import socket
import subprocess
import sys
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PROMPT = b"\n> "
EXCEPTION = re.compile(rb"(^|\n)EXCEPTION \d+")
ANSI = re.compile(r"\x1b\[[0-9;?=]*[A-Za-z]")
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
        while not cur.endswith(PROMPT):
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


def qemu_args(args, tmp, esp_drive):
    machine = args.machine
    if machine == "pc":
        return ["-M", "pc", "-drive", esp_drive + ",if=ide"]
    qargs = ["-M", "q35",
             "-drive", esp_drive + ",if=none,id=esp",
             "-device", "ide-hd,drive=esp,bootindex=0"]
    if machine == "q35-full":
        nvme = os.path.join(tmp, "nvme.img")
        with open(nvme, "wb") as f:
            f.truncate(64 * 1024 * 1024)
        qargs += ["-drive", "file=%s,if=none,id=nvm,format=raw" % nvme,
                  "-device", "nvme,serial=kemos0,drive=nvm",
                  "-device", "qemu-xhci",
                  "-device", "e1000e"]
    if machine == "q35-fs":
        image = args.disk_image
        if image is None:
            image = os.path.join(tmp, "fs.img")
            subprocess.run([sys.executable,
                            os.path.join(ROOT, "scripts", "make_test_disk.py"),
                            image], check=True, stderr=subprocess.DEVNULL,
                           stdout=subprocess.DEVNULL)
        qargs += ["-drive", "file=%s,if=none,id=nvm,format=raw" % image,
                  "-device", "nvme,serial=kemos0,drive=nvm"]
    return qargs


def run(args, commands, transcript, tmp):
    boot = os.path.join(tmp, "esp", "EFI", "BOOT")
    os.makedirs(boot)
    shutil.copy(os.path.join(ROOT, "Loader.efi"), os.path.join(boot, "BOOTX64.EFI"))
    shutil.copy(os.path.join(ROOT, "kernel.elf"), os.path.join(tmp, "esp", "kernel.elf"))
    shutil.copy(os.path.join(ROOT, "scripts", "OVMF_VARS.fd"), tmp)
    sock_path = os.path.join(tmp, "serial.sock")
    esp_drive = "file=fat:rw:" + os.path.join(tmp, "esp") + ",format=raw"
    qemu = subprocess.Popen([
        "qemu-system-x86_64", "-m", "1G",
        "-drive", "if=pflash,format=raw,readonly=on,file="
        + os.path.join(ROOT, "scripts", "OVMF_CODE.fd"),
        "-drive", "if=pflash,format=raw,file=" + os.path.join(tmp, "OVMF_VARS.fd"),
    ] + qemu_args(args, tmp, esp_drive) + [
        "-display", "none", "-no-reboot",
        "-d", "cpu_reset", "-D", os.path.join(tmp, "qemu.log"),
        "-serial", "unix:%s,server,nowait" % sock_path,
    ] + args.qemu_arg)
    try:
        deadline = time.monotonic() + 10
        while not os.path.exists(sock_path):
            if time.monotonic() > deadline or qemu.poll() is not None:
                raise Failure(EXIT_START, "QEMU did not start")
            time.sleep(0.01)
        sock = socket.socket(socket.AF_UNIX)
        sock.connect(sock_path)
        read_until_prompt(sock, transcript, time.monotonic() + args.timeout, "boot")
        for cmd in commands:
            sock.sendall(cmd.encode() + b"\r")
            read_until_prompt(sock, transcript, time.monotonic() + args.timeout,
                              "'%s'" % cmd)
    finally:
        qemu.kill()
        qemu.wait()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("-f", "--file", help="file with one command per line")
    ap.add_argument("-t", "--timeout", type=float, default=30,
                    help="seconds to wait for each prompt")
    ap.add_argument("-m", "--machine", choices=["pc", "q35", "q35-full", "q35-fs"],
                    default="pc", help="machine preset (default: pc)")
    ap.add_argument("--disk-image", help="disk image for the q35-fs machine")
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

    tmp = tempfile.mkdtemp(prefix="kemos-test-")
    transcript = bytearray()
    code = 0
    reason = None
    try:
        run(args, commands, transcript, tmp)
    except Failure as e:
        code = e.code
        reason = e.reason
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    sys.stdout.write(render(args.raw, bytes(transcript)))
    print()
    if code:
        print("error: " + reason, file=sys.stderr)
    sys.exit(code)


if __name__ == "__main__":
    main()
