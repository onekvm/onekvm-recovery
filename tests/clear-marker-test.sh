#!/bin/sh
# The marker tool clears a marker on a validated card, and on a boot-prefix
# image that has only its boot partition and root A, but on no other card.
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/bin" "$work/boot" "$work/sys/mmcblk1p1"
for tool in mount umount sync; do printf '#!/bin/sh\nexit 0\n' >"$work/bin/$tool"; chmod +x "$work/bin/$tool"; done
cat >"$work/storage.sh" <<EOT
onekvm_storage_select() {
    disk=$work/disk; disk_name=mmcblk1; loader=$work/disk
    loader_start=32768; loader_size=262144; storage_disk_id=\${TEST_ID-4b504b4f}
}
onekvm_storage_validate() { [ "\${TEST_VALID:-0}" = 1 ]; }
EOT
sed -e "s|/usr/lib/onekvm/storage-layout.sh|$work/storage.sh|" \
    -e "s|/run/onekvm-recovery-boot|$work/boot|" \
    -e 's|\[ -b "\$loader" \]|[ -e "$loader" ]|' \
    "$root/initramfs/onekvm-recovery-clear-marker" >"$work/clear-marker"
# MBR disk ID bytes 4b 50 4b 4f at offset 440.
python3 -c 'import sys; d=bytearray(512); d[440:444]=bytes.fromhex("4b504b4f"); open(sys.argv[1],"wb").write(d)' "$work/disk"
run() {
    mkdir -p "$work/boot"
    printf 'x\n' >"$work/boot/boot_retry_time.txt"
    PATH=$work/bin:$PATH ONEKVM_STORAGE_SYSFS=$work/sys sh "$work/clear-marker" --boot-retry 2>/dev/null
}
cleared() { [ ! -e "$work/boot/boot_retry_time.txt" ]; }
fail() { echo "clear-marker test failed: $1" >&2; exit 1; }
refused() { if run; then fail "$1 accepted"; fi; if cleared; then fail "$1 cleared"; fi; }
p1() { printf '%s\n' "$1" >"$work/sys/mmcblk1p1/start"; printf '%s\n' "$2" >"$work/sys/mmcblk1p1/size"; }

p1 32768 262144
TEST_VALID=1 run || fail "validated card refused"
cleared || fail "validated card kept the marker"
# Boot-prefix image written from Recovery: p1 in place, layout not complete.
run || fail "boot-prefix image refused"
cleared || fail "boot-prefix image kept the marker"
# Another disk ID, a medium without one, or a moved boot partition: refused.
TEST_ID=47564b4f refused "another disk ID"
TEST_ID= refused "a medium without a disk ID"
p1 2048 262144
refused "a moved boot partition"
echo "clear-marker tests passed"
