#define _GNU_SOURCE
#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <net/if.h>
#include <poll.h>
#include <pwd.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/sysinfo.h>
#include <sys/types.h>
#include <sys/un.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#include "ipc.h"

#define MAX_SERVICES 24
#define MAX_ALIASES  2048
#define NL_KOBJECT_UEVENT 15
#define SERVICES_CONF_PATH "/etc/zyreca/services.conf"

struct nl_sockaddr {
    sa_family_t nl_family;
    unsigned short nl_pad;
    uint32_t nl_pid;
    uint32_t nl_groups;
};

typedef struct {
    char name[32];
    char tty_path[64];
    char cmd_line[256];
    pid_t pid;
    int respawn;
    int enabled;
    int from_config;
    unsigned int restarts;
    time_t next_restart_at;
} Service;

static Service services[MAX_SERVICES];
static int num_services = 0;

static int sig_pipe[2] = { -1, -1 };
static volatile sig_atomic_t got_sigchld = 0;
static volatile sig_atomic_t want_action = 0; /* 1 = poweroff, 2 = reboot */

static void signal_handler(int sig) {
    int saved = errno;
    if (sig == SIGCHLD) {
        got_sigchld = 1;
    } else if (sig == SIGUSR2) {
        want_action = 1;
    } else if (sig == SIGTERM || sig == SIGINT || sig == SIGUSR1) {
        want_action = 2;
    }
    if (sig_pipe[1] >= 0) {
        char b = (char)sig;
        ssize_t unused = write(sig_pipe[1], &b, 1);
        (void)unused;
    }
    errno = saved;
}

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

static void ensure_mount(const char *src, const char *dst, const char *fstype,
                         unsigned long flags, const char *data) {
    mkdir_p(dst, 0755);
    if (mount(src, dst, fstype, flags, data) != 0 && errno != EBUSY) {
        fprintf(stderr, "[pid1] mount %s -> %s failed: %s\n", src, dst, strerror(errno));
    }
}

static int read_small_file(const char *path, char *buf, size_t cap) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    ssize_t n = read(fd, buf, cap - 1);
    close(fd);
    if (n < 0) return -1;
    buf[n] = '\0';
    return 0;
}

static int cmdline_has(const char *flag) {
    char buf[2048];
    if (read_small_file("/proc/cmdline", buf, sizeof(buf)) != 0) return 0;
    return strstr(buf, flag) != NULL;
}

static void setup_loopback(void) {
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) return;

    struct ifreq ifr;
    memset(&ifr, 0, sizeof(ifr));
    snprintf(ifr.ifr_name, IFNAMSIZ, "lo");

    if (ioctl(fd, SIOCGIFFLAGS, &ifr) == 0) {
        ifr.ifr_flags |= IFF_UP | IFF_RUNNING;
        ioctl(fd, SIOCSIFFLAGS, &ifr);
    }

    struct sockaddr_in *addr = (struct sockaddr_in *)&ifr.ifr_addr;
    addr->sin_family = AF_INET;
    addr->sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    ioctl(fd, SIOCSIFADDR, &ifr);

    close(fd);
}

static void run_modprobe(const char *mod_or_alias) {
    pid_t pid = fork();
    if (pid == 0) {
        int nullfd = open("/dev/null", O_WRONLY);
        if (nullfd >= 0) {
            dup2(nullfd, STDERR_FILENO);
            close(nullfd);
        }
        char *argv[] = { "/bin/modprobe", "-qb", (char *)mod_or_alias, NULL };
        execv("/bin/modprobe", argv);
        _exit(127);
    }
    if (pid > 0) {
        int status = 0;
        waitpid(pid, &status, 0);
    }
}

typedef struct {
    char *items[MAX_ALIASES];
    int count;
} AliasList;

static int alias_seen(const AliasList *list, const char *s) {
    for (int i = 0; i < list->count; i++) {
        if (strcmp(list->items[i], s) == 0) return 1;
    }
    return 0;
}

static void collect_modalias(const char *dir_path, int depth, AliasList *list) {
    if (depth > 8 || list->count >= MAX_ALIASES) return;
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
        if (lstat(path, &st) != 0 || S_ISLNK(st.st_mode)) continue;

        if (S_ISDIR(st.st_mode)) {
            collect_modalias(path, depth + 1, list);
        } else if (S_ISREG(st.st_mode) && strcmp(ent->d_name, "modalias") == 0) {
            char alias[256];
            if (read_small_file(path, alias, sizeof(alias)) == 0) {
                char *nl = strpbrk(alias, "\r\n");
                if (nl) *nl = '\0';
                if (alias[0] != '\0' && !alias_seen(list, alias) && list->count < MAX_ALIASES) {
                    list->items[list->count++] = strdup(alias);
                }
            }
        }
    }
    closedir(d);
}

