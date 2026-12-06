#define _FILE_OFFSET_BITS 64

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>
#include <lzma.h>
#include <zlib.h>

#include "recovery-image.h"

int recovery_firmware_lock(void)
{
	if (mkdir(RECOVERY_FIRMWARE_DIR, 0750) < 0 && errno != EEXIST)
		return -1;
	int fd = open(RECOVERY_FIRMWARE_DIR "/.install.lock",
		      O_RDWR | O_CREAT | O_NOFOLLOW, 0600);
	if (fd >= 0 && flock(fd, LOCK_EX | LOCK_NB) < 0) {
		close(fd);
		return -1;
	}
	return fd;
}

long recovery_firmware_limit(void)
{
	struct statvfs vfs;
	FILE *file = fopen("/proc/meminfo", "r");
	char line[128];
	long long available = 0, kib;

	if (!file)
		return 0;
	while (fgets(line, sizeof(line), file)) {
		if (sscanf(line, "MemAvailable: %lld kB", &kib) == 1) {
			available = kib * 1024 - 32LL * 1024 * 1024;
			break;
		}
	}
	fclose(file);
	if (statvfs(RECOVERY_FIRMWARE_DIR, &vfs) == 0 && vfs.f_frsize > 0) {
		long long free = (long long)vfs.f_bavail * (long long)vfs.f_frsize -
			16LL * 1024 * 1024;
		if (free < available)
			available = free;
	}
	return available > 0 ? (long)available : 0;
}

struct staging_output {
	int fd;
	size_t remaining;
	size_t logical_remaining;
	int sparse;
};

static int write_chunk(struct staging_output *out, const unsigned char *data, size_t size)
{
	static const unsigned char zero[32768];
	if (size > out->logical_remaining) {
		errno = EFBIG;
		return -1;
	}
	out->logical_remaining -= size;
	if (out->sparse && size && size <= sizeof(zero) && !memcmp(data, zero, size))
		return lseek(out->fd, size, SEEK_CUR) < 0 ? -1 : 0;
	if (size > out->remaining) {
		errno = EFBIG;
		return -1;
	}
	out->remaining -= size;
	while (size) {
		ssize_t written = write(out->fd, data, size);
		if (written < 0 && errno == EINTR)
			continue;
		if (written <= 0)
			return -1;
		data += written;
		size -= (size_t)written;
	}
	return 0;
}

