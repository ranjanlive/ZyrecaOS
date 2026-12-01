#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "ipc.h"

static void usage(const char *prog) {
    fprintf(stderr,
        "ZyrecaOS Service & Init Control (os.zyreca.com)\n"
        "Usage:\n"
        "  %s status | coldplug | reload | poweroff | reboot | ping\n"
        "  %s start|stop|restart|logs <service>\n",
        prog, prog);
}

int main(int argc, char **argv) {
    if (argc < 2 || argc > 3) {
        usage(argv[0]);
        return 1;
    }

    char cmd[128];
    if (argc == 2) {
        if (strcmp(argv[1], "status") == 0) snprintf(cmd, sizeof(cmd), "STATUS\n");
        else if (strcmp(argv[1], "coldplug") == 0) snprintf(cmd, sizeof(cmd), "COLDPLUG\n");
        else if (strcmp(argv[1], "reload") == 0) snprintf(cmd, sizeof(cmd), "RELOAD\n");
        else if (strcmp(argv[1], "poweroff") == 0) snprintf(cmd, sizeof(cmd), "POWEROFF\n");
        else if (strcmp(argv[1], "reboot") == 0) snprintf(cmd, sizeof(cmd), "REBOOT\n");
        else if (strcmp(argv[1], "ping") == 0) snprintf(cmd, sizeof(cmd), "PING\n");
        else { usage(argv[0]); return 1; }
    } else {
        if (strcmp(argv[1], "start") == 0) snprintf(cmd, sizeof(cmd), "START %.96s\n", argv[2]);
        else if (strcmp(argv[1], "stop") == 0) snprintf(cmd, sizeof(cmd), "STOP %.96s\n", argv[2]);
        else if (strcmp(argv[1], "restart") == 0) snprintf(cmd, sizeof(cmd), "RESTART %.96s\n", argv[2]);
        else if (strcmp(argv[1], "logs") == 0) snprintf(cmd, sizeof(cmd), "LOGS %.96s\n", argv[2]);
        else { usage(argv[0]); return 1; }
    }

    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) {
        perror("socket");
        return 1;
    }

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", INIT_SOCK_PATH);

    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        fprintf(stderr, "Failed to connect to %s: %s\n", INIT_SOCK_PATH, strerror(errno));
        close(fd);
        return 1;
    }

    if (write(fd, cmd, strlen(cmd)) < 0) {
        perror("write");
        close(fd);
        return 1;
    }

    char buf[1024];
    ssize_t n;
    int rc = 0;
    while ((n = read(fd, buf, sizeof(buf))) > 0) {
        if (strncmp(buf, "Permission denied", 17) == 0 || strncmp(buf, "ERR ", 4) == 0) {
            rc = 1;
        }
        fwrite(buf, 1, (size_t)n, stdout);
    }

    close(fd);
    return rc;
}
