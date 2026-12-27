#!/usr/bin/env python3
"""Runs every shell command through the machine protocol under QEMU and
validates the responses (see docs/machine-protocol.md).

usage: test_json.py [--machine pc|q35|q35-full|q35-fs|q35-sata] [--internet]
"""
import argparse
import os
import re
import socket
import struct
import subprocess
import sys
import tempfile
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import time
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

from kemos import Crash, Kemos, KemosError, VmDied
import mock_ai
import mock_web
from vm import MACHINES, SDK_TAR, StartError, boot_args, sdk_args

DUMMY_KEY = "dummy-not-a-real-key"
EDITIONS = ("server", "desktop")
ERROR_CODES = {"failed", "usage", "not_found", "io", "busy", "no_device",
               "timeout", "no_memory", "refused"}
# commands the meta-check must not run, or runs with fixed arguments
META_SKIP = {"fault", "mode", "clear", "gui", "reboot", "shutdown"}
META_ARGS = {"echo": "hello", "lspci": "", "memmap": ""}

# (command, expected "ok"); NEEDS_MSI = ok only on machines whose NIC has MSI
NEEDS_MSI = object()
NEEDS_XHCI = object()
NEEDS_NVME = object()
# needs host internet (SLIRP forwards DNS); only run with --internet
INTERNET = object()
NEEDS_FS = object()  # ok only when the make_disk image is mounted (q35-fs)
NEEDS_ANY_FS = object()  # ok when any FAT volume is mounted (q35: the ESP via AHCI)
RUN_FS = object()  # always ok; the expected fields are checked only on q35-fs
GUI_CASES = [
    ("gui x", False),
    ("gui off", False),
    ("gui", True),
    ("gui", False),
    ("gui off", True),
]
CASES = [
    ("help", True),
    ("help ping", True, {"name": "ping"}),
    ("help nosuch", False),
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
    ("kbd", True, {"layout": "us"}),
    ("kbd x", False),
    ("kbd jp", True, {"layout": "jp"}),
    ("kbd us", True, {"layout": "us"}),
    ("kbdmap", False),
    ("kbdmap ps2 us 10", True, {"char": ord("q")}),
    ("kbdmap ps2 us 10 shift", True, {"char": ord("Q")}),
    ("kbdmap ps2 us 03 shift", True, {"char": ord("@")}),
    ("kbdmap ps2 us 2b", True, {"char": ord("\\")}),
    ("kbdmap ps2 us 29 shift", True, {"char": ord("~")}),
    ("kbdmap ps2 jp 03 shift", True, {"char": ord('"')}),
    ("kbdmap ps2 jp 07 shift", True, {"char": ord("&")}),
    ("kbdmap ps2 jp 08 shift", True, {"char": ord("'")}),
    ("kbdmap ps2 jp 09 shift", True, {"char": ord("(")}),
    ("kbdmap ps2 jp 0a shift", True, {"char": ord(")")}),
    ("kbdmap ps2 jp 0b shift", True, {"char": 0}),
    ("kbdmap ps2 jp 0c shift", True, {"char": ord("=")}),
    ("kbdmap ps2 jp 0d", True, {"char": ord("^")}),
    ("kbdmap ps2 jp 0d shift", True, {"char": ord("~")}),
    ("kbdmap ps2 jp 1a", True, {"char": ord("@")}),
    ("kbdmap ps2 jp 1b", True, {"char": ord("[")}),
    ("kbdmap ps2 jp 2b", True, {"char": ord("]")}),
    ("kbdmap ps2 jp 27 shift", True, {"char": ord("+")}),
    ("kbdmap ps2 jp 28", True, {"char": ord(":")}),
    ("kbdmap ps2 jp 28 shift", True, {"char": ord("*")}),
    ("kbdmap ps2 jp 7d", True, {"char": ord("\\")}),
    ("kbdmap ps2 jp 7d shift", True, {"char": ord("|")}),
    ("kbdmap ps2 jp 73 shift", True, {"char": ord("_")}),
    ("kbdmap ps2 jp 29", True, {"char": 0}),
    ("kbdmap ps2 jp 70", True, {"char": 0}),
    ("kbdmap ps2 jp 79", True, {"char": 0}),
    ("kbdmap ps2 jp 7b", True, {"char": 0}),
    ("kbdmap usb us 34", True, {"char": ord("'")}),
    ("kbdmap usb us 34 shift", True, {"char": ord('"')}),
    ("kbdmap usb jp 34", True, {"char": ord(":")}),
    ("kbdmap usb jp 1f shift", True, {"char": ord('"')}),
    ("kbdmap usb jp 2f", True, {"char": ord("@")}),
    ("kbdmap usb jp 32", True, {"char": ord("]")}),
    ("kbdmap usb jp 89 shift", True, {"char": ord("|")}),
    ("kbdmap usb jp 87", True, {"char": ord("\\")}),
    ("kbdmap usb jp 88", True, {"char": 0}),
    ("kbdmap usb jp 8a", True, {"char": 0}),
    ("kbdmap usb jp 8b", True, {"char": 0}),
    ("kbdmap usb jp 35", True, {"char": 0}),
    ("kbdmap usb us 35", True, {"char": ord("`")}),
    ("kbdmap usb xx 04", False),
    ("kbdmap usb us zz", False),
    ("kbdmap xx us 04", False),
    ("kbdmap usb us 04 caps", False),
    ("ntp x", False),
    ("ntp", INTERNET),
    ("jsontest", True, {"failed": 0}),
    ("jsontest x", False),
    ("config", NEEDS_FS),
    ("config x", False),
    ("random", True),
    ("random 64", True),
    ("random 0", False),
    ("random 65", False),
    ("random x", False),
    ("lspci", True),
    ("lspci -v", True),
    ("lspci -x", False),
    ("dhcp", True),
    ("dhcp x", False),
    ("ifconfig", True),
    ("ifconfig x", False),
    ("nicdiag", False),
    ("nicdiag x", False),
    ("nettest", True),
    ("nettest x", False),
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
    ("i2cscan", True),
    ("i2cscan x", False),
    ("i2cscan 0", False),
    ("i2chid", False),
    ("i2chid 0", False),
    ("i2chid x 2c", False),
    ("i2chid 0 2c", False),
    ("i2chid 0 2c 20 1", False),
    ("hidparse", True),
    ("hidparse x", False),
    ("mouse", True),
    ("mouse x", False),
    ("fbbench", True),
    ("fbbench x", False),
    ("screen", True),
    ("screen x", False),
    ("rawkeys", False),
    ("rawkeys 41", False),
    ("keys", False),
    ("keys zz", False),
    ("keys 1b5b363b327e", True),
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
    ("ls", NEEDS_ANY_FS),
    ("ls /nosuch", False),
    ("ls /a /b", False),
    ("stat /", NEEDS_ANY_FS),
    ("stat", False),
    ("mkdir /jt", NEEDS_ANY_FS),
    ("mkdir /jt/.", False),
    ("write /jt/f.txt hello json", NEEDS_ANY_FS),
    ("write /jt", False),
    ("cat /jt/f.txt", NEEDS_ANY_FS),
    ("cat /jt", False),
    ("cat", False),
    ("stat /jt/f.txt", NEEDS_ANY_FS),
    ("cp /jt/f.txt /jt/Copy_With_A_Long_Name.txt", NEEDS_ANY_FS),
    ("ls /jt", NEEDS_ANY_FS),
    ("rm /jt", False),
    ("rm /jt/f.txt", NEEDS_ANY_FS),
    ("rm /jt/Copy_With_A_Long_Name.txt", NEEDS_ANY_FS),
    ("rm /jt/", NEEDS_ANY_FS),
    ("rm /jt/.", False),
    ("ps", True),
    ("spawn counter", True),
    ("spawn x", False),
    ("kill 1", False),
    ("kill 0", False),
    ("kill zz", False),
    ("kill 99", False),
    ("progs", True),
    ("run hello a b", True, {"exit_code": 0}),
    ("run fault", True),
    ("run fault ptr", True),
    ("run sleeper", True),
    ("run", False),
    ("run -b", False),
    ("run nosuch", False),
    ("run fpu", True, {"exit_code": 0, "output": "fpu ok"}),
    ("run errtest", True, {"exit_code": 0, "output": "errno ok"}),
    ("run libctest", RUN_FS, {"exit_code": 0, "output": "libc ok"}),
    ("run /bin/hello x", NEEDS_FS, {"output": "argv[0] = /bin/hello"}),
    ("run /bin/nosuch", False),
    ("run /", False),
    ("run ls /bin", RUN_FS, {"exit_code": 0, "output": "writefile "}),
    ("run mkdir /jt_d", RUN_FS, {"exit_code": 0}),
    ("run mkdir /jt_d/", RUN_FS,
     {"exit_code": 1, "output": "already exists"}),
    ("run writefile /jt_d/f.txt sys_hello", RUN_FS, {"exit_code": 0}),
    ("run cat /jt_d/f.txt", RUN_FS, {"exit_code": 0, "output": "sys_hello"}),
    ("run tail /jt_d/f.txt 4", RUN_FS, {"exit_code": 0, "output": "hello"}),
    ("run ls /jt_d", RUN_FS, {"output": "f.txt 9"}),
    ("run ls /jt_d/f.txt", RUN_FS, {"output": "/jt_d/f.txt 9"}),
    ("run launch /bin/cat /jt_d/f.txt", RUN_FS,
     {"exit_code": 0, "output": "sys_hello"}),
    ("run cat /jt_d/none", RUN_FS,
     {"exit_code": 1, "output": "no such file or directory"}),
    ("run rm /jt_d", RUN_FS,
     {"exit_code": 1, "output": "directory not empty"}),
    ("run rm /jt_d/f.txt", RUN_FS, {"exit_code": 0}),
    ("run rm /jt_d/", RUN_FS, {"exit_code": 0}),
    ("run shellrun", True, {"output": "empty command"}),
    ("run shellrun uptime", True, {"exit_code": 0, "output": "\"ok\":true"}),
    ("run shellrun nosuch", True, {"output": "\"code\":\"not_found\""}),
    ("run shellrun svc commit nosuch", True, {"output": "\"code\":\"not_found\""}),
    ("run shellrun svc commit nosuch approve", True, {"output": "\"code\":\"refused\""}),
    ("run shellrun svc commit nosuch x approve", True, {"output": "\"code\":\"refused\""}),
    ("run shellrun svc add a /b", True, {"output": "\"code\":\"refused\""}),
    ("run shellrun install sda sda", True, {"output": "\"code\":\"refused\""}),
    ("run shellrun run agent", True, {"output": "\"code\":\"refused\""}),
    ("run shellrun run -b /bin/agent", RUN_FS, {"output": "\"code\":\"refused\""}),
    ("run launch /bin/agent -x", RUN_FS, {"output": "permission denied"}),
    ("run shellrun cat /etc/kemos.conf", RUN_FS, {"output": "\"code\":\"refused\""}),
    ("run shellrun cat /ETC/../etc/Kemos.Conf", RUN_FS, {"output": "\"code\":\"refused\""}),
    ("run shellrun cp /etc/kemos.conf /leak.txt", RUN_FS, {"output": "\"code\":\"refused\""}),
    ("run shellrun write /etc/KEMOS.CONF a", RUN_FS, {"output": "\"code\":\"refused\""}),
    ("run shellrun dread sda", True, {"output": "\"code\":\"refused\""}),
    ("run shellrun write /bin/hello x", RUN_FS, {"output": "\"code\":\"refused\""}),
    ("run shellrun write /BIN/../bin/new x", RUN_FS, {"output": "\"code\":\"refused\""}),
    ("run shellrun rm /kernel.elf", RUN_FS, {"output": "\"code\":\"refused\""}),
    ("run shellrun mkdir /lib/x", RUN_FS, {"output": "\"code\":\"refused\""}),
    ("run writefile /efi/boot/x.efi x", RUN_FS, {"exit_code": 1}),
    ("run launch /bin/cat /etc/kemos.conf", RUN_FS, {"output": "permission denied"}),
    ("run cfgtest /bin/hello /etc/kemos.conf /ETC/KEMOS.CONF /etc/../etc/kemos.conf //etc/./kemos.conf",
     RUN_FS, {"exit_code": 0, "output": "open /bin/hello: opened\nopen /etc/kemos.conf: failed\n"
              "open /ETC/KEMOS.CONF: failed\nopen /etc/../etc/kemos.conf: failed\n"
              "open //etc/./kemos.conf: failed\nconfig_get: -13\n"}),
    ("run shellrun run hello", True, {"output": "\"ok\":true"}),
    ("run agent -x", True, {"exit_code": 2, "output": "usage: agent"}),
    ("run agent -c /none.conf -p hi", True,
     {"exit_code": 1, "output": "agent: cannot read /none.conf"}),
    ("drvrun", False),
    ("drvrun zz hello", False),
    ("drvrun 00:00.0", False),
    ("drvrun ff:1f.7 hello", False),
    ("drvrun 00:00.0 nosuch", False),
    ("drvrun 00:00.0 hello", True),
    ("install", False),
    ("install sda", False),
    ("install nope nope", False),
    ("upgrade", False),
    ("upgrade nope", False),
    ("setup now", False),
    ("run shellrun upgrade sda", True, {"output": "\"code\":\"refused\""}),
    ("run shellrun sh /x", True, {"output": "\"code\":\"refused\""}),
    ("run shellrun setup", True, {"output": "\"code\":\"refused\""}),
    ("bogus", False),
]


def fsck_ok(image):
    part = image + ".part"
    with open(image, "rb") as src, open(part, "wb") as dst:
        src.seek(2048 * 512)
        dst.write(src.read())
    result = subprocess.run(["fsck.fat", "-n", part], capture_output=True, text=True)
    print("%s fsck.fat -n: %s" % ("PASS" if result.returncode == 0 else "FAIL",
                                  result.stdout.strip().split("\n")[-1]))
    return result.returncode == 0


def fat_dir_names(part, cluster):
    """Names (long names decoded from UTF-16) in a FAT32 directory, mapped to
    the first cluster of each entry."""
    bps, spc, reserved, nfats = struct.unpack_from("<HBHB", part, 11)
    fat_size, = struct.unpack_from("<I", part, 36)
    fat = part[reserved * bps:(reserved + fat_size) * bps]
    data = (reserved + nfats * fat_size) * bps
    found = {}
    lfn = {}
    while cluster < 0x0ffffff8:
        offset = data + (cluster - 2) * spc * bps
        for pos in range(offset, offset + spc * bps, 32):
            e = part[pos:pos + 32]
            if e[0] == 0 or e[0] == 0xe5:
                lfn = {}
                continue
            if e[11] == 0x0f:
                units = e[1:11] + e[14:26] + e[28:32]
                lfn[e[0] & 0x3f] = units
                continue
            if lfn:
                raw = b"".join(lfn[i] for i in sorted(lfn))
                name = raw.decode("utf-16-le").split("\0")[0]
                first = struct.unpack_from("<H", e, 26)[0] | \
                    struct.unpack_from("<H", e, 20)[0] << 16
                found[name] = first
            lfn = {}
        cluster, = struct.unpack_from("<I", fat, cluster * 4)
        cluster &= 0x0fffffff
    return found


def host_name_check(image):
    with open(image, "rb") as f:
        f.seek(2048 * 512)
        part = f.read()
    root_cluster, = struct.unpack_from("<I", part, 44)
    root = fat_dir_names(part, root_cluster)
    for name in ("日本語.txt", "\U0001F600絵.txt", "ディレクトリ", "ホスト.txt"):
        assert name in root, (name, sorted(root))
    sub = fat_dir_names(part, root["ディレクトリ"])
    assert "中.txt" in sub, sub
    return "host decodes the long names the kernel wrote"


def expected_ok(want, machine):
    if want is INTERNET:
        return True
    if want is NEEDS_MSI:
        return machine != "pc"
    if want in (NEEDS_XHCI, NEEDS_NVME):
        return machine in ("q35-full", "q35-fs")
    if want is NEEDS_FS:
        return machine == "q35-fs"
    if want is NEEDS_ANY_FS:
        return machine != "pc"
    if want is RUN_FS:
        return True
    return want


def check_doc(doc, want_ok=None, expect=None):
    assert DUMMY_KEY not in str(doc), "API key leaked into a response"
    if not isinstance(doc.get("ok"), bool):
        raise ValueError("missing ok")
    if want_ok is not None and doc["ok"] is not want_ok:
        raise ValueError("ok != %s" % want_ok)
    if not doc["ok"]:
        if not isinstance(doc.get("error"), str):
            raise ValueError("missing error")
        if doc.get("code") not in ERROR_CODES:
            raise ValueError("bad code %r" % doc.get("code"))
    else:
        for key, want in (expect or {}).items():
            got = doc.get(key)
            if (want not in got) if key == "output" else (got != want):
                raise ValueError("%s: want %r, got %r" % (key, want, got))


class Report:
    def __init__(self):
        self.failed = 0

    def run(self, label, fn):
        try:
            detail = fn()
            print("PASS %-28s %s" % (label, (detail or "")[:100]))
        except (ValueError, AssertionError) as e:
            self.failed += 1
            print("FAIL %-28s %s" % (label, e))


def case_runner(k, cmd, want_ok, expect=None):
    def fn():
        doc = k.call(cmd)
        check_doc(doc, want_ok, expect)
        return str(doc)
    return fn