static void chmod_dev_subdir(const char *subdir, gid_t gid, mode_t mode) {
    char dpath[128];
    snprintf(dpath, sizeof(dpath), "/dev/%s", subdir);
    chmod(dpath, 0755);
    DIR *d = opendir(dpath);
    if (!d) return;
    struct dirent *ent;
    char full[384];
    while ((ent = readdir(d)) != NULL) {
        if (ent->d_name[0] == '.') continue;
        snprintf(full, sizeof(full), "%s/%s", dpath, ent->d_name);
        chown(full, 0, gid);
        chmod(full, mode);
    }
    closedir(d);
}

static void apply_devnode_perm(const char *devname) {
    if (!devname || devname[0] == '\0') return;
    char path[256];
    snprintf(path, sizeof(path), "/dev/%s", devname);
    if (strncmp(devname, "snd/", 4) == 0) {
        chown(path, 0, 11); /* audio */
        chmod(path, 0660);
    } else if (strncmp(devname, "dri/", 4) == 0 || strncmp(devname, "fb", 2) == 0) {
        chown(path, 0, 12); /* video */
        chmod(path, 0660);
    } else if (strncmp(devname, "input/", 6) == 0) {
        chown(path, 0, 13); /* input */
        chmod(path, 0660);
    } else if (strcmp(devname, "rfkill") == 0) {
        chown(path, 0, 10); /* wheel */
        chmod(path, 0664);
    }
}

static void apply_device_permissions(void) {
    chmod_dev_subdir("snd", 11, 0660);   /* audio */
    chmod_dev_subdir("dri", 12, 0660);   /* video */
    chmod_dev_subdir("input", 13, 0660); /* input */
    for (int i = 0; i < 4; i++) {
        char fb[32];
        snprintf(fb, sizeof(fb), "fb%d", i);
        apply_devnode_perm(fb);
    }
    apply_devnode_perm("rfkill");
}

static int run_hardware_coldplug(void) {
    AliasList list;
    memset(&list, 0, sizeof(list));
    collect_modalias("/sys/devices", 0, &list);

    for (int i = 0; i < list.count; i++) {
        run_modprobe(list.items[i]);
        free(list.items[i]);
    }
    apply_device_permissions();
    return list.count;
}

static int count_loaded_modules(void) {
    FILE *f = fopen("/proc/modules", "r");
    if (!f) return 0;
    int count = 0;
    char line[512];
    while (fgets(line, sizeof(line), f) != NULL) {
        count++;
    }
    fclose(f);
    return count;
}

static Service *find_service(const char *name) {
    for (int i = 0; i < num_services; i++) {
        if (strcmp(services[i].name, name) == 0) {
            return &services[i];
        }
    }
    return NULL;
}

static void add_or_update_service(const char *name, const char *tty_path, const char *cmd_line,
                                  int enabled, int respawn, int from_config) {
    Service *existing = find_service(name);
    if (existing) {
        snprintf(existing->tty_path, sizeof(existing->tty_path), "%s",
                 (tty_path && strcmp(tty_path, "-") != 0) ? tty_path : "");
        snprintf(existing->cmd_line, sizeof(existing->cmd_line), "%s", cmd_line);
        existing->respawn = respawn;
        existing->from_config = from_config;
        return;
    }
    if (num_services >= MAX_SERVICES) return;
    Service *s = &services[num_services++];
    memset(s, 0, sizeof(*s));
    snprintf(s->name, sizeof(s->name), "%s", name);
    snprintf(s->tty_path, sizeof(s->tty_path), "%s",
             (tty_path && strcmp(tty_path, "-") != 0) ? tty_path : "");
    snprintf(s->cmd_line, sizeof(s->cmd_line), "%s", cmd_line);
    s->pid = -1;
    s->enabled = enabled;
    s->respawn = respawn;
    s->from_config = from_config;
}

