#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#ifndef RAMFS_MAGIC
#define RAMFS_MAGIC 0x858458f6
#endif
#ifndef TMPFS_MAGIC
#define TMPFS_MAGIC 0x01021994
#endif

/* Linux x86_64 loop device ABI constants */
#define LO_NAME_SIZE      64
#define LO_KEY_SIZE       32
#define LO_FLAGS_READ_ONLY 1
#define LO_FLAGS_AUTOCLEAR 4
#define LOOP_SET_FD       0x4C00
#define LOOP_SET_STATUS64 0x4C04
#define LOOP_CTL_GET_FREE 0x4C82

struct loop_info64 {
    uint64_t lo_device;
    uint64_t lo_inode;
    uint64_t lo_rdevice;
    uint64_t lo_offset;
    uint64_t lo_sizelimit;
    uint32_t lo_number;
    uint32_t lo_encrypt_type;
    uint32_t lo_encrypt_key_size;
    uint32_t lo_flags;
    uint8_t  lo_file_name[LO_NAME_SIZE];
    uint8_t  lo_crypt_name[LO_NAME_SIZE];
    uint8_t  lo_encrypt_key[LO_KEY_SIZE];
    uint64_t lo_init[2];
};

static void mkdir_p(const char *path, mode_t mode) {
    char tmp[512];
    snprintf(tmp, sizeof(tmp), "%s", path);
    size_t len = strlen(tmp);
    if (len == 0) return;
    if (tmp[len - 1] == '/') tmp[len - 1] = '\0';
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            mkdir(tmp, mode);
            *p = '/';
        }
    }
    mkdir(tmp, mode);
}

static void mount_or_warn(const char *src, const char *dst, const char *fstype,
                          unsigned long flags, const char *data) {
    mkdir_p(dst, 0755);
    if (mount(src, dst, fstype, flags, data) != 0 && errno != EBUSY) {
        fprintf(stderr, "[stage1] mount %s -> %s (%s) failed: %s\n",
                src, dst, fstype, strerror(errno));
    }
}

static void run_modprobe(const char *arg) {
    pid_t pid = fork();
    if (pid == 0) {
        int nullfd = open("/dev/null", O_WRONLY);
        if (nullfd >= 0) {
            dup2(nullfd, STDERR_FILENO);
            close(nullfd);
        }
        char *argv[] = { "/bin/modprobe", "-q", (char *)arg, NULL };
        execv("/bin/modprobe", argv);
        _exit(127);
    }
    if (pid > 0) {
        int status = 0;
        waitpid(pid, &status, 0);
    }
}

static void walk_modalias(const char *dir_path, int depth) {
    if (depth > 8) return;
    DIR *d = opendir(dir_path);
    if (!d) return;

    struct dirent *ent;
    char path[512];
    while ((ent = readdir(d)) != NULL) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0)
            continue;
        if (snprintf(path, sizeof(path), "%s/%s", dir_path, ent->d_name) >= (int)sizeof(path))
            continue;

        struct stat st;
        if (lstat(path, &st) != 0) continue;
        if (S_ISLNK(st.st_mode)) continue;

        if (S_ISDIR(st.st_mode)) {
            walk_modalias(path, depth + 1);
        } else if (S_ISREG(st.st_mode) && strcmp(ent->d_name, "modalias") == 0) {
            int fd = open(path, O_RDONLY);
            if (fd >= 0) {
                char alias[256];
                ssize_t n = read(fd, alias, sizeof(alias) - 1);
                close(fd);
                if (n > 0) {
                    alias[n] = '\0';
                    char *nl = strpbrk(alias, "\r\n");
                    if (nl) *nl = '\0';
                    if (alias[0] != '\0') run_modprobe(alias);
                }
            }
        }
    }
    closedir(d);
}

static void load_boot_drivers(void) {
    static const char *core_mods[] = {
        "overlay", "isofs", "udf",
        "nvme", "ahci", "usb-storage", "uas",
        "usbhid", "hid-generic", "i2c-hid", "i2c-hid-acpi",
        NULL
    };
    for (int i = 0; core_mods[i] != NULL; i++) {
        run_modprobe(core_mods[i]);
    }
    walk_modalias("/sys/devices", 0);
}