def meta_check(k, report):
    hello = k.call("hello")
    check_doc(hello, True)
    names = [c["name"] for c in hello["commands"]]
    assert hello["edition"] in EDITIONS, hello["edition"]
    assert ("gui" in names) == (hello["edition"] == "desktop"), names
    for c in hello["commands"]:
        assert c["description"] and c["usage"], c
    help_names = [c["name"] for c in k.call("help")["commands"]]
    assert names == help_names, "hello and help differ"
    for name in names:
        if name in META_SKIP:
            continue
        cmd = (name + " " + META_ARGS[name]).strip() if name in META_ARGS \
            else name
        report.run("meta " + cmd, case_runner(k, cmd, None))


def task_ids(k):
    return {t["id"] for t in k.call("ps")["tasks"]}


def kill_and_wait(k, pid):
    check_doc(k.call("kill %d" % pid), True)
    deadline = time.time() + 3
    while pid in task_ids(k):
        assert time.time() < deadline, "task %d did not exit after kill" % pid
        time.sleep(0.05)


def screen_rows(k):
    doc = k.call("screen")
    check_doc(doc, True)
    return doc


def wait_screen(k, want, what):
    deadline = time.time() + 30
    while True:
        doc = screen_rows(k)
        if want(doc):
            return doc
        assert time.time() < deadline, "screen never showed %s: %s" % (
            what, doc["rows"])
        time.sleep(0.1)


def screen_size(k):
    doc = screen_rows(k)
    return doc["columns"], len(doc["rows"])


def send_keys(k, data):
    check_doc(k.call("rawkeys " + data.encode("latin1").hex()), True)


def send_utf8(k, data):
    check_doc(k.call("rawkeys " + data.encode("utf-8").hex()), True)


def raw_released(k):
    doc = k.call("rawkeys 41")
    check_doc(doc, False)
    assert doc["code"] == "busy", doc
    assert screen_rows(k)["cursor_enabled"], "terminal state not restored"


def term_checks(k, report):
    def raw_roundtrip():
        size = "    size %dx%d" % screen_size(k)
        pid = k.call("run -b termtest")["pid"]
        doc = wait_screen(k, lambda d: d["rows"][2] == size, "termtest output")
        assert doc["rows"][4] == "rev!", doc["rows"][:6]
        assert not doc["cursor_enabled"], "cursor not hidden"
        assert (doc["cursor_row"], doc["cursor_column"]) == (4, 4), doc
        send_keys(k, "\x1b[A")
        wait_screen(k, lambda d: any(r == "got 3: 1b 5b 41" for r in d["rows"]),
                    "raw escape sequence")
        deadline = time.time() + 3
        while pid in task_ids(k):
            assert time.time() < deadline, "termtest did not exit"
            time.sleep(0.05)
        raw_released(k)
        return "VT100 output and raw input work; raw mode released on exit"
    report.run("terminal raw mode", raw_roundtrip)

    def raw_killed():
        pid = k.call("run -b termtest")["pid"]
        wait_screen(k, lambda d: not d["cursor_enabled"], "hidden cursor")
        kill_and_wait(k, pid)
        raw_released(k)
        return "raw mode and cursor restored when killed"
    report.run("terminal raw killed", raw_killed)


JP_EDIT_FIRST = "日本語テキスト"
JP_MORE_CHARS = 100
EDIT_BIG_LINES = 40000
EDIT_BIG_SIZE = sum(len("line %d\n" % i) for i in range(1, EDIT_BIG_LINES + 1))
CTRL_L = "\x0c"


def edit_checks(k, report):
    # The screen command's own output lands on the console, so ask edit to
    # redraw (Ctrl+L) before every look at the screen.
    def settle(want, what):
        deadline = time.time() + 60
        while True:
            send_keys(k, CTRL_L)
            time.sleep(0.3)
            doc = screen_rows(k)
            if want(doc):
                return doc
            assert time.time() < deadline, "screen never showed %s: %s" % (
                what, doc["rows"])

    def start(path):
        pid = k.call("run -b edit " + path)["pid"]
        deadline = time.time() + 60
        while k.call("rawkeys " + CTRL_L.encode().hex())["ok"] is False:
            assert time.time() < deadline, "edit never entered raw mode"
            time.sleep(0.2)
        settle(lambda d: d["rows"][-2].startswith(" " + path), "status line")
        return pid

    def wait_exit(pid):
        deadline = time.time() + 10
        while pid in task_ids(k):
            assert time.time() < deadline, "edit did not exit"
            time.sleep(0.05)
        raw_released(k)

    def cat(path):
        doc = k.call("cat " + path)
        check_doc(doc, True)
        return doc["content"]

    def status(text):
        return lambda d: text in d["rows"][-2]

    def basic():
        pid = start("/jt_edit.txt")
        for keys, want in (
                ("hello\rworld\x1b[D\x1b[Dxx\x13", "Ln 2/2 Col 6"),
                ("\x1b[A\x1b[H\x06wor\r", "Ln 2/2 Col 1"),
                ("\x1b[3~\x1b[F\x1b[A\x1b[B\x1b[B\t\x7f\x13", "Ln 2/2"),
                ("\x07\x31\r", "Ln 1/2 Col 1")):
            send_keys(k, keys)
            settle(status(want), "edit result for %r" % keys)
        send_keys(k, "\x11")
        wait_exit(pid)
        assert cat("/jt_edit.txt") == "hello\norxxld", cat("/jt_edit.txt")
        return "insert, delete, arrows, find, goto, save, quit"
    report.run("edit basic", basic)

    def modified_quit():
        pid = start("/jt_edit.txt")
        send_keys(k, "Z")
        settle(status("[modified]"), "modified flag")
        send_keys(k, "\x11")
        wait_screen(k, lambda d: "Ctrl+Q again" in d["rows"][-1], "quit prompt")
        assert pid in task_ids(k), "edit quit without confirmation"
        send_keys(k, "\x11")
        wait_exit(pid)
        assert cat("/jt_edit.txt") == "hello\norxxld"
        return "quit asks for confirmation and discards unsaved changes"
    report.run("edit modified quit", modified_quit)

    def large():
        pid = start("/edit_big.txt")
        settle(lambda d: d["rows"][0] == "line 1" and
               "Ln 1/%d" % (EDIT_BIG_LINES + 1) in d["rows"][-2],
               "large file loaded")
        send_keys(k, "\x07%d\r" % EDIT_BIG_LINES)
        settle(lambda d: "Ln %d/" % EDIT_BIG_LINES in d["rows"][-2] and
               any(r == "line %d" % EDIT_BIG_LINES for r in d["rows"]),
               "goto last line")
        send_keys(k, "\x1b[FX\x13")
        settle(lambda d: "bytes written" in d["rows"][-1], "saved")
        send_keys(k, "\x11")
        wait_exit(pid)
        doc = k.call("ls /")
        size = [e["size"] for e in doc["entries"]
                if e["name"].lower() == "edit_big.txt"]
        assert size == [EDIT_BIG_SIZE + 1], size
        return "%d byte file edited and saved" % EDIT_BIG_SIZE
    report.run("edit large file", large)

    def japanese():
        pid = start("/jp_edit.txt")
        settle(lambda d: d["rows"][0] == JP_EDIT_FIRST and d["rows"][1] == "abc"
               and "Ln 1/3 Col 1" in d["rows"][-2], "japanese text")
        for keys, col in (("\x1b[C\x1b[C", "Ln 1/3 Col 5"),
                          ("\x1b[D", "Ln 1/3 Col 3"),
                          ("\x1b[B", "Ln 2/3 Col 3"),
                          ("\x1b[A", "Ln 1/3 Col 3")):
            send_keys(k, keys)
            settle(status(col), "cursor %r" % keys)
        send_utf8(k, "は")
        settle(lambda d: d["rows"][0] == "日は本語テキスト" and
               "Ln 1/3 Col 5" in d["rows"][-2], "inserted character")
        send_keys(k, "\x7f")
        settle(lambda d: d["rows"][0] == JP_EDIT_FIRST and
               "Ln 1/3 Col 3" in d["rows"][-2], "backspace removed a whole character")
        send_keys(k, "\x1b[3~")
        settle(lambda d: d["rows"][0] == "日語テキスト", "delete removed a whole character")
        send_utf8(k, "\U0001F600漢")
        settle(lambda d: d["rows"][0] == "日\U0001F600漢語テキスト" and
               "Ln 1/3 Col 7" in d["rows"][-2], "non-BMP and wide characters")
        send_keys(k, "\x13")
        settle(lambda d: "bytes written" in d["rows"][-1], "saved")
        send_keys(k, "\x11")
        wait_exit(pid)
        assert cat("/jp_edit.txt") == "日\U0001F600漢語テキスト\nabc\n", cat("/jp_edit.txt")
        return "cursor, insert, backspace and delete work per character and column"
    report.run("edit japanese", japanese)


PAGE_UP = "\x1b[5;2~"
PAGE_DOWN = "\x1b[6;2~"


def type_keys(k, data):
    check_doc(k.call("keys " + data.encode("latin1").hex()), True)


def scrollback_checks(k, report):
    def scroll():
        page = screen_size(k)[1] - 1
        type_keys(k, PAGE_UP)
        doc = k.call("screen")
        check_doc(doc, True)
        assert doc["view_offset"] == page, doc["view_offset"]
        assert any("view_offset: 0" in r for r in doc["rows"]), doc["rows"]
        type_keys(k, PAGE_UP * 2 + PAGE_DOWN)
        assert k.call("screen")["view_offset"] == page
        type_keys(k, PAGE_UP + "\x15")
        assert k.call("screen")["view_offset"] == 0, "key press stayed scrolled"
        type_keys(k, PAGE_DOWN * 3)
        assert k.call("screen")["view_offset"] == 0
        type_keys(k, PAGE_UP)
        check_doc(k.call("echo again"), True)
        assert k.call("screen")["view_offset"] == 0, "output stayed scrolled"
        return "Shift+PgUp/PgDn scroll the console history; key or output returns"
    report.run("console scrollback", scroll)


def utf8_checks(k, report, machine):
    if machine != "q35-fs":
        return
    UP, DOWN, RIGHT, LEFT = b"\x1b[A", b"\x1b[B", b"\x1b[C", b"\x1b[D"
    HOME, END, DELETE = b"\x1b[H", b"\x1b[F", b"\x1b[3~"

    def ok(cmd, expect=None):
        doc = k.call(cmd)
        check_doc(doc, True, expect)
        return doc

    def names(path):
        return sorted(e["name"] for e in ok("ls " + path)["entries"])

    def fat_names():
        ok("write /日本語.txt テスト内容", {"path": "/日本語.txt"})
        assert ok("cat /日本語.txt")["content"] == "テスト内容"
        ok("write /\U0001F600絵.txt emoji")
        ok("mkdir /ディレクトリ")
        ok("write /ディレクトリ/中.txt x")
        assert names("/ディレクトリ") == ["中.txt"]
        root = names("/")
        for name in ("日本語.txt", "\U0001F600絵.txt", "ディレクトリ", "ホスト.txt"):
            assert name in root, (name, root)
        assert ok("cat /ホスト.txt")["content"] == "ホストの内容\n"
        ok("stat /\U0001F600絵.txt", {"size": 5})
        return "UTF-8 names round-trip, including a non-BMP character"
    report.run("fat utf-8 names", fat_names)

    def type_line(*keys):
        data = b""
        for part in keys:
            k.send(part)
            data += k.read_quiet()
        return data

    columns = screen_size(k)[0]
    head = (columns - 1) // 2
    check_doc(k.call("mode human"), True)
    try:
        type_line(b"echo ", "日本語テキスト".encode(), b"\r")
        type_line(b"echo ", "あいう".encode(), LEFT, b"\b", b"X\r")
        type_line(b"echo ", "漢字".encode(), b"\b\b\r")
        type_line(b"echo ", "あいう".encode(), HOME, RIGHT * 6, b"Y", END, b"Z\r")
        type_line(b"echo ", "あいう".encode(), HOME, RIGHT * 5, DELETE, b"\r")
        type_line(b"echo ", "\U0001F600𠮷".encode(), LEFT, b"\b\r")
        type_line(b"echo ", "か".encode()[:2])
        type_line("か".encode()[2:], b"\r")
        type_line(b"echo a\xffb\xe3\x81\r")
        type_line(b"cat /" + "日".encode(), b"\t", b"\r")
        type_line("cat /日本語.txt\r".encode())
        type_line(b"echo a", "あ".encode() * (head + 6), b"\r")
    finally:
        k.reenter_machine_mode()

    def display():
        rows = screen_rows(k)["rows"]
        assert "テスト内容" in rows, rows
        assert "a" + "あ" * head in rows and "あ" * 6 in rows, rows
        return "fullwidth text wraps at %d cells without splitting a glyph" % columns
    report.run("console utf-8 display", display)

    def editing():
        lines = [e["line"] for e in ok("history")["history"]]
        want = ["echo 日本語テキスト", "echo あXう", "echo ", "echo あYいうZ",
                "echo いう", "echo 𠮷", "echo か", "echo ab",
                "cat /日本語.txt "]
        got = [l for l in lines if l in want]
        assert got == want, (got, lines[-14:])
        return "backspace, delete, arrows, split and invalid bytes edit by character"
    report.run("console utf-8 editing", editing)


def output_checks(k, report):
    def machine_speed():
        t0 = time.time()
        doc = k.call("run tail /edit_big.txt 0", timeout=60)
        elapsed = time.time() - t0
        check_doc(doc, True, {"exit_code": 0})
        assert len(doc["output"]) == 64 * 1024, len(doc["output"])
        assert elapsed < 4, "64 KiB captured in %.1f s" % elapsed
        return "64 KiB captured in %.2f s" % elapsed
    report.run("output speed machine", machine_speed)

    def console_speed():
        check_doc(k.call("mode human"), True)
        try:
            k.read_quiet(0.5)
            t0 = time.time()
            k.send(b"run tail /edit_big.txt 0\r")
            k.read_until(b"exit_code: 0", timeout=60)
            elapsed = time.time() - t0
            k.read_until(b"> ")
        finally:
            k.reenter_machine_mode()
        assert elapsed < 10, "%d bytes took %.1f s" % (EDIT_BIG_SIZE, elapsed)
        return "%d bytes to the console in %.2f s" % (EDIT_BIG_SIZE, elapsed)
    report.run("output speed console", console_speed)

    def more_screen(want, what, redraw=True):
        deadline = time.time() + 30
        while True:
            if redraw:
                send_keys(k, CTRL_L)
            time.sleep(0.3)
            doc = screen_rows(k)
            if want(doc):
                return doc
            assert time.time() < deadline, "more never showed %s: %s" % (
                what, doc["rows"])

    def more_file():
        page = screen_size(k)[1] - 1

        def span(first):
            return "%d-%d/%d" % (first, first + page - 1, EDIT_BIG_LINES)

        pid = k.call("run -b more /edit_big.txt")["pid"]
        deadline = time.time() + 30
        while k.call("rawkeys " + CTRL_L.encode().hex())["ok"] is False:
            assert time.time() < deadline, "more never entered raw mode"
            time.sleep(0.2)

        def status(text):
            return lambda d: text in d["rows"][-1]

        more_screen(lambda d: d["rows"][0] == "line 1" and
                    status(span(1))(d), "first page")
        for keys, want in (
                (" ", span(page + 1)),
                ("b", span(1)),
                ("\r", span(2)),
                ("\x1b[6~", span(page + 2)),
                ("\x1b[5~", span(2)),
                ("\x1b[A", span(1)),
                ("\x1b[F", "(END)"),
                ("\x1b[H", span(1))):
            send_keys(k, keys)
            more_screen(status(want), "status %r after %r" % (want, keys))
        send_keys(k, "/line 123\r")
        doc = more_screen(lambda d: d["rows"][0] == "line 123", "search hit")
        send_keys(k, "n")
        more_screen(lambda d: d["rows"][0] == "line 1230", "next hit")
        send_keys(k, "/nosuchtext\r")
        time.sleep(1)
        doc = screen_rows(k)
        assert status("Pattern not found")(doc), doc["rows"]
        send_keys(k, "q")
        deadline = time.time() + 10
        while pid in task_ids(k):
            assert time.time() < deadline, "more did not exit"
            time.sleep(0.05)
        raw_released(k)
        return "pages, lines, home/end, search, quit"
    report.run("more file", more_file)

    def more_pipe():
        page = screen_size(k)[1] - 1
        check_doc(k.call("mode human"), True)
        try:
            k.read_quiet(0.5)
            k.send(b"run tail /edit_big.txt 0 | run more\r")
            data = k.read_until(b"(stdin)  1-%d/" % page, timeout=30)
            assert b"line %d" % page in data, data
            k.send(b" ")
            k.read_until(b"(stdin)  %d-%d/" % (page + 1, 2 * page))
            k.send(b"q")
            data = k.read_until(b"exit_code: 0")
            k.read_until(b"> ")
        finally:
            k.reenter_machine_mode()
        return "reads keys from the console while stdin is a pipe"
    report.run("more pipe", more_pipe)

    def more_japanese():
        # more wraps one column short of the screen.
        per_row = (screen_size(k)[0] - 1) // 2
        wrapped = ["あ" * min(per_row, JP_MORE_CHARS - i)
                   for i in range(0, JP_MORE_CHARS, per_row)] + ["終わり"]
        pid = k.call("run -b more /jp_more.txt")["pid"]
        deadline = time.time() + 30
        while k.call("rawkeys " + CTRL_L.encode().hex())["ok"] is False:
            assert time.time() < deadline, "more never entered raw mode"
            time.sleep(0.2)
        doc = more_screen(lambda d: d["rows"][:len(wrapped)] == wrapped,
                          "wrapped japanese lines")
        total = "1-%d/%d" % (len(wrapped), len(wrapped))
        assert total in doc["rows"][-1], doc["rows"][-1]
        send_utf8(k, "/わり\r")
        more_screen(lambda d: "Pattern not found" not in d["rows"][-1],
                    "japanese search")
        send_keys(k, "q")
        deadline = time.time() + 10
        while pid in task_ids(k):
            assert time.time() < deadline, "more did not exit"
            time.sleep(0.05)
        raw_released(k)
        return "fullwidth lines wrap by display width"
    report.run("more japanese", more_japanese)