static void load_services_config(void) {
    FILE *f = fopen(SERVICES_CONF_PATH, "r");
    if (f) {
        char line[512];
        while (fgets(line, sizeof(line), f) != NULL) {
            char *nl = strpbrk(line, "\r\n");
            if (nl) *nl = '\0';
            char *p = line;
            while (*p == ' ' || *p == '\t') p++;
            if (*p == '\0' || *p == '#') continue;

            char *c1 = strchr(p, '|');
            char *c2 = c1 ? strchr(c1 + 1, '|') : NULL;
            char *c3 = c2 ? strchr(c2 + 1, '|') : NULL;
            char *c4 = c3 ? strchr(c3 + 1, '|') : NULL;
            if (!c1 || !c2 || !c3 || !c4) continue;

            *c1 = *c2 = *c3 = *c4 = '\0';
            const char *name = p;
            int enabled = atoi(c1 + 1);
            int respawn = atoi(c2 + 1);
            const char *tty = c3 + 1;
            const char *cmd = c4 + 1;
            if (name[0] && cmd[0]) {
                add_or_update_service(name, tty, cmd, enabled, respawn, 1);
            }
        }
        fclose(f);
    }

    if (!find_service("tty1-sh") && access("/dev/tty1", R_OK | W_OK) == 0) {
        add_or_update_service("tty1-sh", "/dev/tty1", "/bin/sh", 1, 1, 0);
    }
    if (!find_service("ttyS0-sh") && cmdline_has("console=ttyS0") && access("/dev/ttyS0", R_OK | W_OK) == 0) {
        Service *tty1 = find_service("tty1-sh");
        int use_getty = (!cmdline_has("autotest=1") && tty1 && strstr(tty1->cmd_line, "getty") != NULL);
        add_or_update_service("ttyS0-sh", "/dev/ttyS0",
                              use_getty ? "/sbin/getty -L 115200 ttyS0 vt100" : "/bin/sh",
                              1, 1, 0);
    }
    if (num_services == 0) {
        add_or_update_service("console-sh", "/dev/console", "/bin/sh", 1, 1, 0);
    }
}

static void start_service(Service *s) {
    if (!s->enabled || s->pid > 0) return;

    mkdir_p("/var/log", 0755);

    pid_t pid = fork();
    if (pid == 0) {
        struct sigaction sa;
        memset(&sa, 0, sizeof(sa));
        sa.sa_handler = SIG_DFL;
        sigaction(SIGCHLD, &sa, NULL);
        sigaction(SIGTERM, &sa, NULL);
        sigaction(SIGINT, &sa, NULL);
        sigaction(SIGUSR1, &sa, NULL);
        sigaction(SIGUSR2, &sa, NULL);
        sigaction(SIGPIPE, &sa, NULL);

        setsid();
        if (s->tty_path[0] != '\0') {
            int tfd = open(s->tty_path, O_RDWR);
            if (tfd >= 0) {
                ioctl(tfd, TIOCSCTTY, 0);
                dup2(tfd, STDIN_FILENO);
                dup2(tfd, STDOUT_FILENO);
                dup2(tfd, STDERR_FILENO);
                if (tfd > STDERR_FILENO) close(tfd);
            }
        } else {
            int nfd = open("/dev/null", O_RDONLY);
            if (nfd >= 0) {
                dup2(nfd, STDIN_FILENO);
                close(nfd);
            }
            char logpath[128];
            snprintf(logpath, sizeof(logpath), "/var/log/%s.log", s->name);
            int lfd = open(logpath, O_WRONLY | O_CREAT | O_APPEND, 0644);
            if (lfd >= 0) {
                dup2(lfd, STDOUT_FILENO);
                dup2(lfd, STDERR_FILENO);
                if (lfd > STDERR_FILENO) close(lfd);
            }
        }

        setenv("PATH", "/bin:/sbin:/usr/bin:/usr/sbin", 1);
        setenv("TERM", "linux", 1);
        setenv("HOME", "/root", 1);
        setenv("PS1", "zyreca:\\w\\$ ", 1);

        /* Close inherited PID 1 fds (IPC sockets, uevent, pipes) before exec */
        for (int fd = 3; fd < 256; fd++) {
            close(fd);
        }

        char cmd_copy[256];
        snprintf(cmd_copy, sizeof(cmd_copy), "%s", s->cmd_line);
        char *argv[16];
        int argc = 0;
        char *tok = strtok(cmd_copy, " \t");
        while (tok && argc < 15) {
            argv[argc++] = tok;
            tok = strtok(NULL, " \t");
        }
        argv[argc] = NULL;
        if (argc == 0) _exit(127);

        const char *bin = argv[0];
        if (strcmp(bin, "/bin/sh") == 0) {
            argv[0] = "-sh";
        }
        execv(bin, argv);
        fprintf(stderr, "[pid1] execv(%s) failed: %s\n", bin, strerror(errno));
        _exit(127);
    }
    if (pid > 0) {
        s->pid = pid;
    }
}