static int setup_loop_mount(const char *file_path, const char *mount_point, const char *fstype) {
    int ctl = open("/dev/loop-control", O_RDWR);
    int dev_num = -1;
    if (ctl >= 0) {
        dev_num = ioctl(ctl, LOOP_CTL_GET_FREE);
        close(ctl);
    }
    if (dev_num < 0) dev_num = 0;

    char loop_dev[64];
    snprintf(loop_dev, sizeof(loop_dev), "/dev/loop%d", dev_num);

    int ffd = open(file_path, O_RDONLY);
    if (ffd < 0) return -1;

    int lfd = open(loop_dev, O_RDONLY);
    if (lfd < 0) {
        close(ffd);
        return -1;
    }

    if (ioctl(lfd, LOOP_SET_FD, ffd) < 0) {
        close(lfd);
        close(ffd);
        return -1;
    }

    struct loop_info64 li;
    memset(&li, 0, sizeof(li));
    li.lo_flags = LO_FLAGS_READ_ONLY | LO_FLAGS_AUTOCLEAR;
    snprintf((char *)li.lo_file_name, sizeof(li.lo_file_name), "%s", file_path);
    ioctl(lfd, LOOP_SET_STATUS64, &li);

    mkdir_p(mount_point, 0755);
    int rc = mount(loop_dev, mount_point, fstype, MS_RDONLY, NULL);
    close(lfd);
    close(ffd);
    return rc;
}

static int try_mount_live_dev(const char *dev_path) {
    static const char *fstypes[] = { "iso9660", "vfat", "ext4", NULL };
    struct stat st;
    if (stat(dev_path, &st) != 0 || !S_ISBLK(st.st_mode)) return -1;

    for (int i = 0; fstypes[i] != NULL; i++) {
        if (mount(dev_path, "/mnt/iso", fstypes[i], MS_RDONLY, NULL) == 0) {
            if (access("/mnt/iso/live/filesystem.squashfs", R_OK) == 0) {
                printf("[stage1] Found live SquashFS on %s (%s)\n", dev_path, fstypes[i]);
                return 0;
            }
            umount("/mnt/iso");
        }
    }
    return -1;
}

static int parse_cmdline_root(char *out, size_t cap) {
    int fd = open("/proc/cmdline", O_RDONLY);
    if (fd < 0) return -1;
    char buf[2048];
    ssize_t n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0) return -1;
    buf[n] = '\0';

    char *p = buf;
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
        if (!*p) break;
        char *end = p;
        while (*end && *end != ' ' && *end != '\t' && *end != '\r' && *end != '\n') end++;
        if (strncmp(p, "root=", 5) == 0) {
            size_t len = (size_t)(end - (p + 5));
            if (len > 0 && len < cap) {
                memcpy(out, p + 5, len);
                out[len] = '\0';
                return 0;
            }
        }
        p = end;
    }
    return -1;
}

static int ext4_matches_spec(const char *dev_path, const char *spec) {
    if (strncmp(spec, "/dev/", 5) == 0) {
        return strcmp(dev_path, spec) == 0;
    }

    int fd = open(dev_path, O_RDONLY);
    if (fd < 0) return 0;

    uint8_t sb[256];
    ssize_t n = pread(fd, sb, sizeof(sb), 1024);
    close(fd);
    if (n < 0x88) return 0;

    /* ext2/3/4 superblock magic 0xEF53 at offset 0x38 */
    if (sb[0x38] != 0x53 || sb[0x39] != 0xEF) return 0;

    if (strncmp(spec, "UUID=", 5) == 0) {
        char uuid[40];
        snprintf(uuid, sizeof(uuid),
                 "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
                 sb[0x68], sb[0x69], sb[0x6a], sb[0x6b],
                 sb[0x6c], sb[0x6d], sb[0x6e], sb[0x6f],
                 sb[0x70], sb[0x71], sb[0x72], sb[0x73],
                 sb[0x74], sb[0x75], sb[0x76], sb[0x77]);
        return strcasecmp(uuid, spec + 5) == 0;
    }

    if (strncmp(spec, "LABEL=", 6) == 0) {
        char label[17];
        memcpy(label, sb + 0x78, 16);
        label[16] = '\0';
        return strcmp(label, spec + 6) == 0;
    }
    return 0;
}

