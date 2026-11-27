#ifndef RECOVERY_IMAGE_H
#define RECOVERY_IMAGE_H

#include <sys/types.h>

typedef ssize_t (*recovery_image_reader)(void *context, void *buffer, size_t size);

#define RECOVERY_FIRMWARE_DIR "/run/onekvm-firmware"
int recovery_firmware_lock(void);
long recovery_firmware_limit(void);
int recovery_image_stage(recovery_image_reader read_input, void *context, int out, size_t limit);

#endif