static void reap_zombies(void) {
    int status = 0;
    pid_t pid;
    time_t now = time(NULL);

    while ((pid = waitpid(-1, &status, WNOHANG)) > 0) {
        for (int i = 0; i < num_services; i++) {
            if (services[i].pid == pid) {
                services[i].pid = -1;
                if (services[i].respawn && services[i].enabled) {
                    services[i].restarts++;
                    services[i].next_restart_at = now + 1;
                }
                break;
            }
        }
    }
}

static void stop_service(Service *s) {
    s->enabled = 0;
    if (s->pid <= 0) return;

    kill(-s->pid, SIGTERM);
    kill(s->pid, SIGTERM);

    for (int i = 0; i < 15; i++) {
        reap_zombies();
        if (s->pid <= 0) return;
        usleep(100000);
    }
    if (s->pid > 0) {
        kill(-s->pid, SIGKILL);
        kill(s->pid, SIGKILL);
        reap_zombies();
    }
}

static void check_respawns(void) {
    time_t now = time(NULL);
    for (int i = 0; i < num_services; i++) {
        Service *s = &services[i];
        if (s->enabled && s->respawn && s->pid <= 0 && now >= s->next_restart_at) {
            start_service(s);
        }
    }
}

static void spawn_async(const char *cmd, const char *arg1) {
    if (access(cmd, X_OK) != 0) return;
    pid_t pid = fork();
    if (pid == 0) {
        int nullfd = open("/dev/null", O_RDWR);
        if (nullfd >= 0) {
            dup2(nullfd, STDIN_FILENO);
            dup2(nullfd, STDOUT_FILENO);
            dup2(nullfd, STDERR_FILENO);
            if (nullfd > STDERR_FILENO) close(nullfd);
        }
        char *argv[] = { (char *)cmd, (char *)arg1, NULL };
        for (int fd = 3; fd < 256; fd++) {
            close(fd);
        }
        execv(cmd, argv);
        _exit(127);
    }
}