static int is_candidate_block_name(const char *name, int include_sr) {
    if (include_sr && strncmp(name, "sr", 2) == 0) return 1;
    return strncmp(name, "sd", 2) == 0 ||
           strncmp(name, "vd", 2) == 0 ||
           strncmp(name, "nvme", 4) == 0 ||
           strncmp(name, "mmcblk", 6) == 0;
}

static int find_and_mount_root_dev(const char *root_spec) {
    mkdir_p("/newroot", 0755);

    for (int attempt = 0; attempt < 30; attempt++) {
        DIR *d = opendir("/dev");
        if (d) {
            struct dirent *ent;
            while ((ent = readdir(d)) != NULL) {
                if (!is_candidate_block_name(ent->d_name, 0)) continue;
                char dev_path[280];
                snprintf(dev_path, sizeof(dev_path), "/dev/%s", ent->d_name);
                struct stat st;
                if (stat(dev_path, &st) != 0 || !S_ISBLK(st.st_mode)) continue;
                if (!ext4_matches_spec(dev_path, root_spec)) continue;

                if (mount(dev_path, "/newroot", "ext4", 0, NULL) == 0) {
                    if (access("/newroot/sbin/init", X_OK) == 0) {
                        printf("[stage1] Mounted installed root %s (%s)\n", dev_path, root_spec);
                        closedir(d);
                        return 0;
                    }
                    umount("/newroot");
                }
            }
            closedir(d);
        }
        if (attempt == 5 || attempt == 12 || attempt == 20) {
            walk_modalias("/sys/devices", 0);
        }
        usleep(200000);
    }
    return -1;
}

static int find_and_mount_live_medium(void) {
    mkdir_p("/mnt/iso", 0755);

    /* Poll up to ~5s for USB/CD/NVMe enumeration on slower UEFI hardware */
    for (int attempt = 0; attempt < 25; attempt++) {
        DIR *d = opendir("/dev");
        if (d) {
            struct dirent *ent;
            while ((ent = readdir(d)) != NULL) {
                if (is_candidate_block_name(ent->d_name, 1)) {
                    char dev_path[280];
                    snprintf(dev_path, sizeof(dev_path), "/dev/%s", ent->d_name);
                    if (try_mount_live_dev(dev_path) == 0) {
                        closedir(d);
                        return 0;
                    }
                }
            }
            closedir(d);
        }
        if (attempt == 5 || attempt == 12) {
            walk_modalias("/sys/devices", 0);
        }
        usleep(200000);
    }
    return -1;
}

static void delete_initramfs_contents(const char *dir, dev_t root_dev) {
    DIR *d = opendir(dir);
    if (!d) return;

    struct dirent *ent;
    char path[512];
    while ((ent = readdir(d)) != NULL) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0)
            continue;
        if (strcmp(dir, "/") == 0 && strcmp(ent->d_name, "newroot") == 0)
            continue;

        if (snprintf(path, sizeof(path), "%s%s%s",
                     dir, strcmp(dir, "/") == 0 ? "" : "/", ent->d_name) >= (int)sizeof(path))
            continue;

        struct stat st;
        if (lstat(path, &st) != 0) continue;
        if (st.st_dev != root_dev) continue;

        if (S_ISDIR(st.st_mode)) {
            delete_initramfs_contents(path, root_dev);
            rmdir(path);
        } else {
            unlink(path);
        }
    }
    closedir(d);
}

static void move_or_umount(const char *src, const char *dst) {
    mkdir_p(dst, 0755);
    if (mount(src, dst, NULL, MS_MOVE, NULL) != 0) {
        umount2(src, MNT_DETACH);
    }
}