def io_checks(k, report):
    def throughput(chunk):
        def run():
            t0 = time.time()
            doc = k.call("run iobench /jt_io.bin 8192 %d" % chunk, timeout=60)
            elapsed = time.time() - t0
            check_doc(doc, True, {"exit_code": 0})
            assert "verify=ok" in doc["output"], doc["output"]
            assert elapsed < 5, "8 MiB took %.1f s: %s" % (elapsed, doc["output"])
            doc = k.call("rm /jt_io.bin")
            check_doc(doc, True)
            return "8 MiB at %d KiB chunks in %.2f s" % (chunk // 1024, elapsed)
        return run
    for chunk in (65536, 1048576):
        report.run("io throughput %d" % chunk, throughput(chunk))


def sse_check(k, report):
    def concurrent_fpu():
        for scale in (1, 2):
            check_doc(k.call("run -b fpu %d" % scale), True)
        check_doc(k.call("run fpu 3"), True,
                  {"exit_code": 0, "output": "fpu ok scale=4"})
        return "3 processes using SSE concurrently; no corruption"
    report.run("concurrent fpu", concurrent_fpu)


def kill_checks(k, report, machine):
    def background(cmd):
        doc = k.call("run -b " + cmd)
        check_doc(doc, True)
        return doc["pid"]

    def kill_user_spin():
        kill_and_wait(k, background("spin"))
        return "spinning user task killed"
    report.run("kill user spin", kill_user_spin)

    def kill_user_stdin():
        pid = background("ask")
        time.sleep(0.3)
        kill_and_wait(k, pid)
        return "user task blocked on stdin killed"
    report.run("kill user stdin", kill_user_stdin)

    def kill_kernel_spin():
        doc = k.call("spawn spin")
        check_doc(doc, True)
        kill_and_wait(k, doc["task"])
        return "kernel task killed at its kill point"
    report.run("kill kernel spin", kill_kernel_spin)

    if machine != "q35-fs":
        return

    def kill_fsloop():
        for delay in (0.05, 0.13, 0.31, 0.2, 0.07, 0.4, 0.11, 0.23):
            pid = background("fsloop /fl.txt")
            time.sleep(delay)
            kill_and_wait(k, pid)
            check_doc(k.call("ls /"), True)
        check_doc(k.call("write /after.txt alive"), True)
        doc = k.call("cat /after.txt")
        check_doc(doc, True)
        return "8 kills during file syscalls; fs still usable"
    report.run("kill during fs syscalls", kill_fsloop)

    def orphans_reaped():
        for _ in range(24):
            doc = k.call("run launch -n /bin/hello")
            check_doc(doc, True, {"exit_code": 0, "output": "started"})
        deadline = time.time() + 3
        while len(task_ids(k)) > 8:
            assert time.time() < deadline, "orphans not reaped"
            time.sleep(0.05)
        return "24 launch -n; no slot exhaustion"
    report.run("orphans reaped", orphans_reaped)

    def output_after_capture():
        doc = k.call("run launch -n /bin/sleeper")
        check_doc(doc, True, {"exit_code": 0, "output": "started"})
        assert "uptime" not in doc["output"], doc
        text = k.wait_event(
            lambda e: e["event"] == "log" and "uptime:" in e["text"])["text"]
        check_doc(k.call("hello"), True)
        return text
    report.run("output after capture ends", output_after_capture)


def udrv_checks(k, report, machine):
    if machine not in ("q35-full", "q35-fs"):
        return
    nics = [d for d in k.call("lspci")["devices"]
            if d["vendor"] == "0x8086" and d["device_id"] == "0x10d3"]
    assert len(nics) == 2, nics
    bdf = ["%02x:%02x.%x" % (d["bus"], d["device"], d["function"])
           for d in nics]
    kernel_nic, free_nic = bdf

    def free_pages():
        return k.call("pages")["free_pages"]

    def drvrun(args, want_ok, expect=None):
        doc = k.call("drvrun %s %s" % (free_nic, args))
        check_doc(doc, want_ok, expect)
        return doc

    def kernel_claimed():
        doc = k.call("drvrun %s hello" % kernel_nic)
        check_doc(doc, False)
        assert doc["code"] == "busy", doc
        return str(doc)
    report.run("udrv kernel-owned device", kernel_claimed)

    def sample_driver():
        drvrun("nicdrv", True)
        before = free_pages()
        drvrun("nicdrv", True, {
            "exit_code": 0, "output": "nicdrv: io match\n"
            "nicdrv: dma done\nnicdrv: irq ok\nnicdrv: idle wait 0"})
        assert free_pages() == before, "pages leaked"
        return "mac, port io, dma, msi ok"
    report.run("udrv sample driver", sample_driver)

    def rtl8168_probe_failure():
        before = free_pages()
        drvrun("rtl8168d", True, {
            "exit_code": 1, "output": "rtl8168d: unsupported device 8086:10d3"})
        assert free_pages() == before, "pages leaked"
        return "refuses a device that is not an RTL8168"
    report.run("udrv rtl8168d probe failure", rtl8168_probe_failure)

    def no_grant():
        check_doc(k.call("run nicdrv"), True,
                  {"exit_code": 1, "output": "cfg_read failed"})
        return "syscalls refused without a grant"
    report.run("udrv without grant", no_grant)

    def exclusive_then_released():
        doc = drvrun("-b sleeper", True)
        busy = k.call("drvrun %s hello" % free_nic)
        check_doc(busy, False)
        assert busy["code"] == "busy", busy
        kill_and_wait(k, doc["pid"])
        drvrun("nicdrv", True, {"exit_code": 0})
        return "second grant refused, allowed after kill"
    report.run("udrv exclusive grant", exclusive_then_released)

    def released_after_fault():
        drvrun("fault", True, {"faulted": True})
        drvrun("nicdrv", True, {"exit_code": 0})
        return "grant released after a user fault"
    report.run("udrv release on fault", released_after_fault)


def svc_checks(k, report, machine):
    if machine != "q35-fs":
        return
    nics = [d for d in k.call("lspci")["devices"]
            if d["vendor"] == "0x8086" and d["device_id"] == "0x10d3"]
    free_nic = "%02x:%02x.%x" % (nics[1]["bus"], nics[1]["device"],
                                 nics[1]["function"])

    def svc(cmd, want_ok=True, expect=None, error=None):
        doc = k.call("svc " + cmd)
        check_doc(doc, want_ok, expect)
        if error is not None:
            assert error in doc["error"], doc
        return doc

    def status(name):
        return svc("status " + name)

    def wait_for(name, pred, what, timeout=5):
        deadline = time.time() + timeout
        while True:
            doc = status(name)
            if pred(doc):
                return doc
            assert time.time() < deadline, "%s: %s" % (what, doc)
            time.sleep(0.1)

    def events(name):
        return [(e["event"], e["detail"])
                for e in svc("log " + name)["events"]]

    def has_event(name, event, detail):
        assert any(e == event and detail in d for e, d in events(name)), \
            (event, detail, events(name))

    def config(text):
        check_doc(k.call("write /etc/kemos.conf " + text), True)

    check_doc(k.call("mkdir /svct"), True)
    for prog in ("ok", "crash", "fail", "hang"):
        check_doc(k.call("cp /bin/svcdemo /svct/%s.elf" % prog), True)

    report.run("svc list empty",
               lambda: str(svc("list", True, {"services": []})))
    for bad in ("add", "add x", "add Bad /svct/ok.elf", "add x svct/ok.elf",
                "add x /svct/ok.elf --device", "add x /svct/ok.elf --device zz",
                "add x /svct/ok.elf --dev 00:00.0", "trial", "trial x /p",
                "trial x /p 0", "commit", "commit x y", "start", "stop a b",
                "enable", "status", "log a b", "bogus"):
        report.run("svc " + bad, lambda bad=bad: str(svc(bad, False)))
    report.run("svc unknown service", lambda: str(svc(
        "status nosuch", False, error="no such service")))
    report.run("svc stop unknown", lambda: str(svc("stop nosuch", False)))

    def add():
        svc("add demo /svct/ok.elf")
        doc = svc("add demo /svct/ok.elf", False, error="already exists")
        assert doc["code"] == "failed", doc
        doc = status("demo")
        assert doc["state"] == "stopped" and not doc["enabled"], doc
        assert doc["committed"] == "/svct/ok.elf", doc
        listed = svc("list")["services"]
        assert [s["name"] for s in listed] == ["demo"], listed
        return str(doc)
    report.run("svc add and list", add)

    def start_stop():
        svc("start demo")
        svc("start demo", False, error="already running")
        wait_for("demo", lambda d: d["state"] == "committed", "start")
        time.sleep(0.5)
        assert status("demo")["state"] == "committed", "heartbeat service died"
        svc("stop demo")
        assert status("demo")["state"] == "stopped"
        svc("stop demo", False, error="not running")
        return "start, stop"
    report.run("svc start stop", start_stop)

    def running(name):
        if status(name)["state"] == "stopped":
            svc("start " + name)
        wait_for(name, lambda d: d["state"] == "committed", "running")

    def pid_of(name):
        return status(name)["pid"]

    def trial_reverts(program, watchdog, reason, label):
        def fn():
            svc("start demo")
            old = pid_of("demo")
            svc("trial demo /svct/%s.elf %d" % (program, watchdog))
            doc = wait_for("demo", lambda d: d["state"] == "committed"
                           and d["pid"] != old and "trial" not in d, label)
            assert doc["committed"] == "/svct/ok.elf", doc
            has_event("demo", "trial_fail", reason)
            has_event("demo", "revert", "/svct/ok.elf")
            time.sleep(0.3)
            assert status("demo")["state"] == "committed"
            svc("stop demo")
            return "reverted to committed"
        report.run(label, fn)
    trial_reverts("crash", 3000, "fault", "svc trial crash reverts")
    trial_reverts("fail", 3000, "exit 3", "svc trial exit reverts")
    trial_reverts("hang", 400, "no heartbeat for 400 ms",
                  "svc trial hang reverts")

    def trial_alive():
        svc("trial demo /svct/ok.elf 400")
        time.sleep(1.2)
        doc = status("demo")
        assert doc["state"] == "trial" and doc["trial"] == "/svct/ok.elf" \
            and doc["watchdog_ms"] == 400, doc
        return str(doc)
    report.run("svc trial heartbeats stay alive", trial_alive)

    def commit_without_config():
        doc = svc("commit demo", False, error="svc_commit_approval")
        assert "not set" in doc["error"], doc
        assert status("demo")["state"] == "trial"
        return doc["error"]
    report.run("svc commit without config", commit_without_config)

    def commit_bad_config():
        config("svc_commit_approval=maybe")
        svc("commit demo approve", False, error="svc_commit_approval")
        assert status("demo")["state"] == "trial"
        return "bad value refused"
    report.run("svc commit bad config", commit_bad_config)

    def commit_required():
        config("svc_commit_approval=required")
        svc("commit demo", False, error="approve")
        svc("commit demo please", False)
        assert status("demo")["state"] == "trial"
        svc("commit demo approve")
        doc = status("demo")
        assert doc["state"] == "committed" and "trial" not in doc, doc
        assert doc["committed"] == "/svct/ok.elf", doc
        has_event("demo", "commit", "human approved")
        return str(doc)
    report.run("svc commit approval required", commit_required)

    def commit_needs_trial():
        svc("commit demo approve", False, error="no trial")
        return "committed version is not a trial"
    report.run("svc commit without trial", commit_needs_trial)

    def commit_none():
        config("svc_commit_approval=none")
        svc("trial demo /svct/ok.elf 3000")
        svc("commit demo")
        has_event("demo", "commit", "no approval required")
        return "no approval needed"
    report.run("svc commit approval none", commit_none)

    def committed_died():
        svc("add dies /svct/crash.elf")
        svc("start dies")
        doc = wait_for("dies", lambda d: d["state"] == "stopped", "died")
        has_event("dies", "died", "fault")
        time.sleep(0.5)
        assert status("dies")["state"] == "stopped", "restarted"
        return doc["last_result"]
    report.run("svc committed crash stays dead", committed_died)

    def committed_hang():
        svc("add hangs /svct/hang.elf")
        svc("start hangs")
        time.sleep(1.2)
        doc = status("hangs")
        assert doc["state"] == "committed", doc
        svc("stop hangs")
        return "no watchdog on committed"
    report.run("svc committed hang not reverted", committed_hang)

    def trial_without_committed():
        svc("add fresh /svct/ok.elf")
        svc("stop fresh", False)
        svc("trial fresh /svct/crash.elf 3000")
        doc = wait_for("fresh", lambda d: "trial" not in d, "trial gone")
        assert doc["state"] == "committed", doc
        return str(doc)
    report.run("svc trial crash reverts to added version", trial_without_committed)

    def trial_bad_path():
        running("demo")
        doc = svc("trial demo /svct/nosuch.elf 1000", False)
        assert status("demo")["state"] == "committed", doc
        has_event("demo", "trial_fail", "not found")
        svc("stop demo")
        return doc["error"]
    report.run("svc trial missing program", trial_bad_path)

    def stop_trial():
        running("demo")
        svc("trial demo /svct/ok.elf 3000")
        svc("stop demo")
        doc = status("demo")
        assert doc["state"] == "stopped" and "trial" not in doc, doc
        return str(doc)
    report.run("svc stop discards trial", stop_trial)

    def enable():
        svc("enable demo")
        assert status("demo")["enabled"]
        svc("disable demo")
        assert not status("demo")["enabled"]
        svc("enable nosuch", False)
        return "toggled"
    report.run("svc enable disable", enable)

    def device_grant():
        svc("add nic /svct/ok.elf --device " + free_nic)
        svc("start nic")
        assert status("nic")["device"] == free_nic
        busy = k.call("drvrun %s hello" % free_nic)
        check_doc(busy, False)
        assert busy["code"] == "busy", busy
        svc("trial nic /svct/crash.elf 3000")
        wait_for("nic", lambda d: "trial" not in d, "trial failed")
        wait_for("nic", lambda d: d["state"] == "committed", "reverted")
        svc("stop nic")
        check_doc(k.call("drvrun %s hello" % free_nic), True)
        return "device owned by the service, released on stop"
    report.run("svc device grant", device_grant)

    def no_leak():
        before = k.call("pages")["free_pages"]
        running("demo")
        svc("trial demo /svct/crash.elf 3000")
        wait_for("demo", lambda d: "trial" not in d, "trial failed")
        svc("trial demo /svct/hang.elf 300")
        wait_for("demo", lambda d: "trial" not in d, "watchdog")
        svc("stop demo")
        time.sleep(0.3)
        assert k.call("pages")["free_pages"] == before, "pages leaked"
        return "pages stable"
    report.run("svc no page leak", no_leak)


def svc_persistence(report):
    def fn():
        with tempfile.TemporaryDirectory() as tmp:
            image = os.path.join(tmp, "disk.img")
            make_disk(image, ["svc_commit_approval=none"])
            with Kemos("q35-fs", image) as k:
                for cmd in ("mkdir /svct", "cp /bin/svcdemo /svct/ok.elf",
                            "cp /bin/svcdemo /svct/crash.elf",
                            "svc add keep /svct/ok.elf",
                            "svc add idle /svct/ok.elf",
                            "svc trial idle /svct/crash.elf 3000",
                            "svc enable keep"):
                    check_doc(k.call(cmd), True)
            with Kemos("q35-fs", image) as k:
                doc = k.call("svc list")
                check_doc(doc, True)
                by_name = {s["name"]: s for s in doc["services"]}
                assert set(by_name) == {"keep", "idle"}, doc
                keep, idle = by_name["keep"], by_name["idle"]
                assert keep["enabled"] and keep["state"] == "committed" \
                    and keep["committed"] == "/svct/ok.elf", keep
                assert not idle["enabled"] and idle["state"] == "stopped", idle
                time.sleep(0.5)
                check_doc(k.call("svc status keep"), True,
                          {"state": "committed"})
            return str(keep)
    report.run("svc state survives reboot", fn)


def unic_checks(report):
    def fn():
        server = ThreadingHTTPServer(("0.0.0.0", 0), FetchHandler)
        threading.Thread(target=server.serve_forever, daemon=True).start()
        url = "http://10.0.2.2:%d/big" % server.server_address[1]
        with tempfile.TemporaryDirectory() as tmp:
            image = os.path.join(tmp, "disk.img")
            make_disk(image, ["svc_commit_approval=none", "nic_driver=user"])
            with Kemos("q35-fs", image) as k:
                check_doc(k.call("ifconfig"), False)
                nics = [d for d in k.call("lspci")["devices"]
                        if d["vendor"] == "0x8086" and d["device_id"] == "0x10d3"]
                bdf = "%02x:%02x.%x" % (nics[0]["bus"], nics[0]["device"],
                                        nics[0]["function"])
                for cmd in ("mkdir /svct", "cp /bin/svcdemo /svct/crash.elf",
                            "svc add nic /bin/e1000d --device " + bdf,
                            "svc enable nic"):
                    check_doc(k.call(cmd), True)
            with Kemos("q35-fs", image) as k:
                def link():
                    doc = k.call("ifconfig")
                    return doc["ok"] and doc["interfaces"][0]["link"]

                def wait_link(up, what):
                    deadline = time.time() + 10
                    while link() != up:
                        assert time.time() < deadline, what
                        time.sleep(0.1)

                wait_link(True, "driver service did not bring eth0 up")
                deadline = time.time() + 15
                while k.call("ifconfig")["interfaces"][0].get("ip") != "10.0.2.15":
                    assert time.time() < deadline, "boot DHCP did not configure eth0"
                    time.sleep(0.2)
                check_doc(k.call("ping 10.0.2.2 2"), True, {"received": 2})
                doc = k.call("fetch %s /unic_big.txt" % url, timeout=60)
                check_doc(doc, True, {"bytes": len(FETCH_BIG), "status": 200})
                def wait_status(pred, what):
                    deadline = time.time() + 10
                    while True:
                        doc = k.call("svc status nic")
                        if pred(doc):
                            return
                        assert time.time() < deadline, "%s: %s" % (what, doc)
                        time.sleep(0.1)

                kill_and_wait(k, k.call("svc status nic")["pid"])
                wait_link(False, "eth0 stayed up after the driver died")
                wait_status(lambda d: d["state"] == "stopped", "driver not reaped")
                check_doc(k.call("ping 10.0.2.2 1"), False)
                check_doc(k.call("svc start nic"), True)
                wait_link(True, "driver restart did not bring eth0 up")
                check_doc(k.call("ping 10.0.2.2 2"), True, {"received": 2})
                check_doc(k.call("svc trial nic /svct/crash.elf 2000"), True)
                wait_status(lambda d: d["state"] == "committed" and
                            "start" in d["last_result"], "trial not reverted")
                events = [e["event"] for e in k.call("svc log nic")["events"]]
                assert "trial_fail" in events and "revert" in events, events
                wait_link(True, "reverted driver did not bring eth0 up")
                check_doc(k.call("ping 10.0.2.2 2"), True, {"received": 2})
        server.shutdown()
        return "dhcp, ping, fetch, kill, restart and trial revert over the user driver"
    report.run("user space nic driver", fn)


def script_files(directory):
    """Boot image files: /etc/profile and the scripts the sh test runs."""
    texts = {
        "etc/profile": "# boot profile\n\necho profile-ran > /profile_ran.txt\n",
        "sh_ok.txt": "# a comment\r\n\necho one > /sh_out.txt\r\n"
                     "  # indented comment\necho two >> /sh_out.txt\n"
                     "wc < /sh_out.txt > /sh_wc.txt",
        "sh_bad.txt": "echo before > /sh_bad_out.txt\ncat /nosuch\n"
                      "echo after >> /sh_bad_out.txt\n",
        "sh_nest.txt": "sh /sh_ok.txt\n",
        "sh_unknown.txt": "nosuchcmd\n",
    }
    files = []
    for name, text in texts.items():
        path = os.path.join(directory, name.replace("/", "_"))
        with open(path, "w", newline="") as f:
            f.write(text)
        files.append((name, path))
    return files


def make_disk(path, config, files=()):
    subprocess.run([sys.executable,
                    os.path.join(ROOT, "scripts", "make_disk.py"), path]
                   + sdk_args() + boot_args() + ["--config=" + line for line in config]
                   + ["--file=%s=%s" % item for item in files],
                   check=True, capture_output=True)


def tcc_checks(k, report):
    def run(label, cmd, expect=None, want_ok=True):
        report.run(label, case_runner(k, cmd, want_ok, expect))

    run("tcc mkdir", "run mkdir /tcc_out", {"exit_code": 0})
    run("tcc version", "run /bin/tcc -v", {"exit_code": 0, "output": "tcc version"})
    run("tcc compile hello", "run /bin/tcc -o /tcc_out/hello.elf /tcctest/hello.c",
        {"exit_code": 0, "output": ""})
    run("tcc run hello", "run /tcc_out/hello.elf a b",
        {"exit_code": 0, "output": "hello from tcc argc=3\n"})
    run("tcc compile big", "run /bin/tcc -o /tcc_out/big.elf /tcctest/big.c",
        {"exit_code": 0, "output": ""})
    run("tcc run big", "run /tcc_out/big.elf", {
        "exit_code": 0,
        "output": "sum=55\nsorted=1,3,5,7,9\nfloat=2.000000 0.667 1\n"
                  "ldexp=24.000000 u64=18446744073709551615\n"
                  "file=line 42 text\n"})
    run("tcc compile spawn", "run /bin/tcc -o /tcc_out/spawn.elf /tcctest/spawn.c",
        {"exit_code": 0, "output": ""})
    run("tcc run spawn", "run /tcc_out/spawn.elf",
        {"exit_code": 0, "output": "argv[1] = x\nspawned=1 exit=0\n"})
    run("tcc broken source", "run /bin/tcc -o /tcc_out/broken.elf /tcctest/broken.c",
        {"exit_code": 1,
         "output": "/tcctest/broken.c:2: error: 'missing_symbol' undeclared\n"})
    run("tcc missing source", "run /bin/tcc -o /tcc_out/none.elf /tcctest/none.c",
        {"exit_code": 1, "output": "file '/tcctest/none.c' not found"})
    run("tcc no output on error", "run /tcc_out/broken.elf", want_ok=False)


AGENT_KEYS = ("ai_provider", "ai_model", "ai_endpoint", "ai_api_key",
              "ai_max_tokens", "ai_tool_approval")


def agent_conf(provider, port, key=DUMMY_KEY, approval="none", **override):
    values = {"ai_provider": provider, "ai_model": "dummy-model",
              "ai_endpoint": "http://10.0.2.2:%d" % port, "ai_api_key": key,
              "ai_max_tokens": "256", "ai_tool_approval": approval}
    values.update(override)
    return ["%s=%s" % (k, v) for k, v in values.items() if v is not None]


# (provider key in config, mock flavor, API key, chunked replies)
AGENT_FLAVORS = [
    ("claude", "claude", DUMMY_KEY, False),
    ("openai", "openai", DUMMY_KEY, False),
    ("gemini", "gemini", DUMMY_KEY, False),
    ("compat", "compat", DUMMY_KEY, True),
    ("nokey", "compat", "", False),
]


class AgentMocks:
    """One mock server per flavor, plus the config files the guest reads."""

    def __init__(self, tmp, tls_port):
        self.servers = {}
        self.files = []
        self.tmp = tmp
        for name, flavor, key, chunked in AGENT_FLAVORS:
            server = mock_ai.make_server(flavor, api_key=key, chunked=chunked)
            threading.Thread(target=server.serve_forever, daemon=True).start()
            self.servers[name] = server
            provider = "openai_compat" if flavor == "compat" else name
            self.add("/ai/%s.conf" % name,
                     agent_conf(provider, server.server_address[1], key))
        claude = self.port("claude")
        self.add("/ai/req.conf",
                 agent_conf("claude", claude, approval="required"))
        self.add("/ai/tls.conf", agent_conf(
            "claude", 0, ai_endpoint="https://10.0.2.2:%d" % tls_port))
        self.add("/ai/wrongkey.conf", agent_conf("claude", claude, key="other"))
        for i, key in enumerate(AGENT_KEYS):
            self.add("/ai/miss%d.conf" % i, [
                l for l in agent_conf("claude", claude) if not l.startswith(key + "=")])
        for name, override in (
                ("badprov", {"ai_provider": "gpt"}),
                ("emptykey", {"ai_api_key": ""}),
                ("badurl", {"ai_endpoint": "ftp://10.0.2.2"}),
                ("badtok", {"ai_max_tokens": "lots"}),
                ("badappr", {"ai_tool_approval": "maybe"})):
            self.add("/ai/%s.conf" % name, agent_conf("claude", claude, **override))

    def port(self, name):
        return self.servers[name].server_address[1]

    def add(self, dest, lines):
        host = os.path.join(self.tmp, dest.replace("/", "_"))
        with open(host, "w") as f:
            f.write("".join(l + "\n" for l in lines))
        self.files.append((dest.lstrip("/"), host))

    def shutdown(self):
        for server in self.servers.values():
            server.shutdown()


def agent_checks(k, report, machine, mocks):
    def agent(conf, prompt, exit_code=0, output=None, absent=None):
        quoted = prompt.replace("\\", "\\\\").replace('"', '\\"')
        doc = k.call("run agent -c %s -p %s" % (conf, quoted))
        check_doc(doc, True, {"exit_code": exit_code})
        for want in ([output] if isinstance(output, str) else output or []):
            assert want in doc["output"], (want, doc)
        assert absent is None or absent not in doc["output"], doc
        return doc

    def last(name):
        return mocks.servers[name].requests[-1]

    if machine != "q35-fs":
        return
    for name, flavor, key, chunked in AGENT_FLAVORS:
        conf = "/ai/%s.conf" % name
        mock = mocks.servers[name]

        def plain(conf=conf, mock=mock):
            doc = agent(conf, "hello \"q\" \u00e9", output="Mock reply to: hello \"q\" \u00e9\n")
            assert mock.requests[-1]["conversation"][-1]["text"] == "hello \"q\" \u00e9"
            return doc["output"]
        report.run("agent %s plain answer" % name, plain)

        def tool(conf=conf, mock=mock):
            doc = agent(conf, "tool shell uptime", output=[
                "[tool] shell: uptime\n", "tool result: {\"ok\":true"])
            conv = mock.requests[-1]["conversation"]
            assert [m["role"] for m in conv] == ["user", "assistant", "tool"], conv
            assert conv[1]["calls"][0][2] == {"command": "uptime"}, conv
            assert conv[2]["text"].startswith('{"ok":true'), conv
            return doc["output"]
        report.run("agent %s tool round trip" % name, tool)

        def two(conf=conf, mock=mock):
            doc = agent(conf, "tool two", output="tool result: {\"ok\":true")
            conv = mock.requests[-1]["conversation"]
            assert [m["role"] for m in conv] == ["user", "assistant", "tool", "tool"], conv
            return doc["output"]
        report.run("agent %s two tool calls" % name, two)

        def failure(prompt, want, conf=conf):
            def fn():
                return agent(conf, prompt, 1, "agent: " + want)["output"]
            return fn
        report.run("agent %s http 529" % name, failure("error:overloaded", "HTTP 529: "))
        report.run("agent %s http 401" % name, failure("error:auth", "HTTP 401: "))
        report.run("agent %s plain http 500" % name,
                   failure("error:plain", "HTTP 500: boom: not json"))
        report.run("agent %s bad json reply" % name,
                   failure("error:badjson", "response is not valid JSON"))
        report.run("agent %s empty reply" % name, failure("error:empty", "empty response"))

    report.run("agent untrusted tls", case_runner(
        k, "run agent -c /ai/tls.conf -p hello", True,
        {"exit_code": 1, "output":
         "agent: connect: permission denied (certificate rejected)"}))
    report.run("agent wrong api key", case_runner(
        k, "run agent -c /ai/wrongkey.conf -p hello", True,
        {"exit_code": 1, "output":
         "agent: HTTP 401: authentication_error: invalid x-api-key"}))

    for i, key in enumerate(AGENT_KEYS):
        report.run("agent missing " + key, case_runner(
            k, "run agent -c /ai/miss%d.conf -p hi" % i, True,
            {"exit_code": 1, "output": "agent: %s is not set" % key}))
    for name, text in (("badprov", "ai_provider must be"),
                       ("emptykey", "ai_api_key is empty"),
                       ("badurl", "ai_endpoint: endpoint must start with"),
                       ("badtok", "ai_max_tokens must be"),
                       ("badappr", "ai_tool_approval must be")):
        report.run("agent config " + name, case_runner(
            k, "run agent -c /ai/%s.conf -p hi" % name, True,
            {"exit_code": 1, "output": "agent: " + text}))

    claude = "/ai/claude.conf"

    def files():
        agent(claude, "tool write /ai_t.txt hello file", output="wrote 10 bytes to /ai_t.txt")
        check_doc(k.call("cat /ai_t.txt"), True, {"content": "hello file"})
        agent(claude, "tool read /ai_t.txt", output="tool result: hello file")
        agent(claude, "tool read /ai_missing.txt", output="error: /ai_missing.txt: no such file")
        agent(claude, "tool read /", output="is a directory")
        check_doc(k.call("rm /ai_t.txt"), True)
    report.run("agent file tools", files)

    def big():
        agent("/ai/openai.conf", "tool bigwrite /ai_big.txt", output="wrote 6000 bytes")
        check_doc(k.call("stat /ai_big.txt"), True, {"size": 6000})
        req = last("openai")
        assert len(req["raw"]) > 6000, len(req["raw"])
        check_doc(k.call("rm /ai_big.txt"), True)
    report.run("agent large request", big)

    def protected():
        agent(claude, "tool read /etc/kemos.conf", output="permission denied")
        agent(claude, "tool read /ETC/Kemos.Conf", output="permission denied")
        agent(claude, "tool write /etc/kemos.conf x", output="permission denied")
        agent(claude, "tool read /ai/claude.conf", output="is protected")
        assert "ai_provider=claude" in k.call("cat /etc/kemos.conf")["content"]
    report.run("agent config file protected", protected)

    def refused():
        agent(claude, "tool shell install sda sda", output="refused")
        agent(claude, "tool shell svc add x /y", output="refused")
        agent(claude, "tool shell run agent", output="refused")
        agent(claude, "tool shell cat /etc/kemos.conf", output="refused", absent=DUMMY_KEY)
    report.run("agent shell tool refusals", refused)

    def bad_args():
        agent(claude, "tool badargs", output="arguments were not valid JSON")
        conv = last("claude")["conversation"]
        assert conv[1]["calls"][0][2] == {}, conv
    report.run("agent invalid tool arguments", bad_args)

    def loop():
        mock = mocks.servers["claude"]
        before = len(mock.requests)
        doc = agent(claude, "tool loop", exit_code=1)
        assert len(mock.requests) - before == 20, len(mock.requests) - before
        return doc["output"][-60:]
    report.run("agent tool round limit", loop)

    def interactive():
        mock = mocks.servers["claude"]
        check_doc(k.call("mode human"), True)
        try:
            k.send(b"run agent -c /ai/req.conf\r")
            k.read_until(b"you> ")
            k.send(b"hello\r")
            data = k.read_until(b"you> ")
            assert b"Mock reply to: hello" in data, data
            long_line = "q" * 1500
            for i in range(0, len(long_line), 25):
                k.send(long_line[i:i + 25].encode())
                time.sleep(0.1)
            k.send(b"\r")
            k.read_until(b"you> ", timeout=60)
            assert mock.requests[-1]["conversation"][-1]["text"] == long_line
            k.send(b"tool shell uptime\r")
            data = k.read_until(b"approve? [y/N] ")
            assert b"[tool] shell: uptime" in data, data
            k.send(b"y\r")
            data = k.read_until(b"you> ")
            assert b"tool result: {\"ok\":true" in data, data
            conv = mock.requests[-1]["conversation"]
            assert [m["role"] for m in conv] == [
                "user", "assistant", "user", "assistant", "user", "assistant",
                "tool"], conv
            k.send(b"tool shell uptime\r")
            k.read_until(b"approve? [y/N] ")
            k.send(b"n\r")
            data = k.read_until(b"you> ")
            assert b"tool result: error: denied by the user" in data, data
            k.send(b"tool read /ai_missing.txt\r")
            data = k.read_until(b"you> ")
            assert b"approve?" not in data and b"no such file" in data, data
            k.send(b"exit\r")
            k.read_until(b"\n/> ")
        finally:
            k.reenter_machine_mode()
        return "approval y/n and read_file without prompt"
    report.run("agent approval on the console", interactive)


def boundary_checks(k, report, machine, mocks):
    if machine != "q35-fs":
        return
    claude = "/ai/claude.conf"

    def agent_shell(cmd):
        doc = k.call("run agent -c %s -p tool shell %s" % (claude, cmd))
        check_doc(doc, True, {"exit_code": 0})
        return doc["output"]

    def default_config():
        doc = k.call("run agent -p hello default")
        check_doc(doc, True, {"exit_code": 0, "output": "Mock reply to: hello default"})
        return doc["output"]
    report.run("agent reads config via config_get", default_config)

    def long_output():
        check_doc(k.call("run agent -c /ai/openai.conf -p tool bigwrite /ai_big.txt"),
                  True, {"output": "wrote 6000 bytes"})
        doc = k.call("run cat /ai_big.txt")
        check_doc(doc, True, {"exit_code": 0})
        assert len(doc["output"]) == 6000 and not doc["truncated"], doc["truncated"]
        check_doc(k.call("rm /ai_big.txt"), True)
        return "%d bytes captured" % len(doc["output"])
    report.run("process output longer than 2 KiB", long_output)

    def no_leak_file():
        assert not k.call("stat /leak.txt")["ok"]
    report.run("config not copied", no_leak_file)

    def not_agent():
        check_doc(k.call("run cfgtest"), True, {"output": "config_get: -13"})
        out = agent_shell("run cfgtest")
        assert "config_get: -13" in out, out
        out = agent_shell("run launch /bin/cfgtest")
        assert "config_get: -13" in out, out
        out = agent_shell("run -b cfgtest")
        assert "refused" not in out, out
    report.run("config_get only for the console agent", not_agent)

    def no_recursion():
        for cmd in ("run launch /bin/agent -x", "run -b /bin/agent -x",
                    "run agent -x"):
            out = agent_shell(cmd)
            assert "refused" in out or "permission denied" in out, out
            assert "usage: agent" not in out, out
        check_doc(k.call("run launch /bin/agent -x"), True,
                  {"output": "cannot spawn /bin/agent: permission denied"})
        out = agent_shell("run launch /bin/launch /bin/agent -x")
        assert "usage: agent" not in out, out
    report.run("agent cannot be started by programs", no_recursion)

    def config_via_shell():
        out = agent_shell("cat /etc/kemos.conf")
        assert "refused" in out and "ai_provider" not in out, out
        out = agent_shell("stat /etc/kemos.conf")
        assert "refused" in out, out
        out = agent_shell("rm /etc/kemos.conf")
        assert "refused" in out, out
        assert "ai_provider=claude" in k.call("cat /etc/kemos.conf")["content"]
    report.run("config unreachable from agent shell", config_via_shell)


def leak_checks(k, report):
    def listener(handler):
        server = socket.socket()
        server.bind(("0.0.0.0", 0))
        server.listen(64)
        threading.Thread(target=handler, args=(server,), daemon=True).start()
        return server

    def hold(server):
        held = []
        while True:
            held.append(server.accept()[0])

    def close(server):
        while True:
            threading.Timer(0.3, server.accept()[0].close).start()

    def sockfault(port, count):
        doc = k.call("run sockfault %d %d" % (port, count), timeout=30)
        check_doc(doc, True, {"faulted": True,
                              "output": "sockfault: %d connected" % count})

    def usage():
        return k.call("pages")["free_pages"], k.call("heap")["final"]["used"]

    def closing_peer():
        port = listener(close).getsockname()[1]
        before = usage()
        for _ in range(4):
            sockfault(port, 3)
            time.sleep(3)
        assert usage() == before, (before, usage())
        return "12 sockets abandoned by faulting processes; 8 slots reused"
    report.run("sockets freed after faults", closing_peer)

    def silent_peer():
        port = listener(hold).getsockname()[1]
        before = usage()
        for _ in range(2):
            sockfault(port, 3)
        time.sleep(6)
        sockfault(port, 8)
        time.sleep(6)
        assert usage() == before, (before, usage())
        return "slots held by a silent peer are reclaimed"
    report.run("connection slots reclaimed", silent_peer)


def socket_checks(k, report, web_port, tls_port):
    def httpget(args, exit_code, output):
        def fn():
            doc = k.call("run httpget " + args)
            check_doc(doc, True, {"exit_code": exit_code, "output": output})
            return str(doc)
        return fn
    base = "http://10.0.2.2:%d" % web_port
    report.run("httpget status and body", httpget(
        base + "/hello", 0, "HTTP/1.0 200 OK\nsocket hello\n"))
    report.run("httpget 404", httpget(
        base + "/nope", 0, "HTTP/1.0 404 Not Found\nmissing\n"))
    report.run("httpget multi-segment body", httpget(
        base + "/big", 0, "line 0149\n"))
    report.run("httpget connection refused", httpget(
        "http://10.0.2.2:1/", 1, "httpget: connect: connection reset"))
    report.run("httpget bad scheme", httpget(
        "ftp://10.0.2.2/", 2, "only http:// and https://"))
    report.run("httpget bad port", httpget(
        "http://10.0.2.2:99999/", 2, "bad port"))
    report.run("httpget untrusted tls", httpget(
        "https://10.0.2.2:%d/hello" % tls_port, 1,
        "httpget: connect: permission denied (certificate rejected)"))


def https_checks(k, report):
    def fetch(url, error=None):
        def fn():
            doc = k.call("http " + url)
            check_doc(doc, error is None, {"status": 200} if error is None
                      else None)
            if error is not None:
                assert error in doc["error"], doc
            return str(doc)
        return fn
    report.run("https example.com", fetch("https://example.com/"))
    report.run("httpget dns+tls", case_runner(
        k, "run httpget https://example.com/", True,
        {"exit_code": 0, "output": " 200 OK\n"}))
    report.run("httpget expired cert", case_runner(
        k, "run httpget https://expired.badssl.com/", True,
        {"exit_code": 1, "output": "certificate rejected"}))
    report.run("httpget dns failure", case_runner(
        k, "run httpget http://nonexistent.invalid/", True,
        {"exit_code": 1, "output": "httpget: resolve:"}))
    report.run("https expired", fetch("https://expired.badssl.com/",
                                      "certificate expired"))
    report.run("https wrong host", fetch("https://wrong.host.badssl.com/",
                                         "bad hostname"))
    report.run("https self-signed", fetch("https://self-signed.badssl.com/",
                                          "unknown CA"))


def line_body(count):
    return b"".join(b"line %07d\n" % i for i in range(count))


FETCH_BIG = line_body(262144)
FETCH_SMALL = b"hello fetch \"q\" \xc3\xa9\n"


FETCH_REDIRECTS = {
    "/r301": (301, "/small"),
    "/r302": (302, "http://HOST/small"),
    "/r303": (303, "//HOST/small"),
    "/r307": (307, "/small"),
    "/r308": (308, "/small"),
    "/dir/rel": (302, "small"),
    "/loop": (302, "/loop"),
    "/to404": (302, "/missing"),
    "/badloc": (302, "ftp://x/y"),
}


class FetchHandler(BaseHTTPRequestHandler):
    def do_GET(self):
        if self.path == "/small":
            self.reply(200, FETCH_SMALL)
        elif self.path == "/big":
            self.reply(200, FETCH_BIG)
        elif self.path == "/empty":
            self.reply(200, b"")
        elif self.path == "/chunked":
            self.send_response(200)
            self.send_header("Transfer-Encoding", "chunked")
            self.end_headers()
            for i in range(0, len(FETCH_SMALL), 5):
                piece = FETCH_SMALL[i:i + 5]
                self.wfile.write(b"%x\r\n%s\r\n" % (len(piece), piece))
            self.wfile.write(b"0\r\n\r\n")
        elif self.path in FETCH_REDIRECTS:
            status, location = FETCH_REDIRECTS[self.path]
            self.redirect(status, location.replace(
                "HOST", self.headers["Host"]))
        elif self.path == "/nolocation":
            self.reply(302, b"")
        elif self.path == "/dir/small":
            self.reply(200, FETCH_SMALL)
        elif self.path.startswith("/chain/"):
            hops = int(self.path[7:])
            if hops == 0:
                self.reply(200, FETCH_SMALL)
            else:
                self.redirect(302, "/chain/%d" % (hops - 1))
        elif self.path == "/truncated":
            self.send_response(200)
            self.send_header("Content-Length", str(len(FETCH_BIG)))
            self.end_headers()
            self.wfile.write(FETCH_BIG[:100000])
            self.close_connection = True
        else:
            self.reply(404, b"nope")

    def redirect(self, status, location):
        self.send_response(status)
        self.send_header("location", location)
        self.send_header("Content-Length", "8")
        self.end_headers()
        self.wfile.write(b"moved...")

    def reply(self, status, body):
        self.send_response(status)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, *args):
        pass