static int create_uevent_socket(void) {
    int fd = socket(AF_NETLINK, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, NL_KOBJECT_UEVENT);
    if (fd < 0) return -1;

    struct nl_sockaddr addr;
    memset(&addr, 0, sizeof(addr));
    addr.nl_family = AF_NETLINK;
    addr.nl_pid = 0;
    addr.nl_groups = 1;

    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static void handle_uevent_socket(int uevent_fd) {
    char buf[4096];
    for (;;) {
        ssize_t len = recv(uevent_fd, buf, sizeof(buf) - 1, 0);
        if (len <= 0) break;
        buf[len] = '\0';

        const char *action = NULL;
        const char *subsystem = NULL;
        const char *modalias = NULL;
        const char *iface = NULL;
        const char *devname = NULL;

        ssize_t pos = 0;
        while (pos < len) {
            const char *line = buf + pos;
            size_t slen = strlen(line);
            if (strncmp(line, "ACTION=", 7) == 0) action = line + 7;
            else if (strncmp(line, "SUBSYSTEM=", 10) == 0) subsystem = line + 10;
            else if (strncmp(line, "MODALIAS=", 9) == 0) modalias = line + 9;
            else if (strncmp(line, "INTERFACE=", 10) == 0) iface = line + 10;
            else if (strncmp(line, "DEVNAME=", 8) == 0) devname = line + 8;
            pos += (ssize_t)slen + 1;
        }

        if (action && (strcmp(action, "add") == 0 || strcmp(action, "change") == 0)) {
            if (modalias && modalias[0] != '\0') {
                run_modprobe(modalias);
            }
            if (devname && devname[0] != '\0') {
                apply_devnode_perm(devname);
            }
            if (subsystem && strcmp(subsystem, "net") == 0 && iface && strcmp(iface, "lo") != 0) {
                spawn_async("/sbin/zyreca-net", iface);
            }
        }
    }
}

static void append_network_status(char *resp, size_t cap, int *off) {
    DIR *d = opendir("/sys/class/net");
    if (!d) return;

    int sock = socket(AF_INET, SOCK_DGRAM, 0);
    *off += snprintf(resp + *off, cap - (size_t)*off, "Network:\n");

    struct dirent *ent;
    while ((ent = readdir(d)) != NULL && *off < (int)cap - 128) {
        if (ent->d_name[0] == '.') continue;
        char opath[300], wpath[300], oper[32] = "unknown";
        snprintf(opath, sizeof(opath), "/sys/class/net/%s/operstate", ent->d_name);
        if (read_small_file(opath, oper, sizeof(oper)) == 0) {
            char *nl = strpbrk(oper, "\r\n");
            if (nl) *nl = '\0';
        }
        snprintf(wpath, sizeof(wpath), "/sys/class/net/%s/wireless", ent->d_name);
        const char *kind = (strcmp(ent->d_name, "lo") == 0) ? "loopback" :
                           (access(wpath, F_OK) == 0 ? "wifi" : "ethernet");

        char ipstr[INET_ADDRSTRLEN] = "-";
        if (sock >= 0 && strlen(ent->d_name) < IFNAMSIZ) {
            struct ifreq ifr;
            memset(&ifr, 0, sizeof(ifr));
            memcpy(ifr.ifr_name, ent->d_name, strlen(ent->d_name) + 1);
            if (ioctl(sock, SIOCGIFADDR, &ifr) == 0) {
                struct sockaddr_in *sin = (struct sockaddr_in *)&ifr.ifr_addr;
                inet_ntop(AF_INET, &sin->sin_addr, ipstr, sizeof(ipstr));
            }
        }
        *off += snprintf(resp + *off, cap - (size_t)*off,
            "  - %-10s (%-8s) state=%-7s ip=%s\n",
            ent->d_name, kind, oper, ipstr);
    }
    if (sock >= 0) close(sock);
    closedir(d);
}

static int uid_in_wheel(uid_t uid) {
    if (uid == 0) return 1;
    struct passwd *pw = getpwuid(uid);
    if (!pw) return 0;
    struct group *gr = getgrnam("wheel");
    if (!gr) return 0;
    if (pw->pw_gid == gr->gr_gid) return 1;
    int ngroups = 32;
    gid_t groups[32];
    if (getgrouplist(pw->pw_name, pw->pw_gid, groups, &ngroups) >= 0) {
        for (int i = 0; i < ngroups && i < 32; i++) {
            if (groups[i] == gr->gr_gid) return 1;
        }
    }
    if (gr->gr_mem) {
        for (int i = 0; gr->gr_mem[i]; i++) {
            if (strcmp(gr->gr_mem[i], pw->pw_name) == 0) return 1;
        }
    }
    return 0;
}

static int create_ipc_socket(void) {
    unlink(INIT_SOCK_PATH);
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", INIT_SOCK_PATH);

    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0 || listen(fd, 8) != 0) {
        close(fd);
        return -1;
    }
    chmod(INIT_SOCK_PATH, 0666);
    return fd;
}