static void switch_to_newroot(char **argv, int move_iso, const char *mode_label) {
    if (access("/newroot/sbin/init", X_OK) != 0) {
        fprintf(stderr, "[stage1] /newroot/sbin/init not found!\n");
        return;
    }

    struct statfs sfs;
    struct stat rst;
    int can_wipe = (statfs("/", &sfs) == 0 &&
                    (sfs.f_type == RAMFS_MAGIC || sfs.f_type == TMPFS_MAGIC) &&
                    stat("/", &rst) == 0);

    move_or_umount("/proc", "/newroot/proc");
    move_or_umount("/sys", "/newroot/sys");
    move_or_umount("/dev", "/newroot/dev");
    move_or_umount("/run", "/newroot/run");
    if (move_iso) {
        move_or_umount("/mnt/iso", "/newroot/mnt/iso");
        move_or_umount("/mnt/sq", "/newroot/mnt/sq");
    }

    if (can_wipe) {
        delete_initramfs_contents("/", rst.st_dev);
    }

    if (chdir("/newroot") == 0 &&
        mount(".", "/", NULL, MS_MOVE, NULL) == 0 &&
        chroot(".") == 0 &&
        chdir("/") == 0) {
        printf("[stage1] Switching root (%s) -> /sbin/init\n", mode_label);
        fflush(stdout);
        char *init_argv[] = { "/sbin/init", argv[1], NULL };
        execv("/sbin/init", init_argv);
        fprintf(stderr, "[stage1] execv(/sbin/init) failed: %s\n", strerror(errno));
    }
}

int main(int argc, char **argv) {
    (void)argc;

    /* Ensure standard streams exist if launched early */
    if (fcntl(STDIN_FILENO, F_GETFD) < 0) {
        int fd = open("/dev/console", O_RDWR);
        if (fd >= 0) {
            dup2(fd, STDIN_FILENO);
            dup2(fd, STDOUT_FILENO);
            dup2(fd, STDERR_FILENO);
            if (fd > STDERR_FILENO) close(fd);
        }
    }

    mount_or_warn("proc", "/proc", "proc", MS_NOSUID | MS_NOEXEC | MS_NODEV, NULL);
    mount_or_warn("sysfs", "/sys", "sysfs", MS_NOSUID | MS_NOEXEC | MS_NODEV, NULL);
    mount_or_warn("devtmpfs", "/dev", "devtmpfs", MS_NOSUID, "mode=0755");
    mount_or_warn("tmpfs", "/run", "tmpfs", MS_NOSUID | MS_NODEV, "mode=0755");
    mount_or_warn("tmpfs", "/tmp", "tmpfs", MS_NOSUID | MS_NODEV, "mode=1777");

    printf("[stage1] Probing early boot & UEFI/USB storage drivers...\n");
    load_boot_drivers();

    char root_spec[128];
    if (parse_cmdline_root(root_spec, sizeof(root_spec)) == 0) {
        if (find_and_mount_root_dev(root_spec) == 0) {
            switch_to_newroot(argv, 0, "installed ext4");
        } else {
            fprintf(stderr, "[stage1] Failed to locate root=%s!\n", root_spec);
        }
    } else if (find_and_mount_live_medium() == 0) {
        if (setup_loop_mount("/mnt/iso/live/filesystem.squashfs", "/mnt/sq", "squashfs") == 0) {
            mount_or_warn("tmpfs", "/mnt/overlay", "tmpfs", 0, "size=50%");
            mkdir_p("/mnt/overlay/upper", 0755);
            mkdir_p("/mnt/overlay/work", 0755);
            mkdir_p("/newroot", 0755);

            if (mount("overlay", "/newroot", "overlay", 0,
                      "lowerdir=/mnt/sq,upperdir=/mnt/overlay/upper,workdir=/mnt/overlay/work") == 0) {
                switch_to_newroot(argv, 1, "SquashFS + OverlayFS");
            } else {
                fprintf(stderr, "[stage1] overlayfs mount failed: %s\n", strerror(errno));
            }
        } else {
            fprintf(stderr, "[stage1] loop squashfs mount failed: %s\n", strerror(errno));
        }
    } else {
        printf("[stage1] No live ISO/USB SquashFS medium found; continuing in initramfs mode.\n");
    }

    if (access("/sbin/init", X_OK) == 0) {
        char *init_argv[] = { "/sbin/init", argv[1], NULL };
        execv("/sbin/init", init_argv);
    }

    printf("[stage1] Emergency shell fallback.\n");
    char *sh_argv[] = { "/bin/sh", NULL };
    execv("/bin/sh", sh_argv);
    return 1;
}
