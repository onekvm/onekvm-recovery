#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
test_dir=$(mktemp -d)
trap 'rm -rf "$test_dir"' EXIT
sed "s|/usr/sbin/onekvm-recovery-sha256|$root/onekvm-recovery-sha256|g" \
    "$root/initramfs/onekvm-recovery-install-fwup" >"$test_dir/install"
ONEKVM_RECOVERY_LIBRARY_ONLY=1 . "$test_dir/install"

bundle=$test_dir/onekvm-nanokvm-go-sd.img
python3 - "$bundle" <<'PY'
import struct
import sys

boot_start, boot_size, root_start, root_size = 2048, 262144, 264192, 128
mbr = bytearray(512)
mbr[440:444] = bytes.fromhex('47564b4f')
mbr[450] = 0x0c
mbr[466] = 0x83
struct.pack_into('<II', mbr, 454, boot_start, boot_size)
struct.pack_into('<II', mbr, 470, root_start, root_size)
mbr[510:512] = b'\x55\xaa'
with open(sys.argv[1], 'wb') as image:
    image.write(mbr)
    image.seek(512 * root_start)
    image.write(struct.pack('<4s36xQ', b'hsqs', 512 * root_size))
    image.write(b'Go root contents')
    size = 512 * (root_start + root_size)
    image.seek(size)
    trailer = bytearray(512)
    machine = b'onekvm-nanokvm-go'
    trailer[:16] = b'ONEKVM-IMG-META\0'
    struct.pack_into('<HHBBHQ', trailer, 16, 1, 480, 4, 1, 0, size)
    struct.pack_into('<H', trailer, 164, len(machine))
    trailer[168:168 + len(machine)] = machine
    image.write(trailer)
PY

image_stage=$root/onekvm-recovery-image
bytes=$(stat -c %s "$bundle")
"$image_stage" stage 262144 "$bytes" <"$bundle" >"$test_dir/staged.img"
cmp "$bundle" "$test_dir/staged.img"
[ "$(stat -c %b "$test_dir/staged.img")" -le 512 ]
if "$image_stage" stage 262144 "$((bytes - 1))" <"$bundle" >"$test_dir/too-large" 2>/dev/null; then
    echo 'too-large sparse image was staged' >&2; exit 1
fi

publisher=$test_dir/publisher
cat >"$publisher" <<'SH'
#!/bin/sh
set -eu
[ "$1:$3" = verify:nanokvm-go-sd ]
stat -c %s "$2"
SH
storage_backend=$test_dir/bootchooser
cat >"$storage_backend" <<'SH'
#!/bin/sh
set -eu
[ -d "$ONEKVM_BOOT_DIR" ]
printf '%s\n' "$*" >>"$TEST_CHOOSER_LOG"
SH
chmod +x "$publisher" "$storage_backend"
export TEST_CHOOSER_LOG=$test_dir/bootchooser.log

storage_media=go-sd
storage_compatible='OneKVM NanoKVM Go'
storage_slot=A
root_slot_bytes=134217728
loader=/dev/test-boot
boot=$test_dir/boot
img_fat=$test_dir/boot-in-image
root_device=$test_dir/root-b
progress=$test_dir/progress
target=B
lower=b
mkdir -p "$boot/onekvm" "$img_fat"
printf 'Go FIT from image\n' >"$img_fat/boot-a.itb"

mount() {
    case "$*" in
        "-t vfat -o loop,ro,offset=1048576,sizelimit=134217728 $bundle $img_fat") ;;
        "-t vfat -o rw $loader $boot") ;;
        *) echo "unexpected mount: $*" >&2; return 1 ;;
    esac
}
umount() { [ "$1" = "$boot" ]; }
blockdev() { [ "$1:$2" = "--getsize64:$root_device" ] && echo "$root_slot_bytes"; }
sync() { :; }

prepare_boot() {
    printf 'running FIT\n' >"$boot/boot-a.itb"
    printf 'boot firmware\n' >"$boot/boot.bin"
    touch "$boot/boot_retry_time.txt" "$boot/onekvm/install-b" "$boot/kernel-b.img" "$boot/dtb-b.img"
    truncate -s 0 "$root_device" "$TEST_CHOOSER_LOG"
}
check_boot() {
    cmp "$1" "$boot/boot-b.itb"
    [ "$(cat "$boot/boot-a.itb")" = 'running FIT' ]
    [ "$(cat "$boot/boot.bin")" = 'boot firmware' ]
    for removed in boot_retry_time.txt onekvm/install-b kernel-b.img dtb-b.img; do
        [ ! -e "$boot/$removed" ]
    done
    [ "$(cat "$TEST_CHOOSER_LOG")" = "$(printf 'set-state B bad\nset-primary B')" ]
}

prepare_boot
kind=$(onekvm_detect_bundle "$bundle")
[ "$kind" = image ]
preflight_image
install_image
check_boot "$img_fat/boot-a.itb"
[ "$(stat -c %s "$root_device")" = 65536 ]

# V2 protects 16 data blocks with one tree block and two parity blocks.
# Read back the full payload and reject a truncated image before slot changes.
python3 - "$bundle" <<'PYTEST'
import struct, sys
with open(sys.argv[1], "r+b") as image:
    image.seek(-512, 2)
    trailer = bytearray(image.read(512))
    image.seek(-512, 2)
    image.write(b'V' * (3 * 4096))
    struct.pack_into('<H', trailer, 16, 2)
    struct.pack_into('<Q', trailer, 24, image.tell())
    image.write(trailer)
    image.seek(474)
    image.write(struct.pack('<I', 19 * 8))
PYTEST
prepare_boot
preflight_image
install_image
check_boot "$img_fat/boot-a.itb"
[ "$(stat -c %s "$root_device")" = 77824 ]
[ "$(tail -c 4 "$root_device")" = VVVV ]
printf '\200' | dd of="$bundle" bs=1 seek=474 conv=notrunc 2>/dev/null
if (preflight_image); then echo 'accepted short root partition' >&2; exit 1; fi

prepare_boot
kind=fwup
extract=$test_dir/extract
fwroot=$test_dir
bundle_mount=$fwroot/verified/bundle
mkdir -p "$bundle_mount/onekvm-go-boot"
printf 'Go FIT from bundle\n' >"$bundle_mount/onekvm-go-boot/boot.itb"
printf '[update]\ncompatible=%s\n[image.rootfs]\nfilename=rootfs.img\n' "$storage_compatible" \
    >"$bundle_mount/manifest.raucm"
dd if="$bundle" of="$bundle_mount/rootfs.img" bs=512 skip=264192 count=128 status=none
rauc() { [ "$*" = "-C keyring:path=/usr/lib/rauc/ca.cert.pem -C keyring:use-bundle-signing-time=true --mount=$fwroot/verified mount $bundle" ]; }
install_fwup
check_boot "$bundle_mount/onekvm-go-boot/boot.itb"
cmp "$bundle_mount/rootfs.img" "$root_device"

echo 'Go image and bundle install to the inactive slot passed'