def fetch_checks(k, report):
    server = ThreadingHTTPServer(("0.0.0.0", 0), FetchHandler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    base = "http://10.0.2.2:%d" % server.server_address[1]

    def fetch(route, path, want_ok=True, size=None, error=None, redirects=0):
        def fn():
            doc = k.call("fetch %s%s %s" % (base, route, path))
            check_doc(doc, want_ok, {"path": path, "bytes": size, "status": 200,
                                     "redirects": redirects}
                      if want_ok else None)
            if error is not None:
                assert error in doc["error"], doc
            return str(doc)
        return fn

    def absent(path):
        assert not k.call("stat " + path)["ok"], path

    def content(path, text):
        doc = k.call("cat " + path)
        check_doc(doc, True)
        assert doc["content"] == text, doc
        return str(doc)

    report.run("fetch small", fetch("/small", "/ft_small.txt", size=len(FETCH_SMALL)))
    report.run("fetch small content", lambda: content(
        "/ft_small.txt", FETCH_SMALL.decode()))
    report.run("fetch chunked", fetch("/chunked", "/ft_chunk.txt", size=len(FETCH_SMALL)))
    report.run("fetch chunked content", lambda: content(
        "/ft_chunk.txt", FETCH_SMALL.decode()))
    report.run("fetch empty", fetch("/empty", "/ft_empty.txt", size=0))
    report.run("fetch big", fetch("/big", "/ft_big.txt", size=len(FETCH_BIG)))

    report.run("fetch big size", lambda: check_doc(
        k.call("stat /ft_big.txt"), True, {"size": len(FETCH_BIG)}))
    report.run("fetch replaces file", fetch("/small", "/ft_big.txt", size=len(FETCH_SMALL)))
    for route, hops in (("/r301", 1), ("/r302", 1), ("/r303", 1), ("/r307", 1),
                        ("/r308", 1), ("/dir/rel", 1), ("/chain/5", 5)):
        report.run("fetch redirect " + route, fetch(
            route, "/ft_redir.txt", size=len(FETCH_SMALL), redirects=hops))
        report.run("fetch redirect content", lambda: content(
            "/ft_redir.txt", FETCH_SMALL.decode()))
    for route, error in (("/chain/6", "too many redirects"),
                         ("/loop", "too many redirects"),
                         ("/nolocation", "Location"),
                         ("/badloc", "bad redirect"),
                         ("/to404", "HTTP status 404")):
        report.run("fetch " + route, fetch(
            route, "/ft_redir_bad.txt", False, error=error))
    report.run("fetch redirect failures leave no file",
               lambda: absent("/ft_redir_bad.txt"))
    check_doc(k.call("rm /ft_redir.txt"), True)
    report.run("fetch 404", fetch("/missing", "/ft_404.txt", False, error="HTTP status 404"))
    report.run("fetch 404 leaves no file", lambda: absent("/ft_404.txt"))
    report.run("fetch truncated", fetch("/truncated", "/ft_cut.txt", False))
    report.run("fetch truncated removed", lambda: absent("/ft_cut.txt"))
    report.run("fetch bad path", fetch("/small", "/nodir/x.txt", False))
    for cmd in ("fetch", "fetch " + base + "/small", "fetch ftp://x/ /f",
                "fetch %s/small /a /b" % base):
        report.run(cmd[:28], case_runner(k, cmd, False))
    for name in ("small.txt", "chunk.txt", "empty.txt", "big.txt"):
        check_doc(k.call("rm /ft_" + name), True)
    server.shutdown()


def agent_internet_checks(report):
    for provider, endpoint, want in (
            ("claude", "https://api.anthropic.com", "HTTP 401"),
            ("openai", "https://api.openai.com", "HTTP 401"),
            ("gemini", "https://generativelanguage.googleapis.com", "HTTP 400")):
        def fn(provider=provider, endpoint=endpoint, want=want):
            with tempfile.TemporaryDirectory() as tmp:
                path = os.path.join(tmp, "real.conf")
                with open(path, "w") as f:
                    f.write("".join(l + "\n" for l in agent_conf(
                        provider, 0, ai_endpoint=endpoint,
                        ai_model="dummy-model")))
                image = os.path.join(tmp, "disk.img")
                make_disk(image, [], [("ai/real.conf", path)])
                with Kemos("q35-fs", image) as k:
                    check_doc(k.call("dhcp"), True)
                    doc = k.call("run agent -c /ai/real.conf -p hello",
                                 timeout=60)
                    check_doc(doc, True, {"exit_code": 1})
                    assert "agent: " + want in doc["output"], doc
                    return doc["output"]
        report.run("agent real %s dummy key" % provider, fn)


KEYPAD_CASES = (
    ("kp_multiply", "2a"), ("kp_divide", "2f"), ("kp_subtract", "2d"),
    ("kp_add", "2b"), ("kp_enter", "0a"), ("kp_1", "31"), ("kp_0", "30"),
    ("kp_decimal", "2e"), ("num_lock", None), ("kp_8", "1b 5b 41"),
    ("kp_1", "1b 5b 46"), ("kp_decimal", "1b 5b 33 7e"),
    ("kp_multiply", "2a"), ("num_lock", None), ("kp_7", "37"),
)


def keypad_checks(report, machine):
    def keypad():
        with tempfile.TemporaryDirectory() as tmp:
            path = os.path.join(tmp, "monitor.sock")
            with Kemos(machine, qemu_arg=[
                    "-monitor", "unix:%s,server,nowait" % path]) as k:
                mon = socket.socket(socket.AF_UNIX)
                mon.connect(path)
                for key, want in KEYPAD_CASES:
                    if want is None:
                        mon.sendall(("sendkey %s\n" % key).encode())
                        time.sleep(0.3)
                        continue
                    size = "    size %dx%d" % screen_size(k)
                    k.call("run -b termtest")
                    wait_screen(k, lambda d: d["rows"][2] == size,
                                "termtest output")
                    mon.sendall(("sendkey %s\n" % key).encode())
                    wait_screen(k, lambda d: d["rows"][7] == "got %d: %s" % (
                        len(want.split()), want), "keypad %s" % key)
                mon.close()
        return "%d keypad cases" % len(KEYPAD_CASES)
    report.run("keypad", keypad)


def resolution_checks(report):
    def resolution():
        with Kemos("pc", qemu_arg=["-vga", "none", "-device",
                                   "VGA,xres=1366,yres=768"]) as k:
            assert screen_size(k) == (170, 48), screen_size(k)
            pid = k.call("run -b termtest")["pid"]
            wait_screen(k, lambda d: d["rows"][2] == "    size 170x48",
                        "termtest output")
            kill_and_wait(k, pid)
            pid = k.call("run -b edit /wide.txt")["pid"]
            doc = wait_screen(k, lambda d: d["rows"][-2].startswith(" /wide.txt"),
                              "edit status line")
            assert len(doc["rows"][-2]) == 170, doc["rows"][-2]
            kill_and_wait(k, pid)
        return "1366x768 gives a 170x48 console used in full"
    report.run("console resolution", resolution)


# QEMU sendkey names of characters that are not their own name (us layout)
IME_KEY_NAMES = {" ": "spc", "-": "minus", ".": "dot", ",": "comma",
                 "[": "bracket_left", "]": "bracket_right", "/": "slash",
                 "'": "apostrophe", "\n": "ret", "\x1b": "esc",
                 "\b": "backspace"}


def skk_candidates(reading):
    with open(os.path.join(ROOT, "build", "skk.dic"), encoding="utf-8") as f:
        for line in f:
            key, words = line.rstrip("\n").split(" ", 1)
            if key == reading:
                return words.split("/")
    raise AssertionError("no dictionary entry for " + reading)


def ime_checks(report, machine):
    with tempfile.TemporaryDirectory() as tmp:
        path = os.path.join(tmp, "monitor.sock")
        with Kemos(machine, qemu_arg=[
                "-monitor", "unix:%s,server,nowait" % path]) as k:
            mon = socket.socket(socket.AF_UNIX)
            mon.connect(path)

            def key(name):
                mon.sendall(("sendkey %s 20\n" % name).encode())
                time.sleep(0.06)

            def typed(text):
                for c in text:
                    name = IME_KEY_NAMES.get(c, c)
                    key("shift-" + c.lower() if c.isupper() else name)

            # The `screen` command prints its own result on the console, so
            # look once, after the keys arrived. In machine mode the line editor
            # echoes what reaches it: the cursor row then holds the text
            # committed since the previous look.
            def look():
                time.sleep(0.5)
                return screen_rows(k)

            def expect(committed, preedit="", popup=lambda p: p == ""):
                d = look()
                line = d["rows"][d["cursor_row"]].rstrip()
                assert (line, d["preedit"]) == (committed, preedit) \
                    and popup(d["popup"]), (line, d["preedit"], d["popup"])

            def clear():
                key("ctrl-u")

            def toggle():
                assert look()["ime"] == ""
                key("ctrl-spc")
                assert look()["ime"] == "あ"

            def romaji():
                typed("ka")
                expect("ka")
                clear()
                toggle()
                typed("k")
                expect("", "k")
                typed("a")
                expect("か")
                clear()
                typed("shisitsutuchitifuhujazyajyannn'")
                expect("ししつつちちふふじゃじゃじゃんん")
                clear()
                typed("gakkoumatchaxtulaxyasanpo")
                expect("がっこうまっちゃっぁゃさんぽ")
                clear()
                typed("ko-hi-,[ten].")
                expect("こーひー、「てん」。")
                clear()
                typed("qko-hi-qde")
                expect("コーヒーで")
                clear()
                return "variants, small kana, っ, punctuation, katakana toggle"
            report.run("ime romaji", romaji)

            if machine != "q35-fs":
                def no_dictionary():
                    typed("Nihon ")
                    expect("", "▽にほん",
                           lambda p: p.startswith("変換できません"))
                    typed("\n")
                    expect("にほん")
                    clear()
                    return "kana input works, conversion is reported missing"
                report.run("ime without dictionary", no_dictionary)
                mon.close()
                return

            def convert():
                typed("Nihongo")
                expect("", "▽にほんご")
                typed(" ")
                expect("", "▼日本語")
                typed("\n")
                expect("日本語")
                typed("Nihongo ")
                expect("", "▼日本語")
                typed("desu")
                expect("日本語です")
                clear()
                return "conversion commits on Enter or further typing"
            report.run("ime conversion", convert)

            def okurigana():
                for keys, word in (("KaKu", "書く"), ("OkuRu", "送る"),
                                   ("MoTte", skk_candidates("もt")[0] + "って")):
                    typed(keys)
                    expect("", "▼" + word)
                    typed("\n")
                    expect(word)
                    clear()
                return "uppercase marks the okurigana, also after っ"
            report.run("ime okurigana", okurigana)

            def candidates():
                words = skk_candidates("こう")
                typed("Kou ")
                expect("", "▼" + words[0])
                typed(" ")
                expect("", "▼" + words[1])
                typed("x")
                expect("", "▼" + words[0])
                typed("    ")
                expect("", "▼" + words[4],
                       lambda p: p.startswith("[%s]" % words[4]))
                typed("       ")
                expect("", "▼" + words[11],
                       lambda p: p.startswith("[%s]" % words[11]))
                typed("\n")
                expect(words[11])
                clear()
                return "Space and x step through; a paged list after four"
            report.run("ime candidates", candidates)

            def cancel():
                typed("Kanji ")
                expect("", "▼" + skk_candidates("かんじ")[0])
                typed("\x1b")
                expect("", "▽かんじ")
                typed("\b")
                expect("", "▽かん")
                key("ctrl-g")
                expect("")
                typed("Kana")
                key("ctrl-spc")
                expect("かな")
                assert look()["ime"] == ""
                clear()
                return "Esc, Ctrl+G and Backspace; turning off commits"
            report.run("ime cancel", cancel)

            def hankaku_zenkaku():
                check_doc(k.call("kbd jp"), True)
                key("grave_accent")
                typed("a")
                expect("あ")
                key("grave_accent")
                typed("a")
                expect("a")
                check_doc(k.call("kbd us"), True)
                clear()
                return "the JIS key toggles under the jp layout"
            report.run("ime hankaku/zenkaku", hankaku_zenkaku)

            def edit():
                k.call("run -b edit /ime.txt")
                deadline = time.time() + 60
                while k.call("rawkeys 0c")["ok"] is False:
                    assert time.time() < deadline, "edit never entered raw mode"
                    time.sleep(0.2)
                key("ctrl-spc")
                typed("Nihongo \n")
                typed("KaKu\n")
                key("ctrl-spc")
                key("ctrl-s")
                key("ctrl-q")
                deadline = time.time() + 30
                while k.call("rawkeys 41")["ok"]:
                    assert time.time() < deadline, "edit did not exit"
                    time.sleep(0.2)
                doc = k.call("cat /ime.txt")
                check_doc(doc, True, {"content": "日本語書く"})
                return "edit receives the committed text"
            report.run("ime in edit", edit)

            def shell():
                check_doc(k.call("mode human"), True)
                try:
                    k.read_quiet()
                    typed("echo ")
                    key("ctrl-spc")
                    typed("Nihongo \n")
                    key("ctrl-spc")
                    typed("\n")
                    k.read_until("\n日本語".encode())
                    k.read_quiet()
                finally:
                    k.reenter_machine_mode()
                doc = k.call("history")
                check_doc(doc, True)
                lines = [e["line"] for e in doc["history"]]
                assert "echo 日本語" in lines, lines
                return "the user shell receives the committed text"
            report.run("ime in ksh", shell)
            mon.close()


def usb_storage_checks(report):
    def usb_disk():
        with tempfile.TemporaryDirectory() as tmp:
            image = os.path.join(tmp, "usb.img")
            note = os.path.join(tmp, "note.txt")
            with open(note, "w") as f:
                f.write("hello usb\n")
            subprocess.run([sys.executable,
                            os.path.join(ROOT, "scripts", "make_disk.py"), image,
                            "--bin-dir", tmp, "--file", "usbfile.txt=" + note],
                           check=True, capture_output=True)
            with Kemos("q35-full", qemu_arg=[
                    "-drive", "file=%s,if=none,id=usbd,format=raw" % image,
                    "-device", "usb-storage,drive=usbd"]) as k:
                devices = {d["name"]: d for d in k.call("lsblk")["devices"]}
                assert devices["usb0"]["bytes"] == os.path.getsize(image), devices
                assert "usb0p1" in devices, devices
                doc = k.call("mount")
                assert {"device": "usb0p1", "path": "/mnt/usb0p1"} in [
                    {key: m[key] for key in ("device", "path")}
                    for m in doc["mounts"]], doc
                doc = k.call("cat /mnt/usb0p1/usbfile.txt")
                check_doc(doc, True)
                assert doc["content"] == "hello usb\n", doc
                check_doc(k.call("cp /sdk.tar /mnt/usb0p1/copy.tar",
                                 timeout=120), True)
                check_doc(k.call("write /mnt/usb0p1/new.txt written"), True)
                doc = k.call("cat /mnt/usb0p1/new.txt")
                assert doc["content"] == "written", doc
            assert fsck_ok(image)
            with open(image, "rb") as f:
                f.seek(2048 * 512)
                part = f.read()
            with open(SDK_TAR, "rb") as f:
                assert fat_file(part, "copy.tar") == f.read()
            assert fat_file(part, "new.txt") == b"written"
            return "usb0 read, write, 640 KiB copy verified on the host"
    report.run("usb storage", usb_disk)


def power_checks(report, machine):
    def shutdown():
        with Kemos(machine) as k:
            try:
                k.call("shutdown")
            except VmDied:
                return "QEMU exited"
            raise AssertionError("still running")
    report.run("shutdown", shutdown)

    def reboot():
        with Kemos(machine, qemu_arg=["-action", "reboot=reset"]) as k:
            check_doc(k.call("sleep 1"), True)
            assert k.call("uptime")["ms"] >= 1000
            k.send(b"99 reboot\n")
            k.read_until(b"\n/> ")
            k.reenter_machine_mode()
            doc = k.call("uptime")
            assert doc["ms"] < 1000, doc
            return "uptime restarted: %d ms" % doc["ms"]
    report.run("reboot", reboot)


def locale_checks(report):
    def date(config, want_ok=True, **expect):
        with tempfile.TemporaryDirectory() as tmp:
            image = os.path.join(tmp, "disk.img")
            make_disk(image, config)
            with Kemos("q35-fs", image) as k:
                doc = k.call("date")
                check_doc(doc, want_ok, expect)
                return doc, k.call("kbd")["layout"]

    def no_config():
        return str(date([], timezone="Z"))
    report.run("locale: none set", no_config)

    def jp_tokyo():
        doc, layout = date(["keyboard_layout=jp", "timezone=+09:00"],
                           timezone="+09:00")
        assert layout == "jp", layout
        return str(doc)
    report.run("locale: jp +09:00", jp_tokyo)

    def west():
        return str(date(["keyboard_layout=us", "timezone=-03:30"],
                        timezone="-03:30"))
    report.run("locale: us -03:30", west)

    def invalid():
        doc, layout = date(["keyboard_layout=dvorak", "timezone=tokyo"], False)
        assert "timezone" in doc["error"], doc
        assert layout == "us", layout
        return str(doc)
    report.run("locale: invalid values", invalid)


def cwd_checks(k, report, machine):
    if machine != "q35-fs":
        return

    def ok(cmd, expect=None):
        doc = k.call(cmd)
        check_doc(doc, True, expect)
        return doc

    def fails(cmd, code):
        doc = k.call(cmd)
        check_doc(doc, False)
        assert doc["code"] == code, doc

    def navigate():
        ok("pwd", {"cwd": "/"})
        ok("mkdir /wk")
        ok("mkdir /wk/sub")
        ok("write /wk/a.txt hello")
        ok("cd /wk", {"cwd": "/wk"})
        ok("pwd", {"cwd": "/wk"})
        assert ok("ls")["path"] == "/wk"
        ok("cat a.txt", {"content": "hello"})
        ok("cat ./sub/../a.txt", {"content": "hello"})
        ok("cd sub", {"cwd": "/wk/sub"})
        ok("cd ..", {"cwd": "/wk"})
        ok("cd ../wk/./sub/..", {"cwd": "/wk"})
        ok("write b.txt relative")
        ok("cat /wk/b.txt", {"content": "relative"})
        ok("cp a.txt sub/c.txt")
        ok("cat sub/c.txt", {"content": "hello"})
        fails("cd nosuch", "not_found")
        fails("cd a.txt", "failed")
        ok("pwd", {"cwd": "/wk"})
        return "cd, pwd, relative paths in shell commands"
    report.run("cwd shell commands", navigate)

    def programs():
        ok("cd /wk")
        ok("run cat a.txt", {"exit_code": 0, "output": "hello"})
        ok("run cwdtest", {"exit_code": 0, "output": "cwd=/wk\n"})
        ok("run cwdtest sub ..", {
            "exit_code": 0, "output": "cwd=/wk\nafter=/wk/sub\nreal=/wk\n"})
        ok("pwd", {"cwd": "/wk"})
        ok("run launch /bin/cwdtest", {"output": "cwd=/wk\n"})
        return "programs and spawned children inherit the cwd"
    report.run("cwd programs", programs)

    def shell_from_program():
        ok("cd /wk")
        doc = ok("run shellrun cat a.txt")
        assert "hello" in doc["output"], doc
        ok("run shellrun cd sub")
        ok("pwd", {"cwd": "/wk"})
        return "a program's cwd is its own"
    report.run("cwd per process", shell_from_program)

    def cleanup():
        ok("cd")
        ok("pwd", {"cwd": "/"})
        for path in ("/wk/sub/c.txt", "/wk/sub", "/wk/a.txt", "/wk/b.txt", "/wk"):
            ok("rm " + path)
    report.run("cwd cleanup", cleanup)


def fsops_checks(k, report, machine):
    if machine != "q35-fs":
        return

    def ok(cmd, expect=None):
        doc = k.call(cmd)
        check_doc(doc, True, expect)
        return doc

    def fails(cmd, text, code=None):
        doc = k.call(cmd)
        check_doc(doc, False)
        assert text in doc["error"], doc
        if code:
            assert doc["code"] == code, doc

    def names(path):
        return sorted(e["name"] for e in ok("ls " + path)["entries"])

    def touch_rmdir():
        ok("touch /ft.txt", {"path": "/ft.txt"})
        ok("cat /ft.txt", {"content": ""})
        ok("write /ft.txt keep")
        before = ok("stat /ft.txt")["mtime"]
        time.sleep(2.2)
        ok("touch /ft.txt")
        doc = ok("stat /ft.txt")
        assert doc["size"] == 4 and doc["mtime"] != before, (doc, before)
        ok("mkdir /fd")
        fails("touch /fd", "directory")
        fails("rmdir /ft.txt", "not a directory")
        ok("write /fd/x.txt 1")
        fails("rmdir /fd", "not empty")
        ok("rm /fd/x.txt")
        ok("rmdir /fd")
        fails("rmdir /fd", "not found", "not_found")
        ok("rm /ft.txt")
        return "touch creates and updates; rmdir only empty directories"
    report.run("touch and rmdir", touch_rmdir)

    def mv_files():
        long_name = "a_long_file_name_for_the_rename_test.txt"
        ok("write /m1.txt hello")
        ok("mv /m1.txt /m2.txt", {"src": "/m1.txt", "dst": "/m2.txt"})
        fails("cat /m1.txt", "not found")
        ok("cat /m2.txt", {"content": "hello"})
        ok("mv /m2.txt /" + long_name)
        ok("cat /" + long_name, {"content": "hello"})
        ok("mv /" + long_name + " /m3.txt")
        ok("cat /m3.txt", {"content": "hello"})
        ok("mkdir /md")
        ok("mv /m3.txt /md", {"dst": "/md/m3.txt"})
        assert names("/md") == ["m3.txt"], names("/md")
        ok("write /m4.txt other")
        fails("mv /m4.txt /md/m3.txt", "exists")
        ok("cat /md/m3.txt", {"content": "hello"})
        fails("mv /nosuch /m5.txt", "not found", "not_found")
        fails("mv /m4.txt /nodir/m5.txt", "not found")
        fails("mv /m4.txt", "usage", "usage")
        ok("cd /md")
        ok("mv m3.txt ../m6.txt")
        ok("cd /")
        ok("cat /m6.txt", {"content": "hello"})
        ok("rm /m6.txt")
        ok("rm /m4.txt")
        ok("rmdir /md")
        return "rename files, long names, into a directory, relative"
    report.run("mv files", mv_files)

    def mv_dirs():
        ok("mkdir /da")
        ok("mkdir /db")
        ok("mkdir /da/sub")
        ok("write /da/sub/f.txt deep")
        ok("mv /da/sub /db/moved")
        assert names("/da") == [], names("/da")
        assert names("/db/moved") == ["f.txt"], names("/db/moved")
        ok("cat /db/moved/f.txt", {"content": "deep"})
        ok("cd /db/moved")
        ok("cd ..")
        ok("cd /")
        ok("mkdir /db/moved/inner")
        fails("mv /db /db/moved/inner/db", "invalid")
        fails("mv /db /db", "invalid")
        ok("mv /db /dc")
        ok("cat /dc/moved/f.txt", {"content": "deep"})
        ok("mv /dc/moved /dm")
        ok("cat /dm/f.txt", {"content": "deep"})
        for path in ("/dm/inner", "/dm/f.txt", "/dm", "/dc", "/da"):
            ok("rm " + path)
        return "rename and move directories"
    report.run("mv directories", mv_dirs)

    def mv_root():
        fails("mv / /x", "invalid")
        return "root cannot move"
    report.run("mv root", mv_root)

    def umount_errors():
        fails("umount", "usage", "usage")
        fails("umount /nowhere", "not found", "not_found")
        fails("umount /", "busy", "busy")
        return "umount refusals"
    report.run("umount errors", umount_errors)


def util_checks(k, report, machine):
    if machine != "q35-fs":
        return

    def ok(cmd, expect=None):
        doc = k.call(cmd)
        check_doc(doc, True, expect)
        return doc

    def out(cmd, code=0):
        doc = ok(cmd)
        assert doc["exit_code"] == code, (cmd, doc)
        return doc["output"]

    def eq(cmd, want, code=0):
        got = out(cmd, code)
        assert got == want, (cmd, got, want)

    def same(cmd, want):
        got = sorted(out(cmd).split())
        assert got == sorted(want.split()), (cmd, got, want)

    def make_file(path, lines):
        ok("write %s x" % path)
        ok("rm " + path)
        for line in lines:
            ok("echo %s >> %s" % (line, path))

    def grep():
        make_file("/g.txt", ["Apple pie", "banana", "cherry tart",
                             "apple", "a.c", "abc"])
        eq("grep apple /g.txt", "apple\n")
        eq("grep -i apple /g.txt", "Apple pie\napple\n")
        eq("grep -n an /g.txt", "2:banana\n")
        eq("grep -c a /g.txt", "5\n")
        eq("grep -v a /g.txt", "Apple pie\n")
        eq("grep -vc a /g.txt", "1\n")
        eq("grep ^a /g.txt", "apple\na.c\nabc\n")
        eq("grep e$ /g.txt", "Apple pie\napple\n")
        eq("grep ^apple$ /g.txt", "apple\n")
        eq("grep a.c /g.txt", "a.c\nabc\n")
        eq("grep a\\.c /g.txt", "a.c\n")
        eq("grep ^ab*c$ /g.txt", "abc\n")
        eq("grep ^a.*c$ /g.txt", "a.c\nabc\n")
        eq("grep [bc]an /g.txt", "banana\n")
        eq("grep ^[a-c][a-z]* /g.txt", "banana\ncherry tart\napple\na.c\nabc\n")
        eq("grep ^[^a-b] /g.txt", "Apple pie\ncherry tart\n")
        eq("grep -i ^[a]pple /g.txt", "Apple pie\napple\n")
        eq("grep zzz /g.txt", "", 1)
        eq("grep -c zzz /g.txt", "0\n", 1)
        eq("cat /g.txt | grep an", "banana\n")
        assert out("grep -n a /g.txt /g.txt").startswith("/g.txt:2:banana\n")
        assert "unterminated" in out("grep [a /g.txt", 2)
        assert "cannot read" in out("grep a /nosuch", 2)
        assert "usage" in out("grep", 2)
        ok("rm /g.txt")
        return "grep: options, anchors, classes, pipes"
    report.run("grep", grep)

    def sort():
        make_file("/s.txt", ["pear", "10", "apple", "9", "pear", "Zed"])
        eq("sort /s.txt", "10\n9\nZed\napple\npear\npear\n")
        eq("sort -r /s.txt", "pear\npear\napple\nZed\n9\n10\n")
        eq("sort -n /s.txt", "Zed\napple\npear\npear\n9\n10\n")
        eq("sort -nr /s.txt", "10\n9\npear\npear\napple\nZed\n")
        eq("cat /s.txt | sort | head 2", "10\n9\n")
        eq("sort /s.txt /s.txt | wc", "12 50\n")
        ok("write /s1.txt x")
        eq("sort /s1.txt", "x\n")
        assert "cannot read" in out("sort /nosuch", 2)
        assert "usage" in out("sort -x", 2)
        ok("rm /s.txt")
        ok("rm /s1.txt")
        return "sort: -r -n, files and pipes"
    report.run("sort", sort)

    def find():
        ok("mkdir /fa")
        ok("mkdir /fa/sub")
        ok("write /fa/one.txt 1")
        ok("write /fa/two.c 2")
        ok("write /fa/sub/three.txt 3")
        same("find /fa", "/fa\n/fa/one.txt\n/fa/two.c\n/fa/sub\n/fa/sub/three.txt\n")
        same("find /fa -name *.txt", "/fa/one.txt\n/fa/sub/three.txt\n")
        same("find /fa -name t?o.c", "/fa/two.c\n")
        same("find /fa -name sub", "/fa/sub\n")
        same("find /fa -name zz*", "")
        same("find /fa/one.txt", "/fa/one.txt\n")
        ok("cd /fa")
        same("find . -name three*", "./sub/three.txt\n")
        ok("cd /")
        same("find /fa/", "/fa/\n/fa/one.txt\n/fa/two.c\n/fa/sub\n/fa/sub/three.txt\n")
        assert "cannot stat" in out("find /nosuch", 1)
        assert "usage" in out("find", 2)
        return "find: names, globs, relative"
    report.run("find", find)

    def du():
        ok("yes | head 600 > /fa/big.bin")
        ok("yes | head 1500 > /fa/sub/big.bin")
        assert "usage" in out("du a b", 2)
        assert "cannot stat" in out("du /nosuch", 1)
        got = out("du /fa").split("\n")
        assert got[-2] == "5 /fa" and got[-3] == "3 /fa/sub", got
        eq("du -s /fa", "5 /fa\n")
        eq("du /fa/sub/big.bin", "3 /fa/sub/big.bin\n")
        for path in ("/fa/sub/big.bin", "/fa/sub/three.txt", "/fa/sub",
                     "/fa/big.bin", "/fa/one.txt", "/fa/two.c", "/fa"):
            ok("rm " + path)
        return "du: directory totals in KiB"
    report.run("du", du)

    def script():
        ok("sh /sh_ok.txt", {"lines": 3})
        ok("cat /sh_out.txt", {"content": "one\ntwo\n"})
        ok("cat /sh_wc.txt", {"content": "2 8\n"})
        doc = k.call("sh /sh_bad.txt")
        check_doc(doc, False)
        assert "line 2: not found" in doc["error"], doc
        ok("cat /sh_bad_out.txt", {"content": "before\n"})
        doc = k.call("sh /sh_nest.txt")
        check_doc(doc, False)
        assert "line 1:" in doc["error"] and "another script" in doc["error"], doc
        doc = k.call("sh /sh_unknown.txt")
        check_doc(doc, False)
        assert "line 1: no such program" in doc["error"], doc
        for cmd in ("sh", "sh a b"):
            doc = k.call(cmd)
            check_doc(doc, False)
            assert doc["code"] == "usage", doc
        doc = k.call("sh /nosuch.sh")
        check_doc(doc, False)
        assert doc["code"] == "not_found", doc
        for path in ("sh_ok.txt", "sh_bad.txt", "sh_nest.txt", "sh_unknown.txt",
                     "sh_out.txt", "sh_wc.txt", "sh_bad_out.txt"):
            ok("rm /" + path)
        return "sh: comments, stop at the failing line, no nesting"
    report.run("sh", script)

    def profile():
        ok("cat /profile_ran.txt", {"content": "profile-ran\n"})
        assert "cannot open" in out("writefile /etc/profile x", 1)
        ok("write /etc/profile echo changed")
        return "/etc/profile ran at boot and is protected from programs"
    report.run("profile", profile)


def pipe_checks(k, report, machine):
    if machine != "q35-fs":
        return

    def ok(cmd, expect=None):
        doc = k.call(cmd)
        check_doc(doc, True, expect)
        return doc

    def fails(cmd, text):
        doc = k.call(cmd)
        check_doc(doc, False)
        assert text in doc["error"], doc

    def redirect_files():
        ok("write /pp.txt hello")
        ok("run cat /pp.txt > /pp_out.txt", {"exit_code": 0})
        ok("cat /pp_out.txt", {"content": "hello"})
        ok("run cat /pp.txt >> /pp_out.txt")
        ok("cat /pp_out.txt", {"content": "hellohello"})
        ok("run cat /pp.txt > /pp_out.txt")
        ok("cat /pp_out.txt", {"content": "hello"})
        doc = ok("run cat /pp.txt > /pp_out.txt")
        assert doc["output"] == "", doc
        ok("run wc < /pp.txt", {"output": "0 5\n"})
        ok("run wc < /pp.txt > /pp_wc.txt")
        ok("cat /pp_wc.txt", {"content": "0 5\n"})
        fails("run wc < /none", "not found")
        return "run with < > >>"
    report.run("redirect program", redirect_files)

    def redirect_builtin():
        ok("echo hi there > /pp_echo.txt")
        assert "hi there" in ok("cat /pp_echo.txt")["content"]
        ok("ls / > /pp_ls.txt")
        assert "pp.txt" in ok("cat /pp_ls.txt")["content"]
        fails("cat /nosuch > /pp_err.txt", "not found")
        return "built-in text output goes to the file"
    report.run("redirect built-in", redirect_builtin)

    def pipes():
        ok("run cat /pp.txt | run wc", {"exit_code": 0, "output": "0 5\n"})
        ok("run yes | run head 3", {"exit_code": 0, "output": "y\ny\ny\n"})
        ok("run yes abc | run head 2 | run wc", {"output": "2 8\n"})
        ok("run yes | run head 1 > /pp_head.txt")
        ok("cat /pp_head.txt", {"content": "y\n"})
        doc = ok("echo hello | run wc")
        assert doc["output"].split()[1] == "13" or doc["output"].split()[0] == "1", doc
        ok("ls / | run wc")
        deadline = time.time() + 5
        while len(task_ids(k)) > 8:
            assert time.time() < deadline, "pipeline processes left over"
            time.sleep(0.05)
        return "pipes: EOF and EPIPE"
    report.run("pipes", pipes)

    def bare_programs():
        ok("write /pb.txt abc")
        ok("hello", {"name": "KEMOS"})
        ok("run hello", {"exit_code": 0})
        ok("wc < /pb.txt", {"output": "0 3\n"})
        ok("cat /pb.txt | wc", {"output": "1 4\n"})
        ok("ls / | wc", {"exit_code": 0})
        ok("yes | head 2", {"output": "y\ny\n"})
        ok("yes | run head 1", {"output": "y\n"})
        doc = ok("cat /pb.txt")
        assert doc["content"] == "abc" and "exit_code" not in doc, doc
        fails("nosuchprog", "no such program")
        fails("cat /pb.txt | echo", "built in")
        ok("rm /pb.txt")
        return "a name that is not built in runs a program"
    report.run("bare programs", bare_programs)

    def pipe_errors():
        fails("echo a >", "missing file name")
        fails("echo a |", "empty command")
        fails("run cat | echo", "built in")
        fails("run yes | run nosuchprog", "no such program")
        fails("run -b yes | run head", "-b")
        fails("echo a > /x > /y", "duplicate")
        fails("echo a > /x | run wc", "last command")
        fails("run cat < /pp.txt < /pp.txt", "duplicate")
        fails("run cat \"x", "unterminated")
        ok("run cat \"no such file\"", {"output": "cannot open no such file"})
        return "bad pipelines are rejected"
    report.run("pipe errors", pipe_errors)

    def long_lines():
        text = "x" * 3000
        doc = ok("echo " + text)
        assert text in str(doc), doc
        args = " ".join("a%d" % i for i in range(15))
        ok("run cat " + args, {"exit_code": 1})
        doc = k.call_raw("90 echo " + "y" * 4200, 90)
        check_doc(doc, False)
        assert "too long" in doc["error"], doc
        fails("run cat " + " ".join("a" for _ in range(17)), "too many")
        return "4096 byte lines; longer ones are rejected"
    report.run("long lines", long_lines)

    def cleanup():
        for name in ("pp.txt", "pp_out.txt", "pp_wc.txt", "pp_echo.txt",
                     "pp_ls.txt", "pp_head.txt"):
            ok("rm /" + name)
    report.run("pipe cleanup", cleanup)


def shell_checks(k, report, machine):
    if machine != "q35-fs":
        return
    ANSI = re.compile(rb"\x1b\[[0-9;?]*[A-Za-z]")
    trust_lines = [b"kcmd=-13", b"names=-13", b"history_add=-13", b"agent=-13"]

    def untrusted():
        doc = k.call("run trusttest")
        check_doc(doc, True, {"exit_code": 0})
        for line in trust_lines:
            assert line.decode() in doc["output"], doc["output"]
        return "kcmd, names, history_add and starting the agent are refused"
    report.run("shell trust program", untrusted)

    def human(label, fn):
        def run():
            check_doc(k.call("mode human"), True)
            try:
                k.read_until(b"> ")
                return fn()
            finally:
                k.reenter_machine_mode()
        report.run(label, run)

    def line(text, marker=b"\n/> "):
        k.send(text)
        return ANSI.sub(b"", k.read_until(marker))

    def trust_from_shell():
        data = line(b"trusttest\r")
        for want in trust_lines:
            assert want in data, data
        data = line(b"run shellrun install sda sda\r")
        assert b'"code":"refused"' in data, data
        data = line(b"run shellrun svc add a /b\r")
        assert b'"code":"refused"' in data, data
        return "a program started from the shell does not gain its trust"
    human("shell trust from the console", trust_from_shell)

    def completion():
        k.send(b"cwdte\t")
        data = ANSI.sub(b"", k.read_quiet())
        assert b"cwdtest " in data, data
        data = line(b"\r")
        assert b"cwd=/" in data, data
        k.send(b"sleep\t")
        data = ANSI.sub(b"", k.read_quiet())
        assert b"sleep  sleeper" in data, data
        k.send(b"\x15")
        k.read_quiet()
        return "a program name completes and runs; ambiguous names are listed"
    human("shell completion of programs", completion)

    def restart():
        data = line(b"exit\r")
        assert b"shell: exited with code 0, restarting" in data, data
        data = line(b"echo alive\r")
        assert b"alive" in data, data
        data = line(b"ps\r")
        shell_id = int(re.search(rb"id=(\d+) name=ksh", data).group(1))
        data = line(b"run shellrun kill %d\r" % shell_id, b"\n/> ")
        data += k.read_quiet(1)
        assert b"shell: exited with code 137, restarting" in data, data
        data = line(b"echo again\r")
        assert b"again" in data, data
        return "the shell restarts after exit and after being killed"
    human("shell restart", restart)

    def type_ahead():
        k.send(b"sleep 2\r")
        time.sleep(0.5)
        k.send(b"echo typed ahead\r")
        k.read_until(b"\ntyped ahead", timeout=30)
        k.read_until(b"\n/> ")
        return "a line typed while a command runs is executed afterwards"
    human("shell type-ahead", type_ahead)


def console_checks(k, report, machine):
    if machine != "q35-fs":
        return
    UP, DOWN, RIGHT, LEFT = b"\x1b[A", b"\x1b[B", b"\x1b[C", b"\x1b[D"
    HOME, END, DELETE = b"\x1b[H", b"\x1b[F", b"\x1b[3~"

    def ok(cmd):
        doc = k.call(cmd)
        check_doc(doc, True)
        return doc

    def type_line(*keys):
        data = b""
        for part in keys:
            k.send(part)
            data += k.read_quiet()
        return data

    def history():
        return [e["line"] for e in ok("history")["history"]]

    ok("mkdir /cmpl")
    ok("write /cmpl/alpha.txt a")
    ok("write /cmpl/alpine.txt b")
    ok("write /cmpl/beta.txt bee")
    check_doc(k.call("mode human"), True)
    try:
        type_line(b"echo one\r")
        type_line(b"echo two\r")
        type_line(UP, UP, b"\r")
        type_line(UP, UP, DOWN, b"\r")
        type_line(b"echo abcd", LEFT, LEFT, b"X\r")
        type_line(b"echo xabcd", LEFT, LEFT, LEFT, LEFT, DELETE, b"\r")
        type_line(b"echo ab", HOME, END, b"c\r")
        type_line(b"echo abcd", LEFT, b"\b\r")
        type_line(b"echo ab", HOME, RIGHT, RIGHT, RIGHT, RIGHT, RIGHT, b"Z",
                  END, b"Y\r")
        type_line(b"echo junk", b"\x15", b"echo fresh\r")
        type_line(b"ech", b"\t", b"hi\r")
        type_line(b"cat /cmpl/b", b"\t", b"\r")
        type_line(b"cat /cmpl/al", b"\t", b"\r")
        type_line(b"cd /cmpl", b"\t", b"\r")
        type_line(b"cat be", b"\t", b"\r")
        type_line(b"cd ..\r")
        listing = type_line(b"cat /cmpl/al", b"\t", b"\t")
        assert b"alpha.txt" in listing and b"alpine.txt" in listing, listing
        type_line(b"\x15")
        for _ in range(66):
            k.send(b"x" * 64)
            k.read_quiet(0.1)
        too_long = type_line(b"\r")
        assert b"line too long" in too_long, (len(too_long), too_long[-120:])
    finally:
        k.reenter_machine_mode()

    def check_history():
        lines = history()
        want = ["echo one", "echo two", "echo one",
                "echo abXcd", "echo xbcd", "echo abc", "echo abd",
                "echo ZabY", "echo fresh", "echo hi", "cat /cmpl/beta.txt ",
                "cat /cmpl/alp", "cd /cmpl/", "cat beta.txt ", "cd .."]
        assert lines[-len(want) - 1:-1] == want, lines
        return "; ".join(want[:4])
    report.run("console history and editing", check_history)

    def burst():
        check_doc(k.call("mode human"), True)
        try:
            k.send(b"echo " + b"x" * 3000 + b"\r")
            data = k.read_until(b"x\r\n/> ", timeout=60)
        finally:
            k.reenter_machine_mode()
        assert data.count(b"x") == 6000, data.count(b"x")
        return "3000 characters sent at once"
    report.run("console burst input", burst)

    def cleanup():
        for name in ("alpha.txt", "alpine.txt", "beta.txt"):
            ok("rm /cmpl/" + name)
        ok("rm /cmpl")
    report.run("console cleanup", cleanup)


def stack_overflow_check(report):
    def overflow():
        with Kemos("pc") as k:
            check_doc(k.call("fault stack"), True)
            try:
                k.wait_event(lambda e: False, timeout=10)
            except Crash as e:
                assert "kernel stack overflow in task stackfault" in str(e), e
                return "guard page hit reported"
            raise AssertionError("no crash")
    report.run("kernel stack overflow", overflow)


def protocol_checks(k, report, machine):
    def bad_request():
        for line, request_id in [("garbage", None), ("7x ls", None),
                                 ("", None), ("7", 7)]:
            doc = k.call_raw(line, request_id)
            check_doc(doc, False)
            assert doc["code"] == "usage", doc
        doc = k.call_raw("9 " + "x" * 400, 9)
        check_doc(doc, False)
        return str(doc)
    report.run("bad requests", bad_request)

    def events():
        assert k.call("run -b sleeper")["ok"]
        doc = k.call("sleep 2")
        check_doc(doc, True)
        texts = []
        while len(texts) < 3:
            texts.append(k.wait_event(
                lambda e: e["event"] == "log" and "uptime" in e["text"])["text"])
        return "; ".join(texts)
    report.run("async log events", events)

    def stress():
        assert k.call("run -b sleeper")["ok"]
        for _ in range(20):
            doc = k.call("hello")
            check_doc(doc, True)
        return "20 hello with background output"
    report.run("responses intact", stress)

    def clean_channel():
        assert not k.stray, bytes(k.stray)[:80]
    report.run("no text outside frames", clean_channel)

    def back_to_human():
        doc = k.call("mode human")
        check_doc(doc, True)
        k.send(b"echo hi\r")
        data = k.read_until(b"hi\r\n/> ")
        assert b"\x1e" not in data.split(b"hi\r\n/> ")[-1]
        return "human prompt returned"
    report.run("mode human", back_to_human)


def sata_checks(k, report, image):
    size = os.path.getsize(image)

    def find_disk():
        doc = k.call("lsblk")
        check_doc(doc, True)
        names = [d["name"] for d in doc["devices"]
                 if d["name"].startswith("sd") and d["bytes"] == size
                 and "p" not in d["name"]]
        assert len(names) == 1, doc
        return names[0]
    disk = []

    def lsblk():
        disk.append(find_disk())
        return disk[0]
    report.run("lsblk sata disk", lsblk)
    if not disk:
        return
    part = disk[0] + "p1"

    def mounted():
        doc = k.call("mount")
        check_doc(doc, True)
        assert {"device": part, "path": "/"} == {
            key: doc["mounts"][0][key] for key in ("device", "path")}, doc
        doc = k.call("ls /bin")
        check_doc(doc, True)
        return str(doc)
    report.run("root on sata, ls", mounted)

    def write_read():
        check_doc(k.call("write /sata.txt hello sata"), True)
        doc = k.call("cat /sata.txt")
        check_doc(doc, True)
        assert "hello sata" in str(doc), doc
        doc = k.call("dwrite-test %s 100" % disk[0])
        check_doc(doc, True, {"match": True, "restored": True})
        return str(doc)
    report.run("write and read back", write_read)


INSTALL_DISK_MIB = 1100
ESP_FIRST_LBA = 2048
ESP_SECTORS = 512 * 1024 * 2
DATA_FIRST_LBA = ESP_FIRST_LBA + ESP_SECTORS
DATA_SECTORS = (INSTALL_DISK_MIB * 2048 - 34 - DATA_FIRST_LBA) // 2048 * 2048
ESP_TYPE = bytes.fromhex("28732ac11ff8d211ba4b00a0c93ec93b")
DATA_TYPE = bytes.fromhex("a2a0d0ebe5b9334487c068b6b72699c7")


def check_gpt(path, total):
    """Validates both GPT copies; returns the ESP and data partition bytes."""
    with open(path, "rb") as image:
        image.seek(0)
        mbr = image.read(512)
        assert mbr[510:512] == b"\x55\xaa" and mbr[450] == 0xEE, "protective MBR"
        entries = []
        for lba, other, entries_lba in ((1, total - 1, 2),
                                        (total - 1, 1, total - 33)):
            image.seek(lba * 512)
            h = bytearray(image.read(92))
            assert h[:8] == b"EFI PART", "no GPT signature at LBA %d" % lba
            crc, = struct.unpack_from("<I", h, 16)
            struct.pack_into("<I", h, 16, 0)
            assert zlib.crc32(bytes(h)) == crc, "header CRC at LBA %d" % lba
            mine, alt, first, last = struct.unpack_from("<QQQQ", h, 24)
            at, count, size, entries_crc = struct.unpack_from("<QIII", h, 72)
            assert (mine, alt, at) == (lba, other, entries_lba), "header links"
            assert (first, last) == (34, total - 34), "usable range"
            assert (count, size) == (128, 128)
            image.seek(at * 512)
            data = image.read(count * size)
            assert zlib.crc32(data) == entries_crc, "entries CRC at LBA %d" % lba
            entries.append(data)
        assert entries[0] == entries[1], "backup entries differ"
        used = [entries[0][i:i + 128] for i in range(0, 128 * 128, 128)
                if any(entries[0][i:i + 16])]
        assert len(used) == 2, "%d partitions" % len(used)
        parts = []
        for entry, kind, first, sectors in (
                (used[0], ESP_TYPE, ESP_FIRST_LBA, ESP_SECTORS),
                (used[1], DATA_TYPE, DATA_FIRST_LBA, DATA_SECTORS)):
            assert entry[:16] == kind, "wrong partition type"
            got = struct.unpack_from("<QQ", entry, 32)
            assert got == (first, first + sectors - 1), got
            image.seek(first * 512)
            parts.append(image.read(sectors * 512))
        return parts


def fat_file(part, path):
    bps, spc, reserved, nfats = struct.unpack_from("<HBHB", part, 11)
    fat_sectors, = struct.unpack_from("<I", part, 36)
    root, = struct.unpack_from("<I", part, 44)
    fat = part[reserved * bps:(reserved + fat_sectors) * bps]
    data_start = reserved + nfats * fat_sectors
    cluster_bytes = bps * spc

    view = memoryview(part)

    def chain(first):
        out = []
        while first < 0x0FFFFFF8:
            start = (data_start + (first - 2) * spc) * bps
            out.append(view[start:start + cluster_bytes])
            first = struct.unpack_from("<I", fat, first * 4)[0] & 0x0FFFFFFF
        return b"".join(out)

    cluster, size = root, None
    for name in path.strip("/").split("/"):
        found = None
        listing = chain(cluster)
        long_name = ""
        for i in range(0, len(listing), 32):
            e = listing[i:i + 32]
            if e[11] == 0x0F:
                piece = b"".join(e[o:o + n] for o, n in ((1, 10), (14, 12), (28, 4)))
                long_name = piece.decode("utf-16-le").split("\x00")[0] + long_name
                continue
            if not long_name and e[0] not in (0, 0xE5):
                base = e[:8].decode("latin-1").strip()
                ext = e[8:11].decode("latin-1").strip()
                long_name = base + ("." + ext if ext else "")
            if long_name.lower() == name.lower():
                hi, = struct.unpack_from("<H", e, 20)
                lo, = struct.unpack_from("<H", e, 26)
                found = (hi << 16 | lo, struct.unpack_from("<I", e, 28)[0])
            long_name = ""
        assert found, "%s not found" % path
        cluster, size = found
    return chain(cluster)[:size]


def fsck_part(part, path):
    with open(path, "wb") as f:
        f.write(part)
    result = subprocess.run(["fsck.fat", "-n", path], capture_output=True,
                            text=True)
    assert result.returncode == 0, result.stdout + result.stderr
    return result.stdout.strip().split("\n")[-1]


SETUP_CONF = ("keyboard_layout=jp\ntimezone=+09:00\nai_provider=claude\n"
              "ai_model=dummy-model\nai_endpoint=http://10.0.2.2:9999\n"
              "ai_api_key=%s\nai_max_tokens=256\nai_tool_approval=none\n"
              % DUMMY_KEY)


def setup_answers(disk, confirm_disk, final):
    return [(b"Keyboard layout (us/jp): ", "xx"),
            (b"please type one of:", None),
            (b"Keyboard layout (us/jp): ", "jp"),
            (b"Install to which disk? ", "nope"),
            (b"no such disk", None),
            (b"Install to which disk? ", disk),
            (b"confirm: ", confirm_disk)] + final


SETUP_FULL = [
    (b"for example +09:00, -05:00): ", "9"),
    (b"minutes 00, 15, 30 or 45)", None),
    (b"for example +09:00, -05:00): ", "+09:00"),
    (b"AI agent now? (yes/no) ", "yes"),
    (b"openai_compat): ", "claude"),
    (b"Model name: ", "dummy-model"),
    (b"URL): ", "http://10.0.2.2:9999"),
    (b"openai_compat): ", DUMMY_KEY),
    (b"reply: ", "256"),
    (b"none): ", "none"),
    (b"begin: ", "install"),
    (b"Reboot now? (yes/no) ", "no")]


def read_to(k, marker):
    """Console text up to and including marker; later text stays queued."""
    data = k.read_until(marker, timeout=120)
    end = data.index(marker) + len(marker)
    k._buf[:0] = data[end:]
    return data[:end]


def run_dialog(k, answers, tail):
    """Runs setup in human mode; returns all console text up to `tail`.
    An answer of None only waits for the text."""
    check_doc(k.call("mode human"), True)
    k.send(b"setup\r")
    out = b""
    for expect, answer in answers:
        out += read_to(k, expect)
        if answer is not None:
            k.send(answer.encode() + b"\r")
    out += read_to(k, tail)
    k.reenter_machine_mode()
    return out


def install_checks(report):
    tmp = tempfile.TemporaryDirectory()
    blank = os.path.join(tmp.name, "blank.img")
    size = INSTALL_DISK_MIB * 1024 * 1024
    with open(blank, "wb") as f:
        f.truncate(size)
    empty = os.path.join(tmp.name, "empty")
    os.makedirs(empty)
    kernel = os.path.join(ROOT, "kernel.elf")
    padded = os.path.join(tmp.name, "kernel-new.elf")
    with open(kernel, "rb") as f, open(padded, "wb") as g:
        g.write(f.read() + bytes(4099))

    def live_image(name, kernel_path):
        path = os.path.join(tmp.name, name)
        subprocess.run([sys.executable,
                        os.path.join(ROOT, "scripts", "make_disk.py"), path,
                        "--size-mib", "48", "--bin-dir", empty, "--live",
                        "--file", "EFI/BOOT/BOOTX64.EFI="
                        + os.path.join(ROOT, "Loader.efi"),
                        "--file", "kernel.elf=" + kernel_path,
                        "--file", "sdk.tar=" + SDK_TAR],
                       check=True, capture_output=True)
        return path
    live = live_image("live.img", kernel)
    live_new = live_image("live-new.img", padded)
    esp_file = os.path.join(tmp.name, "esp.part")
    data_file = os.path.join(tmp.name, "data.part")
    disk = []

    def guarded(label, fn):
        try:
            report.run(label, fn)
        except (StartError, KemosError) as e:
            report.failed += 1
            print("FAIL %s: %s" % (label, e))

    def host_check(conf):
        def check():
            esp, data = check_gpt(blank, size // 512)
            fsck = fsck_part(esp, esp_file) + " | " + fsck_part(data, data_file)
            for path, built in (("kernel.elf", "kernel.elf"),
                                ("EFI/BOOT/BOOTX64.EFI", "Loader.efi"),
                                ("sdk.tar", "build/sdk.tar")):
                with open(os.path.join(ROOT, built), "rb") as f:
                    assert fat_file(esp, path) == f.read(), path + " differs"
            if conf is None:
                try:
                    fat_file(esp, "etc/kemos.conf")
                except AssertionError:
                    pass
                else:
                    raise AssertionError("install wrote a config file")
            else:
                assert fat_file(esp, "etc/kemos.conf") == conf.encode()
            return fsck
        return check

    def plain_install():
        with Kemos("q35-sata", blank, timeout=60, boot_image=live) as k:
            doc = k.call("hello")
            check_doc(doc, True, {"live": True})
            doc = k.call("lsblk")
            check_doc(doc, True)
            names = [d["name"] for d in doc["devices"]
                     if d["bytes"] == size and d["name"].startswith("sd")]
            assert len(names) == 1, doc
            assert all(d.get("model") for d in doc["devices"]
                       if d["name"] in names), doc
            disk.append(names[0])
            name = names[0]
            for cmd in ("install", "install " + name,
                        "install %s %sx" % (name, name),
                        "install %s %s extra" % (name, name), "upgrade",
                        "upgrade a b", "setup now"):
                doc = k.call(cmd)
                check_doc(doc, False)
                assert doc["code"] == "usage", (cmd, doc)
            for cmd in ("install nope nope", "upgrade nope",
                        "install %sp1 %sp1" % (name, name)):
                doc = k.call(cmd)
                check_doc(doc, False)
                assert doc["code"] == "no_device", doc
            doc = k.call("upgrade " + name)
            check_doc(doc, False)
            assert doc["code"] == "not_found", doc
            doc = k.call("setup")
            check_doc(doc, False)
            assert doc["code"] == "refused", doc
            doc = k.call("install %s %s" % (name, name), timeout=120)
            check_doc(doc, True, {"disk": name, "partition": name + "p1",
                                  "esp_lba": ESP_FIRST_LBA,
                                  "esp_sectors": ESP_SECTORS,
                                  "data_partition": name + "p2",
                                  "data_lba": DATA_FIRST_LBA,
                                  "data_sectors": DATA_SECTORS,
                                  "verified": True})
            assert doc["files"] >= 3, doc
            sizes = {d["name"]: d["sector_count"]
                     for d in k.call("lsblk")["devices"]}
            assert sizes[name + "p1"] == ESP_SECTORS, sizes
            assert sizes[name + "p2"] == DATA_SECTORS, sizes
            return str(doc)
    guarded("install: usage, refusals, run", plain_install)
    if not disk:
        return
    name = disk[0]
    guarded("install: GPT, fsck, file bytes", lambda: host_check(None)())

    def cancelled_setup():
        with Kemos("q35-sata", blank, timeout=60, boot_image=live) as k:
            out = run_dialog(k, setup_answers(name, "other", []),
                             b"setup cancelled, nothing was changed")
            assert b"EVERYTHING on %s will be erased" % name.encode() in out, out
            doc = k.call("lsblk")
            assert any(d["name"] == name + "p1" for d in doc["devices"]), doc
            return "cancelled"
    guarded("setup: wrong confirmation changes nothing", cancelled_setup)
    guarded("setup: still the plain install", lambda: host_check(None)())

    def full_setup():
        with Kemos("q35-sata", blank, timeout=60, boot_image=live) as k:
            out = run_dialog(k, setup_answers(name, name, SETUP_FULL),
                             b"\n/> ")
            assert DUMMY_KEY.encode() not in out, "API key echoed"
            assert b"KEMOS is installed on " + name.encode() in out, out
            assert b"AI agent:   configured" in out, out
            return "installed"
    guarded("setup: scripted answers", full_setup)
    guarded("setup: GPT, fsck, config", lambda: host_check(SETUP_CONF)())

    def boot_alone():
        with Kemos("q35", timeout=60, boot_image=blank) as k:
            hello = k.call("hello")
            check_doc(hello, True, {"live": False})
            doc = k.call("mount")
            check_doc(doc, True)
            assert [(m["device"], m["path"]) for m in doc["mounts"]] == \
                [(name + "p1", "/"), (name + "p2", "/data")], doc
            doc = k.call("run /bin/hello")
            check_doc(doc, True, {"output": "hello from pid"})
            check_doc(k.call("write /data/marker.txt keep me"), True)
            check_doc(k.call("write /tcc_main.c int main(void){return 7;}"), True)
            check_doc(k.call("run /bin/tcc -o /tcc_main.elf /tcc_main.c"), True,
                      {"exit_code": 0, "output": ""})
            check_doc(k.call("run /tcc_main.elf"), True, {"exit_code": 7})
            doc = k.call("ls /data")
            check_doc(doc, True)
            assert [e["name"] for e in doc["entries"]] == ["marker.txt"], doc
            doc = k.call("mv /data/marker.txt /marker.txt")
            check_doc(doc, False)
            assert "between volumes" in doc["error"], doc
            check_doc(k.call("cd /data"), True)
            doc = k.call("umount /data")
            check_doc(doc, False)
            assert doc["code"] == "busy", doc
            check_doc(k.call("cd /"), True)
            check_doc(k.call("umount /data"), True, {"path": "/data"})
            doc = k.call("mount")
            assert [m["path"] for m in doc["mounts"]] == ["/"], doc
            check_doc(k.call("mount %sp2 /data" % name), True)
            check_doc(k.call("cat /data/marker.txt"), True,
                      {"content": "keep me"})
            return hello["name"]
    guarded("install: boot from installed disk, /data mounted", boot_alone)

    def upgrade():
        with Kemos("q35-sata", blank, timeout=60, boot_image=live_new) as k:
            doc = k.call("upgrade " + name, timeout=120)
            check_doc(doc, True, {"disk": name, "partition": name + "p1",
                                  "verified": True})
            doc = k.call("mount")
            check_doc(doc, True)
            assert sorted(m["path"] for m in doc["mounts"]) == [
                "/", "/mnt/%sp1" % name, "/mnt/%sp2" % name], doc
            return str(doc)
    guarded("upgrade: run", upgrade)

    def upgraded_disk():
        esp, data = check_gpt(blank, size // 512)
        fsck = fsck_part(esp, esp_file) + " | " + fsck_part(data, data_file)
        with open(padded, "rb") as f:
            assert fat_file(esp, "kernel.elf") == f.read(), "kernel not replaced"
        assert fat_file(esp, "etc/kemos.conf") == SETUP_CONF.encode(), "config changed"
        assert fat_file(data, "marker.txt") == b"keep me", "data changed"
        return fsck
    guarded("upgrade: kernel replaced, config and data kept, fsck", upgraded_disk)

    def boot_upgraded():
        with Kemos("q35", timeout=60, boot_image=blank) as k:
            check_doc(k.call("hello"), True, {"live": False})
            check_doc(k.call("cat /data/marker.txt"), True,
                      {"content": "keep me"})
            check_doc(k.call("run /bin/hello"), True, {"output": "hello from pid"})
            return "ok"
    guarded("upgrade: boot again", boot_upgraded)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--internet", action="store_true",
                    help="also run cases that need host internet access")
    ap.add_argument("-m", "--machine", default="pc", choices=MACHINES,
                    help="machine preset")
    args = ap.parse_args()
    report = Report()
    tmp = tempfile.TemporaryDirectory()
    image = os.path.join(tmp.name, "disk.img")
    disk_image = None
    web = mock_web.make_server()
    web_tls = mock_web.make_server(tls_dir=tmp.name)
    mocks = AgentMocks(tmp.name, web_tls.server_address[1])
    for server in (web, web_tls):
        threading.Thread(target=server.serve_forever, daemon=True).start()
    if args.machine == "q35-sata":
        make_disk(image, [])
        try:
            with Kemos(args.machine, image) as k:
                sata_checks(k, report, image)
        except (StartError, KemosError) as e:
            sys.exit("error: %s" % e)
        report.failed += not fsck_ok(image)
        install_checks(report)
        sys.exit(1 if report.failed else 0)
    if args.machine == "q35-fs":
        big = os.path.join(tmp.name, "edit_big.txt")
        with open(big, "w") as f:
            f.writelines("line %d\n" % i for i in range(1, EDIT_BIG_LINES + 1))
        mocks.files.append(("edit_big.txt", big))
        for name, text in (("jp_edit.txt", JP_EDIT_FIRST + "\nabc\n"),
                           ("jp_more.txt", "あ" * JP_MORE_CHARS + "\n終わり\n"),
                           ("ホスト.txt", "ホストの内容\n")):
            path = os.path.join(tmp.name, "host_" + name.encode().hex())
            with open(path, "w", encoding="utf-8") as f:
                f.write(text)
            mocks.files.append((name, path))
        mocks.files += script_files(tmp.name)
        make_disk(image, agent_conf("claude", mocks.port("claude")), mocks.files)
        disk_image = image
    try:
        with Kemos(args.machine, disk_image) as k:
            edition = k.call("hello")["edition"]
            report.run("edition " + edition, lambda: None)
            cases = [(c + ({},))[:3]
                     for c in CASES + (GUI_CASES if edition == "desktop" else [])
                     if args.internet or c[1] is not INTERNET]
            for cmd, want, expect in cases:
                if want is RUN_FS and args.machine != "q35-fs":
                    expect = {}
                report.run(cmd, case_runner(k, cmd,
                                            expected_ok(want, args.machine),
                                            expect))
            if args.internet:
                https_checks(k, report)
            agent_checks(k, report, args.machine, mocks)
            boundary_checks(k, report, args.machine, mocks)
            if args.machine == "q35-fs":
                tcc_checks(k, report)
                fetch_checks(k, report)
            socket_checks(k, report, web.server_address[1],
                          web_tls.server_address[1])
            leak_checks(k, report)
            meta_check(k, report)
            sse_check(k, report)
            term_checks(k, report)
            scrollback_checks(k, report)
            if args.machine == "q35-fs":
                edit_checks(k, report)
                output_checks(k, report)
                io_checks(k, report)
            cwd_checks(k, report, args.machine)
            fsops_checks(k, report, args.machine)
            util_checks(k, report, args.machine)
            pipe_checks(k, report, args.machine)
            console_checks(k, report, args.machine)
            shell_checks(k, report, args.machine)
            utf8_checks(k, report, args.machine)
            kill_checks(k, report, args.machine)
            udrv_checks(k, report, args.machine)
            svc_checks(k, report, args.machine)
            protocol_checks(k, report, args.machine)
    except (StartError, KemosError) as e:
        sys.exit("error: %s" % e)
    if args.machine == "q35-fs":
        if args.internet:
            agent_internet_checks(report)
        svc_persistence(report)
        unic_checks(report)
        locale_checks(report)
    if args.machine in ("pc", "q35-full"):
        keypad_checks(report, args.machine)
        if args.machine == "q35-full":
            usb_storage_checks(report)
        power_checks(report, args.machine)
    mocks.shutdown()
    if args.machine in ("pc", "q35-fs"):
        ime_checks(report, args.machine)
    if args.machine == "pc":
        resolution_checks(report)
        stack_overflow_check(report)
    if args.machine == "q35-fs":
        report.failed += not fsck_ok(image)
        report.run("fat utf-8 names on host", lambda: host_name_check(image))
    sys.exit(1 if report.failed else 0)


if __name__ == "__main__":
    main()
