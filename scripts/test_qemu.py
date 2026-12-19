#!/usr/bin/env python3
"""Headless QEMU test runner: boots the OS, runs shell commands over COM1.

usage: test_qemu.py [-f FILE] [-t SECONDS] [command ...]
"""
import argparse
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PROMPT = b"> "


def read_until_prompt(sock, deadline):
    buf = b""
    while not buf.endswith(PROMPT):
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            raise TimeoutError(buf.decode(errors="replace"))
        sock.settimeout(remaining)
        try:
            data = sock.recv(4096)
        except socket.timeout:
            raise TimeoutError(buf.decode(errors="replace"))
        if not data:
            raise EOFError(buf.decode(errors="replace"))
        buf += data
    return buf.decode(errors="replace").replace("\r\n", "\n")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("-f", "--file", help="file with one command per line")
    ap.add_argument("-t", "--timeout", type=float, default=30,
                    help="seconds to wait for each prompt")
    ap.add_argument("-q", "--qemu-arg", action="append", default=[],
                    help="extra QEMU argument (repeatable), e.g. -q=-M -q=q35")
    ap.add_argument("commands", nargs="*")
    args = ap.parse_args()

    commands = list(args.commands)
    if args.file:
        with open(args.file) as f:
            commands += [l.rstrip("\n") for l in f if l.strip()]

    loader = os.path.join(ROOT, "Loader.efi")
    kernel = os.path.join(ROOT, "kernel.elf")
    tmp = tempfile.mkdtemp(prefix="kemos-test-")
    qemu = None
    try:
        boot = os.path.join(tmp, "esp", "EFI", "BOOT")
        os.makedirs(boot)
        shutil.copy(loader, os.path.join(boot, "BOOTX64.EFI"))
        shutil.copy(kernel, os.path.join(tmp, "esp", "kernel.elf"))
        shutil.copy(os.path.join(ROOT, "scripts", "OVMF_VARS.fd"), tmp)
        sock_path = os.path.join(tmp, "serial.sock")
        esp_drive = "file=fat:rw:" + os.path.join(tmp, "esp") + ",format=raw"
        if "q35" in args.qemu_arg:
            disk = ["-drive", esp_drive + ",if=none,id=esp",
                    "-device", "ide-hd,drive=esp,bootindex=0"]
        else:
            disk = ["-drive", esp_drive + ",if=ide"]
        qemu = subprocess.Popen([
            "qemu-system-x86_64", "-m", "1G",
            "-drive", "if=pflash,format=raw,readonly=on,file="
            + os.path.join(ROOT, "scripts", "OVMF_CODE.fd"),
            "-drive", "if=pflash,format=raw,file="
            + os.path.join(tmp, "OVMF_VARS.fd"),
        ] + disk + [
            "-display", "none", "-no-reboot",
            "-d", "cpu_reset", "-D", os.path.join(tmp, "qemu.log"),
            "-serial", "unix:%s,server,nowait" % sock_path,
        ] + args.qemu_arg)
        deadline = time.monotonic() + 10
        while not os.path.exists(sock_path):
            if time.monotonic() > deadline or qemu.poll() is not None:
                sys.exit("error: QEMU did not start")
            time.sleep(0.05)
        sock = socket.socket(socket.AF_UNIX)
        sock.connect(sock_path)

        try:
            out = read_until_prompt(sock, time.monotonic() + args.timeout)
            sys.stdout.write(out)
            for cmd in commands:
                sock.sendall(cmd.encode() + b"\r")
                out = read_until_prompt(sock, time.monotonic() + args.timeout)
                sys.stdout.write(out)
        except (TimeoutError, EOFError) as e:
            sys.stdout.write(str(e))
            reason = "QEMU exited (triple fault?)" if isinstance(e, EOFError) \
                else "timeout waiting for prompt"
            sys.exit("\nerror: " + reason)
        print()
    finally:
        if qemu:
            qemu.kill()
            qemu.wait()
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    main()