static void handle_ipc_client(int listen_fd) {
    int cfd = accept4(listen_fd, NULL, NULL, SOCK_CLOEXEC);
    if (cfd < 0) return;

    struct ucred cred;
    socklen_t clen = sizeof(cred);
    uid_t peer_uid = (uid_t)-1;
    if (getsockopt(cfd, SOL_SOCKET, SO_PEERCRED, &cred, &clen) == 0) {
        peer_uid = cred.uid;
    }
    int is_root = (peer_uid == 0);
    int is_admin = is_root || (peer_uid != (uid_t)-1 && uid_in_wheel(peer_uid));

    char req[128];
    ssize_t n = read(cfd, req, sizeof(req) - 1);
    if (n > 0) {
        req[n] = '\0';
        char *nl = strpbrk(req, "\r\n");
        if (nl) *nl = '\0';

        if (!is_admin) {
            const char *msg = "Permission denied: requires admin (wheel) or sudo.\n";
            write(cfd, msg, strlen(msg));
            close(cfd);
            return;
        }

        int needs_root = (strncmp(req, "START ", 6) == 0 ||
                          strncmp(req, "STOP ", 5) == 0 ||
                          strncmp(req, "RESTART ", 8) == 0 ||
                          strncmp(req, "LOGS ", 5) == 0 ||
                          strcmp(req, "RELOAD") == 0 ||
                          strcmp(req, "COLDPLUG") == 0);
        if (needs_root && !is_root) {
            const char *msg = "Permission denied: run with sudo (sudo osctl ...).\n";
            write(cfd, msg, strlen(msg));
            close(cfd);
            return;
        }

        if (strcmp(req, "STATUS") == 0) {
            struct utsname u;
            struct sysinfo si;
            char host[128] = INIT_HOSTNAME_DEFAULT;
            uname(&u);
            sysinfo(&si);
            gethostname(host, sizeof(host));

            char resp[4096];
            int off = snprintf(resp, sizeof(resp),
                "%s (%s) C PID 1\n"
                "Hostname: %s\n"
                "Kernel:   %s %s (%s)\n"
                "Uptime:   %ld s\n"
                "RAM:      %lu MB total / %lu MB free\n"
                "Modules:  %d loaded\n"
                "Services:\n",
                OS_BRAND_NAME, OS_BRAND_DOMAIN,
                host, u.sysname, u.release, u.machine,
                si.uptime,
                (unsigned long)(si.totalram / (1024 * 1024)),
                (unsigned long)(si.freeram / (1024 * 1024)),
                count_loaded_modules());

            for (int i = 0; i < num_services && off < (int)sizeof(resp) - 384; i++) {
                const char *st = (services[i].pid > 0) ? "running" :
                                 (services[i].enabled ? "pending" : "stopped");
                off += snprintf(resp + off, sizeof(resp) - (size_t)off,
                    "  - %-10s state=%-7s tty=%-10s pid=%-6d restarts=%u\n",
                    services[i].name, st,
                    services[i].tty_path[0] ? services[i].tty_path : "-",
                    (int)services[i].pid,
                    services[i].restarts);
            }
            append_network_status(resp, sizeof(resp), &off);
            write(cfd, resp, (size_t)off);
        } else if (strncmp(req, "START ", 6) == 0) {
            Service *s = find_service(req + 6);
            if (!s) {
                dprintf(cfd, "Service '%s' not found.\n", req + 6);
            } else {
                s->enabled = 1;
                s->next_restart_at = 0;
                start_service(s);
                dprintf(cfd, "Started '%s' (pid=%d).\n", s->name, (int)s->pid);
            }
        } else if (strncmp(req, "STOP ", 5) == 0) {
            Service *s = find_service(req + 5);
            if (!s) {
                dprintf(cfd, "Service '%s' not found.\n", req + 5);
            } else {
                stop_service(s);
                dprintf(cfd, "Stopped '%s'.\n", s->name);
            }
        } else if (strncmp(req, "RESTART ", 8) == 0) {
            Service *s = find_service(req + 8);
            if (!s) {
                dprintf(cfd, "Service '%s' not found.\n", req + 8);
            } else {
                stop_service(s);
                s->enabled = 1;
                s->next_restart_at = 0;
                start_service(s);
                dprintf(cfd, "Restarted '%s' (pid=%d).\n", s->name, (int)s->pid);
            }
        } else if (strncmp(req, "LOGS ", 5) == 0) {
            Service *s = find_service(req + 5);
            if (!s || strchr(s->name, '/')) {
                dprintf(cfd, "Unknown service '%s'.\n", req + 5);
            } else {
                char logpath[128];
                snprintf(logpath, sizeof(logpath), "/var/log/%s.log", s->name);
                int lfd = open(logpath, O_RDONLY);
                if (lfd < 0) {
                    dprintf(cfd, "(no log entries for %s yet)\n", s->name);
                } else {
                    struct stat lst;
                    if (fstat(lfd, &lst) == 0 && lst.st_size > 4096) {
                        lseek(lfd, lst.st_size - 4096, SEEK_SET);
                    }
                    char lbuf[1024];
                    ssize_t r;
                    while ((r = read(lfd, lbuf, sizeof(lbuf))) > 0) {
                        write(cfd, lbuf, (size_t)r);
                    }
                    close(lfd);
                }
            }
        } else if (strcmp(req, "RELOAD") == 0) {
            load_services_config();
            dprintf(cfd, "Reloaded %s (%d services).\n", SERVICES_CONF_PATH, num_services);
        } else if (strcmp(req, "COLDPLUG") == 0) {
            int aliases = run_hardware_coldplug();
            dprintf(cfd, "Coldplug complete: scanned %d unique aliases, %d modules loaded.\n",
                    aliases, count_loaded_modules());
        } else if (strcmp(req, "POWEROFF") == 0) {
            const char *msg = "Shutting down system...\n";
            write(cfd, msg, strlen(msg));
            want_action = 1;
        } else if (strcmp(req, "REBOOT") == 0) {
            const char *msg = "Rebooting system...\n";
            write(cfd, msg, strlen(msg));
            want_action = 2;
        } else if (strcmp(req, "PING") == 0) {
            write(cfd, "PONG\n", 5);
        } else {
            write(cfd, "ERR unknown command\n", 20);
        }
    }
    close(cfd);
}

