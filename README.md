# onekvm-recovery

English | [简体中文](README.zh-CN.md)

Recovery is the mode you use when OneKVM will not start, you need to set up
the Web login again, or you want to reinstall the system. It runs separately
from the normal OneKVM system.

## Enter Recovery

If the normal OneKVM page still opens, go to the system settings, expand
**Debug and recovery tools**, and choose **Recovery → Enter**. The device
reboots and closes the current session.

If the normal page is unavailable, use the startup control for your model.
With automatic Recovery enabled, the device also enters Recovery on the tenth
boot attempt if the previous attempts never finished starting.

| Model | Startup control | Recovery web page | USB connection to a computer |
| --- | --- | --- | --- |
| NanoKVM Cube / PCIe | Hold **BOOT** while powering on | Firmware, reset, and reboot | SD card as a disk and a serial console |
| NanoKVM Pro (SD) | Hold the rotary knob down while powering on | Firmware, reset, and reboot | SD card as a disk and a serial console |
| NanoKVM Pro (eMMC) | Hold the rotary knob down while powering on | Firmware, reset, and reboot | Serial console |
| NanoKVM Go | Hold **BOOT** while powering on | Unavailable | SD card as a disk and a serial console |
| PicoKVM | Use system settings or automatic Recovery | Reset and reboot | SD card as a disk and a serial console |

## Use the Recovery web page

Connect the device to a trusted Ethernet network. On a computer that can reach
the device, open the address shown on its display or printed in the serial
console. The Recovery page opens without a login.

By default, Recovery uses the saved system Ethernet settings. When entering
from the normal system, you can choose DHCP or a static IPv4 address for this
session. The independent DHCP option also adds `192.168.233.10/24` by default.

| Action | What happens |
| --- | --- |
| **Reset default user** | Clears Web login accounts. Reboot to set up the login again. |
| **Firmware image** | On Cube, PCIe, and Pro, a signed `.fwup`, `.img`, `.img.gz`, or `.img.xz` restores the standby system slot and boot files while keeping user data. |

Recovery accepts images from its provisioned publishers. It rejects unsigned and wrong-device images before writing the standby slot. Start a newer Recovery to use signed images on an older system. An offline upload needs enough available memory for the complete decoded image.
| **Factory reset** | Erases user data and reboots into setup. |
| **Reboot** | Clears the boot retry counter and tries to start the normal system. |

On NanoKVM Pro, you can also select **Reboot** on the device screen and
confirm within five seconds. This option is unavailable during firmware uploads
and installation.

## Reinstall an SD card over USB

In Recovery, connect the device's USB data port to your computer. Select the
device's SD card as the target in your disk imaging tool and write the full
image for your model, such as `onekvm-nanokvm-go-sd.img` or
`onekvm-picokvm-sd.img`. This replaces the entire SD card, including user data.
Wait for the write to finish, safely eject the disk, and reboot the device.

## Development

Run `make test` for host tests. Build device packages and images from
`onekvm-distro`. See the [initramfs flow guide](docs/initramfs-flow.md) for
build commands, board integration, and what each Recovery action writes.

MIT licensed. See [LICENSE](LICENSE).