static int stage_image(recovery_image_reader read_input, void *context, struct staging_output *out)
{
	static const unsigned char xz_magic[] = { 0xfd, '7', 'z', 'X', 'Z', 0 };
	unsigned char input[32768], output[32768];
	size_t initial = 0;
	ssize_t count;
	int gzip, xz, result = -1;
	z_stream z = {0};
	lzma_stream lz = LZMA_STREAM_INIT;

	while (initial < sizeof(xz_magic)) {
		count = read_input(context, input + initial, sizeof(xz_magic) - initial);
		if (count < 0)
			return -1;
		if (!count)
			break;
		initial += (size_t)count;
	}
	gzip = initial >= 2 && input[0] == 0x1f && input[1] == 0x8b;
	xz = initial == sizeof(xz_magic) && !memcmp(input, xz_magic, sizeof(xz_magic));
	if (gzip && inflateInit2(&z, 15 + 16) != Z_OK) {
		errno = ENOMEM;
		return -1;
	}
	if (xz && lzma_stream_decoder(&lz, 16U * 1024 * 1024, LZMA_CONCATENATED) != LZMA_OK) {
		errno = ENOMEM;
		return -1;
	}
	count = (ssize_t)initial;
	do {
		if (!gzip && !xz) {
			if (write_chunk(out, input, (size_t)count) < 0)
				goto out;
			if (!count) {
				result = 0;
				break;
			}
		} else {
			z.next_in = input;
			z.avail_in = (uInt)count;
			lz.next_in = input;
			lz.avail_in = (size_t)count;
			for (;;) {
				size_t left, available;
				int done, valid;
				if (gzip) {
					z.next_out = output;
					z.avail_out = sizeof(output);
					int status = inflate(&z, count ? Z_NO_FLUSH : Z_FINISH);
					done = status == Z_STREAM_END;
					valid = status == Z_OK || done;
					left = z.avail_in;
					available = z.avail_out;
				} else {
					lz.next_out = output;
					lz.avail_out = sizeof(output);
					lzma_ret status = lzma_code(&lz, count ? LZMA_RUN : LZMA_FINISH);
					done = status == LZMA_STREAM_END;
					valid = status == LZMA_OK || done;
					left = lz.avail_in;
					available = lz.avail_out;
				}
				if (!valid) {
					errno = EBADMSG;
					goto out;
				}
			if (write_chunk(out, output, sizeof(output) - available) < 0)
					goto out;
				if (done) {
					if (left || (count && read_input(context, input, 1) != 0)) {
						errno = EBADMSG;
						goto out;
					}
					result = 0;
					goto out;
				}
				if (count && !left && available)
					break;
			}
		}
		count = read_input(context, input, sizeof(input));
	} while (count >= 0);
out:
	if (gzip)
		inflateEnd(&z);
	if (xz)
		lzma_end(&lz);
	if (result == 0 && out->sparse) {
		off_t length = lseek(out->fd, 0, SEEK_CUR);
		if (length < 0 || ftruncate(out->fd, length) < 0)
			return -1;
	}
	return result;
}

int recovery_image_stage(recovery_image_reader read_input, void *context, int out, size_t limit)
{
	struct staging_output output = { .fd = out, .remaining = limit, .logical_remaining = limit };
	return stage_image(read_input, context, &output);
}

#ifdef RECOVERY_IMAGE_MAIN
#include <stdlib.h>
#include <openssl/core_names.h>
#include <openssl/pem.h>

#include "recovery-sha256.h"

enum { SECTOR = 512 };
static const unsigned char publisher_magic[16] = "ONEKVM-IMG-SIG";

static int signature_valid(const unsigned char *sector, size_t signature_size, const char *trust)
{
	FILE *file = fopen(trust, "r");
	X509 *cert;
	int valid = 0;

	if (!file)
		return 0;
	while (!valid && (cert = PEM_read_X509(file, NULL, NULL, NULL))) {
		EVP_PKEY *key = X509_get_pubkey(cert);
		char group[32];
		if (key && EVP_PKEY_is_a(key, "EC") &&
		    EVP_PKEY_get_utf8_string_param(key, OSSL_PKEY_PARAM_GROUP_NAME,
						  group, sizeof(group), NULL) &&
		    !strcmp(group, "prime256v1")) {
			EVP_MD_CTX *context = EVP_MD_CTX_new();
			valid = context &&
				EVP_DigestVerifyInit(context, NULL, EVP_sha256(), NULL, key) == 1 &&
				EVP_DigestVerify(context, sector + 90, signature_size, sector, 88) == 1;
			EVP_MD_CTX_free(context);
		}
		EVP_PKEY_free(key);
		X509_free(cert);
	}
	fclose(file);
	return valid;
}

