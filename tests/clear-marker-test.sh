#!/bin/sh
# The marker tool clears a marker on a validated card, and on a boot-prefix
# image that has only its boot partition and root A, but on no other card.
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/bin" "$work/boot"
for tool in mount umount sync; do printf '#!/bin/sh\nexit 0\n' >"$work/bin/$tool"; chmod +x "$work/bin/$tool"; done
cat >"$work/storage.sh" <<EOT
onekvm_storage_select() {
    loader=$work/disk
}
onekvm_storage_validate() { [ "\${TEST_VALID:-0}" = 1 ]; }
onekvm_storage_validate_boot_prefix() {
    echo checked >> '$work/prefix-calls'
    [ "\${TEST_PREFIX:-0}" = 1 ]
}
EOT
sed -e "s|/usr/lib/onekvm/storage-layout.sh|$work/storage.sh|" \
    -e "s|/run/onekvm-recovery-boot|$work/boot|" \
    -e 's|\[ -b "\$loader" \]|[ -e "$loader" ]|' \
    "$root/initramfs/onekvm-recovery-clear-marker" >"$work/clear-marker"
touch "$work/disk"
run() {
    mkdir -p "$work/boot"
    printf 'x\n' >"$work/boot/boot_retry_time.txt"
    PATH=$work/bin:$PATH sh "$work/clear-marker" --boot-retry 2>/dev/null
}
cleared() { [ ! -e "$work/boot/boot_retry_time.txt" ]; }
fail() { echo "clear-marker test failed: $1" >&2; exit 1; }
refused() { if run; then fail "$1 accepted"; fi; if cleared; then fail "$1 cleared"; fi; }
TEST_VALID=1 run || fail "validated card refused"
cleared || fail "validated card kept the marker"
[ ! -e "$work/prefix-calls" ] || fail "checked the prefix on a validated card"
# The shared storage validator tests the actual partition data and root header.
TEST_PREFIX=1 run || fail "boot-prefix image refused"
cleared || fail "boot-prefix image kept the marker"
refused "a layout rejected by both validators"
[ "$(wc -l <"$work/prefix-calls")" = 2 ] || fail "wrong number of boot-prefix checks"
echo "clear-marker tests passed"
