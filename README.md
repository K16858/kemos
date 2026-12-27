<p align="center">
  <img src="assets/kemos-logo.svg" alt="KEMOS" width="480">
</p>

KEMOS is a small hobby operating system for x86_64 UEFI machines. It is a command-line OS meant to run on real laptops, and it is built to be easy for AI agents to drive: every command can answer in JSON over the serial port.

## Features

- UEFI boot loader and a C++17 kernel with preemptive multitasking and user programs (ELF, libc, TinyCC on board)
- Full-screen console with UTF-8, Japanese text (Unifont), scrollback, `edit`, `more` and a user-space shell `ksh` with pipes and redirects
- Japanese input: romaji to kana with SKK-style kana-kanji conversion
- PS/2 and USB keyboards with US and JIS layouts, I2C HID touchpads
- Storage: AHCI SATA, NVMe and USB mass storage with FAT32
- Network: Intel e1000 and Realtek RTL8168, with DHCP, DNS, TCP, HTTP and HTTPS (BearSSL)
- Installer (`setup`) and in-place `upgrade`
- Machine protocol: structured JSON replies over the serial port

## Install

Download the files from [Releases](https://github.com/K16858/kemos/releases) and check them with `sha256sum -c SHA256SUMS`.

Requirements:

- An x86_64 UEFI machine with **Secure Boot disabled**
- A SATA (AHCI) or NVMe disk of at least 1 GiB to install to

Boot media:

- **USB stick:** write `kemos-<version>.img.xz` with balenaEtcher, Rufus (DD mode), or
  `xz -dc kemos-<version>.img.xz | sudo dd of=/dev/sdX bs=4M conv=fsync`. This erases the stick.
- **Virtual machine:** enable EFI and attach `kemos-<version>.iso` as a CD. A CD session mounts no file system and is meant for installing. Use a SATA or NVMe disk, not IDE.

At the prompt, type `setup` and follow the steps (keyboard layout, target disk, time zone). **The selected disk is erased completely.** When it finishes, remove the media and reboot.

## Usage

- `help` lists the commands; `help <command>` shows one command's usage.
- Files: `ls`, `cd`, `cat`, `cp`, `mv`, `rm`, `mkdir`, `edit`, `grep`, `find`, `du`, `df`
- Network: `ifconfig`, `ping`, `resolve`, `http`, `fetch`, `nettest`
- System: `ps`, `kill`, `date`, `ntp`, `kbd`, `lsblk`, `lspci`, `usb`, `reboot`, `shutdown`
- Settings live in `/etc/kemos.conf` (`keyboard_layout`, `timezone`, `nic_driver`, ...). Commands in `/etc/profile` run at boot.

Japanese input:

- Toggle with the Hankaku/Zenkaku key or Ctrl+Space. `あ` or `ア` appears at the top right while it is on.
- Type romaji for kana (`nn` for ん). `q` switches between hiragana and katakana.
- Start a word with a capital letter and press Space to convert (`Nihongo` → 日本語). Mark okurigana with a capital letter too (`KaKu` → 書く).
- Space shows the next candidate and `x` the previous one. Enter commits; Esc or Ctrl+G cancels.

## Build

KEMOS builds on Linux (Ubuntu 24.04 is tested) with clang/lld 14, nasm, EDK2 (edk2-stable202208) and the MikanOS build headers. `scripts/ci_setup.sh` shows the full setup.

```sh
make            # loader and kernel
make disk       # disk.img
make run        # boot disk.img in QEMU
make test-all   # JSON test suite on several QEMU machines
make release    # release/ (img.xz, iso, SHA256SUMS)
```

## License

KEMOS is released under the [MIT License](LICENSE). Parts of the loader and kernel are derived from [MikanOS](https://github.com/uchan-nos/mikanos) (Apache License 2.0). Bundled third-party components and their licenses are listed in [THIRD_PARTY_NOTICES.txt](THIRD_PARTY_NOTICES.txt).