static int verify_image(int fd, const char *profile, const char *trust)
{
	struct stat st;
	unsigned char sector[SECTOR], buffer[65536], digest[32];
	unsigned char expected_profile[32] = {0};
	struct recovery_sha256 hash;
	uint64_t length = 0;

	if (fstat(fd, &st) < 0 || !S_ISREG(st.st_mode) || st.st_size < 3 * SECTOR ||
	    pread(fd, sector, sizeof(sector), st.st_size - SECTOR) != sizeof(sector) ||
	    memcmp(sector, publisher_magic, sizeof(publisher_magic))) {
		fprintf(stderr, "Image publisher signature is missing. Select a signed OneKVM image.\n");
		return 1;
	}
	for (int i = 7; i >= 0; i--)
		length = length * 256 + sector[16+i];
	if (strlen(profile) >= sizeof(expected_profile))
		return 1;
	memcpy(expected_profile, profile, strlen(profile));
	size_t signature_size = sector[88] | sector[89] << 8;
	if (length != (uint64_t)st.st_size - SECTOR || length % SECTOR ||
	    length >= UINT64_C(4) * 1024 * 1024 * 1024 ||
	    memcmp(sector + 56, expected_profile, sizeof(expected_profile)) ||
	    signature_size < 8 || signature_size > 72) {
		fprintf(stderr, "Image publisher metadata does not match the target.\n");
		return 1;
	}
	for (size_t p = 90 + signature_size; p < sizeof(sector); p++)
		if (sector[p])
			return 1;
	if (!signature_valid(sector, signature_size, trust)) {
		fprintf(stderr, "Image publisher signature is untrusted or invalid.\n");
		return 1;
	}
	recovery_sha256_init(&hash);
	for (uint64_t left = length; left;) {
		size_t chunk = left < sizeof(buffer) ? (size_t)left : sizeof(buffer);
		ssize_t count = read(fd, buffer, chunk);
		if (count <= 0)
			return 1;
		recovery_sha256_update(&hash, buffer, (size_t)count);
		left -= (size_t)count;
	}
	recovery_sha256_final(&hash, digest);
	if (memcmp(sector + 24, digest, sizeof(digest))) {
		fprintf(stderr, "Image SHA-256 does not match the publisher signature.\n");
		return 1;
	}
	printf("%llu\n", (unsigned long long)length);
	return 0;
}

static ssize_t read_stdin(void *context, void *buffer, size_t size)
{
	(void)context;
	return read(STDIN_FILENO, buffer, size);
}

int main(int argc, char **argv)
{
	if (argc == 4 && !strcmp(argv[1], "install")) {
		if (recovery_firmware_lock() < 0) {
			fprintf(stderr, "Another Recovery operation is in progress.\n");
			return 1;
		}
		execl(argv[2], argv[2], "--locked", argv[3], (char *)NULL);
		perror("start firmware installer");
		return 1;
	}
	if (argc == 5 && !strcmp(argv[1], "verify")) {
		int fd = open(argv[2], O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
		if (fd < 0) {
			perror("open image");
			return 1;
		}
		int result = verify_image(fd, argv[3], argv[4]);
		close(fd);
		return result;
	}
	if ((argc == 3 || argc == 4) && !strcmp(argv[1], "stage")) {
		char *end;
		unsigned long long limit = strtoull(argv[2], &end, 10);
		if (*end || !limit || limit > SIZE_MAX)
			return 2;
		struct staging_output output = { .fd = STDOUT_FILENO, .remaining = limit,
			.logical_remaining = limit };
		if (argc == 4) {
			struct stat st;
			unsigned long long logical_limit = strtoull(argv[3], &end, 10);
			/* Only a private, empty regular file may be filled with holes. */
			if (*end || !logical_limit || logical_limit > SIZE_MAX ||
			    fstat(output.fd, &st) < 0 || !S_ISREG(st.st_mode) || st.st_size ||
			    lseek(output.fd, 0, SEEK_CUR) != 0)
				return 2;
			output.sparse = 1;
			output.logical_remaining = logical_limit;
		}
		if (stage_image(read_stdin, NULL, &output) == 0)
			return 0;
		perror("stage image");
		return 1;
	}
	if (argc == 2 && !strcmp(argv[1], "limit")) {
		printf("%ld\n", recovery_firmware_limit());
		return 0;
	}
	fprintf(stderr, "Usage: onekvm-recovery-image verify FILE PROFILE TRUST | stage MAX_BYTES [MAX_LOGICAL_BYTES]\n");
	return 2;
}
#endif
