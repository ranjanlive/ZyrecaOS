#define _FILE_OFFSET_BITS 64
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static uint8_t *read_exact_file(const char *path, size_t *out_len) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        fprintf(stderr, "zyreca-bios-boot: failed to open %s: %s\n", path, strerror(errno));
        return NULL;
    }
    struct stat st;
    if (fstat(fd, &st) != 0 || st.st_size <= 0 || st.st_size > 2 * 1024 * 1024) {
        fprintf(stderr, "zyreca-bios-boot: invalid size for %s\n", path);
        close(fd);
        return NULL;
    }
    size_t len = (size_t)st.st_size;
    size_t aligned = ((len + 511) / 512) * 512;
    uint8_t *buf = calloc(1, aligned);
    if (!buf) {
        close(fd);
        return NULL;
    }
    size_t off = 0;
    while (off < len) {
        ssize_t n = read(fd, buf + off, len - off);
        if (n <= 0) {
            free(buf);
            close(fd);
            return NULL;
        }
        off += (size_t)n;
    }
    close(fd);
    *out_len = aligned;
    return buf;
}

static void put_le64(uint8_t *p, uint64_t v) {
    for (int i = 0; i < 8; i++) {
        p[i] = (uint8_t)((v >> (i * 8)) & 0xff);
    }
}

int main(int argc, char **argv) {
    if (argc != 5) {
        fprintf(stderr, "Usage: %s <disk_dev> <boot.img> <core.img> <bios_boot_start_lba>\n", argv[0]);
        return 1;
    }

    const char *disk_dev = argv[1];
    const char *boot_path = argv[2];
    const char *core_path = argv[3];
    uint64_t start_lba = strtoull(argv[4], NULL, 10);
    if (start_lba < 34) {
        fprintf(stderr, "zyreca-bios-boot: unsafe start_lba=%llu (must be >= 34)\n",
                (unsigned long long)start_lba);
        return 1;
    }

    size_t boot_len = 0, core_len = 0;
    uint8_t *boot = read_exact_file(boot_path, &boot_len);
    uint8_t *core = read_exact_file(core_path, &core_len);
    if (!boot || !core || boot_len != 512 || core_len < 1024) {
        fprintf(stderr, "zyreca-bios-boot: invalid GRUB image payloads.\n");
        free(boot);
        free(core);
        return 1;
    }

    /* Patch GRUB2 i386-pc boot.img (sector 0 code) & diskboot.img (core sector 0) */
    put_le64(boot + 0x5c, start_lba);
    boot[0x64] = 0xff; /* keep BIOS DL drive */
    put_le64(core + 0x1f4, start_lba + 1);

    int dfd = open(disk_dev, O_RDWR | O_SYNC);
    if (dfd < 0) {
        fprintf(stderr, "zyreca-bios-boot: failed to open %s: %s\n", disk_dev, strerror(errno));
        free(boot);
        free(core);
        return 1;
    }

    uint8_t mbr[512];
    if (pread(dfd, mbr, 512, 0) != 512) {
        fprintf(stderr, "zyreca-bios-boot: failed to read MBR on %s: %s\n", disk_dev, strerror(errno));
        close(dfd);
        free(boot);
        free(core);
        return 1;
    }

    /* Preserve disk signature (440..445) and partition table / 0xAA55 (446..511) */
    memcpy(mbr, boot, 440);
    if (pwrite(dfd, mbr, 512, 0) != 512) {
        fprintf(stderr, "zyreca-bios-boot: failed to write MBR boot code: %s\n", strerror(errno));
        close(dfd);
        free(boot);
        free(core);
        return 1;
    }

    off_t core_off = (off_t)(start_lba * 512ULL);
    size_t written = 0;
    while (written < core_len) {
        ssize_t n = pwrite(dfd, core + written, core_len - written, core_off + (off_t)written);
        if (n <= 0) {
            fprintf(stderr, "zyreca-bios-boot: failed to write core.img: %s\n", strerror(errno));
            close(dfd);
            free(boot);
            free(core);
            return 1;
        }
        written += (size_t)n;
    }

    fsync(dfd);
    close(dfd);
    free(boot);
    free(core);
    printf("Installed ZyrecaOS Legacy BIOS GRUB bootloader onto %s (LBA %llu, %zu bytes)\n",
           disk_dev, (unsigned long long)start_lba, core_len);
    return 0;
}
