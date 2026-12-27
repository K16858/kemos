#!/bin/sh
# usage: make_release.sh DISK_IMG ESP_IMG USER_BUILD OUT_DIR VERSION DEST=SRC ...
#
# DEST=SRC lists what the ISO's EFI system partition holds besides /bin and the
# live marker.
set -eu
disk=$1
esp=$2
user_build=$3
out=$4
name=kemos-$5
shift 5

# El Torito counts at most 65535 sectors, so the ESP stays under 32 MiB.
truncate -s 31744K "$esp"
mkfs.fat -F 16 -n KEMOSLIVE "$esp" >/dev/null
mmd -i "$esp" ::EFI ::EFI/BOOT ::bin ::LICENSES
for f in "$@"; do
    mcopy -i "$esp" "${f#*=}" "::${f%%=*}"
done
for f in "$user_build"/*.elf; do
    mcopy -i "$esp" "$f" "::bin/$(basename "$f" .elf)"
done
echo 'KEMOS live media' | mcopy -i "$esp" - ::kemos-live

mkdir -p "$out"
xorriso -as mkisofs -quiet -V KEMOS -J -r -o "$out/$name.iso" \
    -append_partition 2 0xef "$esp" -appended_part_as_gpt \
    -e --interval:appended_partition_2:all:: -no-emul-boot -partition_offset 16 \
    -graft-points "$@"
xz -9 -c "$disk" >"$out/$name.img.xz"
cd "$out"
sha256sum "$name.img.xz" "$name.iso" >SHA256SUMS
