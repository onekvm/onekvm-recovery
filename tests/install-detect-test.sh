#!/bin/sh
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
install=$root/initramfs/onekvm-recovery-install-fwup
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

expect_kind() {
    kind=$("$install" --detect "$work/$1")
    [ "$kind" = "$2" ] || { echo "$1: expected $2, got $kind" >&2; exit 1; }
}

printf 'hsqs' >"$work/update.fwup"
expect_kind update.fwup fwup

python3 - "$work" <<'PY'
from pathlib import Path
import sys

directory = Path(sys.argv[1])
for name, disk_id in [("installer.img", "4d564b4f"), ("pro-sd.img", "50564b4f"),
                      ("onekvm-nanokvm-go-sd.img", "47564b4f"), ("picokvm.img", "4b504b4f")]:
    data = bytearray(512)
    data[440:444] = bytes.fromhex(disk_id)
    data[510:512] = b"\x55\xaa"
    (directory / name).write_bytes(data)
PY
for image in installer.img pro-sd.img onekvm-nanokvm-go-sd.img picokvm.img; do
    expect_kind "$image" image
done
cp "$work/onekvm-nanokvm-go-sd.img" "$work/invalid-mbr.img"
truncate -s 510 "$work/invalid-mbr.img"
if "$install" --detect "$work/invalid-mbr.img" >/dev/null 2>&1; then
    echo "Go disk ID without the MBR signature was accepted" >&2; exit 1
fi

# metadata.img: Pro eMMC (profile 3, media 2); picokvm-meta.img: PicoKVM SD
# (profile 5, media 1).
python3 - "$work" <<'PY'
import hashlib
import struct
import sys

def write(path, profile, media, machine):
    payload = b'payload for trailer verification' * 32
    metadata = bytearray(480)
    metadata[:16] = b'ONEKVM-IMG-META\0'
    struct.pack_into('<HHBBHQHH', metadata, 16, 1, 480, profile, media, 0,
                     len(payload), 96, 0)
    metadata[36:68] = hashlib.sha256(payload).digest()
    metadata[68:68 + len('test-build')] = b'test-build'
    struct.pack_into('<HH', metadata, 164, len(machine), 0)
    metadata[168:168 + len(machine)] = machine
    body = payload + metadata
    open(path, 'wb').write(body + hashlib.sha256(body).digest())

write(sys.argv[1] + '/metadata.img', 3, 2, b'onekvm-nanokvm-pro')
write(sys.argv[1] + '/picokvm-meta.img', 5, 1, b'onekvm-picokvm')
PY
ONEKVM_RECOVERY_LIBRARY_ONLY=1 . "$install"
[ "$(onekvm_verity_bytes 68263640)" = 69361664 ]
[ "$(onekvm_verity_bytes 101797888)" = 103428096 ]
size=$(stat -c %s "$work/metadata.img")
cp "$work/metadata.img" "$work/v2.img"
printf '\002' | dd of="$work/v2.img" bs=1 seek=$((size - 512 + 16)) conv=notrunc 2>/dev/null
onekvm_validate_image_metadata "$work/v2.img" pro-emmc "$size"
[ "$image_version" = 2 ]
onekvm_validate_image_metadata "$work/metadata.img" pro-emmc "$size"
if onekvm_validate_image_metadata "$work/metadata.img" pro-sd "$size" 2>/dev/null; then
    echo "metadata accepted for wrong storage" >&2
    exit 1
fi
size=$(stat -c %s "$work/picokvm-meta.img")
onekvm_validate_image_metadata "$work/picokvm-meta.img" picokvm-sd "$size"
for media in pro-sd nanokvm; do
    if onekvm_validate_image_metadata "$work/picokvm-meta.img" "$media" "$size" 2>/dev/null; then
        echo "PicoKVM metadata accepted for $media" >&2
        exit 1
    fi
done
if onekvm_validate_image_metadata "$work/metadata.img" picokvm-sd "$(stat -c %s "$work/metadata.img")" 2>/dev/null; then
    echo "Pro metadata accepted for PicoKVM" >&2
    exit 1
fi
if "$root/onekvm-recovery-image" verify "$work/metadata.img" pro-emmc /dev/null 2>/dev/null; then
    echo "unsigned image accepted" >&2; exit 1
fi

# NanoKVM Go SD images carry profile 4 of the shared image builder.
python3 - "$work/go.img" <<'PY'
import hashlib
import struct
import sys

payload = b'go payload' * 64
metadata = bytearray(480)
metadata[:16] = b'ONEKVM-IMG-META\0'
struct.pack_into('<HHBBHQHH', metadata, 16, 1, 480, 4, 1, 0, len(payload), 96, 0)
metadata[36:68] = hashlib.sha256(payload).digest()
machine = b'onekvm-nanokvm-go'
struct.pack_into('<HH', metadata, 164, len(machine), 0)
metadata[168:168 + len(machine)] = machine
body = payload + metadata
open(sys.argv[1], 'wb').write(body + hashlib.sha256(body).digest())
PY
size=$(stat -c %s "$work/go.img")
onekvm_validate_image_metadata "$work/go.img" go-sd "$size"
if onekvm_validate_image_metadata "$work/go.img" pro-sd "$size" 2>/dev/null; then
    echo "NanoKVM Go metadata accepted for NanoKVM Pro SD" >&2
    exit 1
fi

printf 'nope' >"$work/junk"
if "$install" --detect "$work/junk" >/dev/null 2>&1; then
    echo "junk file was accepted" >&2
    exit 1
fi

# Root images inside offset images: SquashFS or EROFS, each with its used size.
python3 - "$work" <<'PY'
import struct, sys
work = sys.argv[1]
def write(name, offset, fs, size, bits=12, incompat=0):
    header = bytearray(2048)
    if fs == 'squashfs':
        header[:4] = b'hsqs'
        struct.pack_into('<Q', header, 40, size)
    else:
        struct.pack_into('<I', header, 1024, 0xE0F5E1E2)
        header[1024 + 12] = bits
        struct.pack_into('<I', header, 1024 + 36, size >> bits)
        struct.pack_into('<I', header, 1024 + 80, incompat)
    with open('%s/%s' % (work, name), 'wb') as f:
        f.seek(offset)
        f.write(header)
write('squash.root', 0, 'squashfs', 110305280)
write('erofs.root', 4096, 'erofs', 87261184)
write('wide.root', 0, 'erofs', 87261184, incompat=0x80)
write('emmc-erofs.img', 291241984, 'erofs', 87261184)
write('emmc-current.img', 303104 * 512, 'squashfs', 110305280)
PY
[ "$(onekvm_root_image_bytes "$work/squash.root" 0)" = 110305280 ]
[ "$(onekvm_root_image_bytes "$work/erofs.root" 4096)" = 87261184 ]
if onekvm_root_image_bytes "$work/wide.root" 0 >/dev/null; then
    echo "48-bit EROFS root accepted" >&2
    exit 1
fi
if onekvm_root_image_bytes "$work/erofs.root" 0 >/dev/null; then
    echo "root found at the wrong offset" >&2
    exit 1
fi
expect_kind emmc-erofs.img emmc-image
expect_kind emmc-current.img emmc-image

echo "install detect tests passed"