static void shutdown_system(int mode) {
    printf("\n[pid1] Stopping all supervised services...\n");
    for (int i = 0; i < num_services; i++) {
        services[i].enabled = 0;
        if (services[i].pid > 0) {
            kill(-services[i].pid, SIGTERM);
            kill(services[i].pid, SIGTERM);
        }
    }

    for (int i = 0; i < 15; i++) {
        reap_zombies();
        int any_alive = 0;
        for (int j = 0; j < num_services; j++) {
            if (services[j].pid > 0) any_alive = 1;
        }
        if (!any_alive) break;
        usleep(100000);
    }

    for (int i = 0; i < num_services; i++) {
        if (services[i].pid > 0) {
            kill(-services[i].pid, SIGKILL);
            kill(services[i].pid, SIGKILL);
        }
    }
    reap_zombies();

    printf("[pid1] Syncing disks and unmounting filesystems...\n");
    fflush(stdout);
    sync();
    umount2("/boot/efi", MNT_DETACH);
    umount2("/mnt/iso", MNT_DETACH);
    mount(NULL, "/", NULL, MS_REMOUNT | MS_RDONLY, NULL);
    sync();

    if (mode == 2) {
        printf("[pid1] Calling reboot(RB_AUTOBOOT).\n");
        fflush(stdout);
        reboot(RB_AUTOBOOT);
    } else {
        printf("[pid1] Calling reboot(RB_POWER_OFF).\n");
        fflush(stdout);
        reboot(RB_POWER_OFF);
    }

    for (;;) pause();
}

