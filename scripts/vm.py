"""Boots KEMOS in headless QEMU with COM1 on a unix socket.

Shared by test_qemu.py (human transcripts) and kemos.py (machine protocol).
"""
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SDK_TAR = os.path.join(ROOT, "build", "sdk.tar")
TCC_TESTS = os.path.join(ROOT, "scripts", "tcc_tests")
MACHINES = ["pc", "q35", "q35-full", "q35-fs", "q35-sata"]


def sdk_args():
    """make_disk.py arguments for the toolchain and the compiler test sources."""
    args = ["--sdk", SDK_TAR]
    for name in sorted(os.listdir(TCC_TESTS)):
        args += ["--file", "tcctest/%s=%s" % (name, os.path.join(TCC_TESTS, name))]
    return args


def boot_args():
    """make_disk.py arguments that make an image bootable by OVMF."""
    return ["--file", "EFI/BOOT/BOOTX64.EFI=" + os.path.join(ROOT, "Loader.efi"),
            "--file", "kernel.elf=" + os.path.join(ROOT, "kernel.elf"),
            "--file", "sdk.tar=" + SDK_TAR]


class StartError(Exception):
    pass


def boots_from_disk(machine, boot_image):
    return machine == "q35-fs" or (machine == "q35-sata" and not boot_image)


def qemu_args(machine, tmp, esp_drive, disk_image=None, boot_image=None):
    if machine == "pc":
        return ["-M", "pc", "-drive", esp_drive + ",if=ide"]
    qargs = ["-M", "q35"]
    own_boot = boots_from_disk(machine, boot_image)
    if not own_boot:
        qargs += ["-drive", esp_drive + ",if=none,id=esp",
                  "-device", "ide-hd,drive=esp,bootindex=0"]
    if machine in ("q35-full", "q35-fs"):
        image = os.path.join(tmp, "nvme.img")
        if machine == "q35-fs" and disk_image:
            image = disk_image
        elif machine == "q35-fs":
            subprocess.run([sys.executable,
                            os.path.join(ROOT, "scripts", "make_disk.py"),
                            image] + sdk_args() + boot_args(), check=True,
                           stderr=subprocess.DEVNULL, stdout=subprocess.DEVNULL)
        else:
            with open(image, "wb") as f:
                f.truncate(64 * 1024 * 1024)
        qargs += ["-drive", "file=%s,if=none,id=nvm,format=raw" % image,
                  "-device", "nvme,serial=kemos0,drive=nvm"
                  + (",bootindex=0" if own_boot else ""),
                  "-device", "qemu-xhci",
                  "-device", "e1000e"]
    if machine == "q35-sata":
        image = disk_image or os.path.join(tmp, "sata.img")
        if not disk_image:
            subprocess.run([sys.executable,
                            os.path.join(ROOT, "scripts", "make_disk.py"),
                            image] + sdk_args() + boot_args(), check=True,
                           stderr=subprocess.DEVNULL, stdout=subprocess.DEVNULL)
        qargs += ["-drive", "file=%s,if=none,id=sata,format=raw" % image,
                  "-device", "ide-hd,drive=sata,bus=ide.1"
                  + (",bootindex=0" if own_boot else "")]
    return qargs


class Vm:
    """Context manager; `sock` is the connected COM1 socket."""

    def __init__(self, machine="pc", disk_image=None, qemu_arg=(),
                 boot_image=None):
        self.machine = machine
        self.disk_image = disk_image
        self.boot_image = boot_image
        self.qemu_arg = list(qemu_arg)
        self.tmp = None
        self.qemu = None
        self.sock = None

    def __enter__(self):
        self.tmp = tempfile.mkdtemp(prefix="kemos-test-")
        try:
            self._start()
        except BaseException:
            self.__exit__()
            raise
        return self

    def _start(self):
        tmp = self.tmp
        empty = os.path.join(tmp, "empty")
        os.makedirs(empty)
        esp = self.boot_image or os.path.join(tmp, "esp.img")
        if not self.boot_image and not boots_from_disk(self.machine, None):
            subprocess.run([sys.executable,
                            os.path.join(ROOT, "scripts", "make_disk.py"), esp,
                            "--size-mib", "48", "--bin-dir", empty,
                            "--file", "EFI/BOOT/BOOTX64.EFI="
                            + os.path.join(ROOT, "Loader.efi"),
                            "--file", "kernel.elf="
                            + os.path.join(ROOT, "kernel.elf"),
                            "--guid-seed", "1",
                            "--file", "sdk.tar=" + SDK_TAR],
                           check=True, stderr=subprocess.DEVNULL,
                           stdout=subprocess.DEVNULL)
        shutil.copy(os.path.join(ROOT, "scripts", "OVMF_VARS.fd"), tmp)
        sock_path = os.path.join(tmp, "serial.sock")
        esp_drive = "file=%s,format=raw" % esp
        self.qemu = subprocess.Popen([
            "qemu-system-x86_64", "-m", "1G",
            "-drive", "if=pflash,format=raw,readonly=on,file="
            + os.path.join(ROOT, "scripts", "OVMF_CODE.fd"),
            "-drive", "if=pflash,format=raw,file="
            + os.path.join(tmp, "OVMF_VARS.fd"),
        ] + qemu_args(self.machine, tmp, esp_drive, self.disk_image,
                      self.boot_image) + [
            "-display", "none", "-no-reboot",
            "-d", "cpu_reset", "-D", os.path.join(tmp, "qemu.log"),
            "-serial", "unix:%s,server,nowait" % sock_path,
        ] + self.qemu_arg)
        deadline = time.monotonic() + 10
        while not os.path.exists(sock_path):
            if time.monotonic() > deadline or self.qemu.poll() is not None:
                raise StartError("QEMU did not start")
            time.sleep(0.01)
        self.sock = socket.socket(socket.AF_UNIX)
        self.sock.connect(sock_path)

    def __exit__(self, *exc):
        if self.sock:
            self.sock.close()
        if self.qemu:
            self.qemu.kill()
            self.qemu.wait()
        shutil.rmtree(self.tmp, ignore_errors=True)