int main(int argc, char **argv) {
    (void)argc;
    (void)argv;

    if (getpid() != 1) {
        fprintf(stderr, "init must run as PID 1 (use osctl to control the running init).\n");
        return 1;
    }

    if (pipe2(sig_pipe, O_NONBLOCK | O_CLOEXEC) != 0) {
        fprintf(stderr, "[pid1] pipe2 failed: %s\n", strerror(errno));
    }

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = signal_handler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_RESTART;
    sigaction(SIGCHLD, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGUSR1, &sa, NULL);
    sigaction(SIGUSR2, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);

    ensure_mount("proc", "/proc", "proc", MS_NOSUID | MS_NOEXEC | MS_NODEV, NULL);
    ensure_mount("sysfs", "/sys", "sysfs", MS_NOSUID | MS_NOEXEC | MS_NODEV, NULL);
    ensure_mount("devtmpfs", "/dev", "devtmpfs", MS_NOSUID, "mode=0755");
    ensure_mount("devpts", "/dev/pts", "devpts", MS_NOSUID | MS_NOEXEC, "gid=5,mode=0620");
    ensure_mount("tmpfs", "/dev/shm", "tmpfs", MS_NOSUID | MS_NODEV, NULL);
    ensure_mount("tmpfs", "/run", "tmpfs", MS_NOSUID | MS_NODEV, "mode=0755");
    ensure_mount("tmpfs", "/tmp", "tmpfs", MS_NOSUID | MS_NODEV, "mode=1777");
    chmod("/tmp", 01777);
    mkdir_p("/home", 0755);
    mkdir_p("/root", 0700);
    mkdir_p("/var/log", 0755);

    if (access("/sys/firmware/efi/efivars", F_OK) == 0) {
        mount("efivarfs", "/sys/firmware/efi/efivars", "efivarfs",
              MS_RDONLY | MS_NOSUID | MS_NOEXEC | MS_NODEV, NULL);
    }

    if (access("/etc/fstab", R_OK) == 0) {
        pid_t mpid = fork();
        if (mpid == 0) {
            int nullfd = open("/dev/null", O_WRONLY);
            if (nullfd >= 0) {
                dup2(nullfd, STDOUT_FILENO);
                dup2(nullfd, STDERR_FILENO);
                if (nullfd > STDERR_FILENO) close(nullfd);
            }
            char *margv[] = { "/bin/mount", "-a", NULL };
            execv("/bin/mount", margv);
            _exit(127);
        }
        if (mpid > 0) {
            int st = 0;
            waitpid(mpid, &st, 0);
        }
    }

    reboot(RB_DISABLE_CAD);

    if (!cmdline_has("verbose") && !cmdline_has("debug")) {
        int pkfd = open("/proc/sys/kernel/printk", O_WRONLY);
        if (pkfd >= 0) {
            ssize_t unused = write(pkfd, "3 4 1 3\n", 8);
            (void)unused;
            close(pkfd);
        }
    }

    char host[128] = INIT_HOSTNAME_DEFAULT;
    if (read_small_file("/etc/hostname", host, sizeof(host)) == 0) {
        char *nl = strpbrk(host, "\r\n");
        if (nl) *nl = '\0';
    }
    if (host[0] == '\0') snprintf(host, sizeof(host), "%s", INIT_HOSTNAME_DEFAULT);
    sethostname(host, strlen(host));
    setup_loopback();

    int uevent_fd = create_uevent_socket();
    int aliases = run_hardware_coldplug();

    struct utsname u;
    uname(&u);
    int mods = count_loaded_modules();
    int is_uefi = (access("/sys/firmware/efi", F_OK) == 0);

    printf("\n================================================================\n");
    printf("  %s (%s)  |  Kernel %s (%s)\n", OS_BRAND_NAME, OS_BRAND_DOMAIN, u.release, u.machine);
    printf("  Firmware: %s  |  Coldplug: %d aliases / %d modules\n",
           is_uefi ? "UEFI" : "BIOS", aliases, mods);
    printf("  Tools: osctl status | zyreca-wifi | zyreca-power | zyreca-install\n");
    printf("================================================================\n\n");
    fflush(stdout);

    int ipc_fd = create_ipc_socket();

    if (cmdline_has("autotest=1")) {
        struct sysinfo si;
        sysinfo(&si);
        printf("AUTOTEST_OK: %s C PID 1 booted cleanly! (Firmware=%s, Modules=%d, RAM=%luMB)\n",
               OS_BRAND_NAME,
               is_uefi ? "UEFI" : "BIOS",
               mods,
               (unsigned long)(si.totalram / (1024 * 1024)));
        fflush(stdout);
        if (uevent_fd >= 0) close(uevent_fd);
        if (ipc_fd >= 0) close(ipc_fd);
        shutdown_system(1);
    }

    /* Enable compressed zram swap & start wired/saved-Wi-Fi DHCP asynchronously */
    spawn_async("/bin/zyreca-power", "zram-init");
    spawn_async("/sbin/zyreca-net", NULL);

    load_services_config();
    for (int i = 0; i < num_services; i++) {
        start_service(&services[i]);
    }

    for (;;) {
        if (got_sigchld) {
            got_sigchld = 0;
            reap_zombies();
        }
        if (want_action != 0) {
            if (uevent_fd >= 0) close(uevent_fd);
            if (ipc_fd >= 0) close(ipc_fd);
            shutdown_system((int)want_action);
        }
        check_respawns();

        struct pollfd fds[3];
        int nfds = 0;
        if (sig_pipe[0] >= 0) {
            fds[nfds].fd = sig_pipe[0];
            fds[nfds].events = POLLIN;
            fds[nfds].revents = 0;
            nfds++;
        }
        if (ipc_fd >= 0) {
            fds[nfds].fd = ipc_fd;
            fds[nfds].events = POLLIN;
            fds[nfds].revents = 0;
            nfds++;
        }
        if (uevent_fd >= 0) {
            fds[nfds].fd = uevent_fd;
            fds[nfds].events = POLLIN;
            fds[nfds].revents = 0;
            nfds++;
        }

        int rc = poll(fds, (nfds_t)nfds, 1000);
        if (rc > 0) {
            for (int i = 0; i < nfds; i++) {
                if ((fds[i].revents & POLLIN) == 0) continue;
                if (fds[i].fd == sig_pipe[0]) {
                    char drain[64];
                    while (read(sig_pipe[0], drain, sizeof(drain)) > 0) {}
                } else if (fds[i].fd == ipc_fd) {
                    handle_ipc_client(ipc_fd);
                } else if (fds[i].fd == uevent_fd) {
                    handle_uevent_socket(uevent_fd);
                }
            }
        }
    }

    return 0;
}
