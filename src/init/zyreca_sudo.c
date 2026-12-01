#define _GNU_SOURCE
#include <errno.h>
#include <grp.h>
#include <pwd.h>
#include <shadow.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>

#define SUDOERS_PATH "/etc/sudoers"

static void secure_zero(void *p, size_t n) {
    volatile unsigned char *vp = (volatile unsigned char *)p;
    while (n--) *vp++ = 0;
}

static void usage(const char *prog) {
    fprintf(stderr,
        "ZyrecaOS Privilege Runner (os.zyreca.com)\n"
        "Usage:\n"
        "  %s [-u user] [-i | -s] <command> [args...]\n"
        "  %s -l        Show caller sudo status\n",
        prog, prog);
}

static int user_in_group(const struct passwd *pw, const char *grp_name) {
    struct group *gr = getgrnam(grp_name);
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

/* Returns 0 = denied, 1 = allowed (password check if set), 2 = allowed NOPASSWD */
static int check_sudoers(const struct passwd *caller) {
    if (caller->pw_uid == 0) return 2;

    FILE *f = fopen(SUDOERS_PATH, "r");
    if (!f) {
        return user_in_group(caller, "wheel") ? 1 : 0;
    }

    int best = 0;
    char line[512];
    while (fgets(line, sizeof(line), f)) {
        char *p = line;
        while (*p == ' ' || *p == '\t') p++;
        if (*p == '#' || *p == '\n' || *p == '\0') continue;

        char *nl = strpbrk(p, "\r\n");
        if (nl) *nl = '\0';

        int has_nopass = (strstr(p, "NOPASSWD") != NULL);
        char *sp = strpbrk(p, " \t");
        if (sp) *sp = '\0';

        int match = 0;
        if (p[0] == '%') {
            match = user_in_group(caller, p + 1);
        } else {
            match = (strcmp(p, caller->pw_name) == 0 || strcmp(p, "ALL") == 0);
        }

        if (match) {
            int level = has_nopass ? 2 : 1;
            if (level > best) best = level;
        }
    }
    fclose(f);
    return best;
}

static int authenticate_caller(const char *caller_name, const char *fallback_pw) {
    struct spwd *sp = getspnam(caller_name);
    const char *hash = (sp && sp->sp_pwdp) ? sp->sp_pwdp : fallback_pw;

    if (!hash) return 0;
    if (hash[0] == '!' || hash[0] == '*') {
        fprintf(stderr, "sudo: account '%s' is locked.\n", caller_name);
        return 0;
    }
    /* Blank password (no password configured): allow directly */
    if (hash[0] == '\0') {
        return 1;
    }

    FILE *tty = fopen("/dev/tty", "r+");
    int fd = tty ? fileno(tty) : STDIN_FILENO;
    FILE *in = tty ? tty : stdin;
    FILE *out = tty ? tty : stderr;

    struct termios oldt, newt;
    int have_tty = (tcgetattr(fd, &oldt) == 0);

    for (int attempt = 0; attempt < 3; attempt++) {
        fprintf(out, "[sudo] password for %s: ", caller_name);
        fflush(out);

        if (have_tty) {
            newt = oldt;
            newt.c_lflag &= ~(unsigned int)ECHO;
            tcsetattr(fd, TCSANOW, &newt);
        }

        char pass[256];
        char *ok = fgets(pass, sizeof(pass), in);
        if (have_tty) {
            tcsetattr(fd, TCSANOW, &oldt);
            fputc('\n', out);
            fflush(out);
        }

        if (!ok) {
            secure_zero(pass, sizeof(pass));
            break;
        }
        char *nl = strpbrk(pass, "\r\n");
        if (nl) *nl = '\0';

        char *calc = crypt(pass, hash);
        int match = (calc && strcmp(calc, hash) == 0);
        secure_zero(pass, sizeof(pass));

        if (match) {
            if (tty) fclose(tty);
            return 1;
        }
        fprintf(stderr, "Sorry, try again.\n");
    }

    if (tty) fclose(tty);
    fprintf(stderr, "sudo: incorrect password.\n");
    return 0;
}

int main(int argc, char **argv) {
    const char *target_name = "root";
    int login_shell = 0;
    int run_shell = 0;
    int list_only = 0;
    int idx = 1;

    while (idx < argc && argv[idx][0] == '-') {
        if (strcmp(argv[idx], "--") == 0) {
            idx++;
            break;
        } else if (strcmp(argv[idx], "-u") == 0) {
            if (idx + 1 >= argc) {
                usage(argv[0]);
                return 1;
            }
            target_name = argv[++idx];
            idx++;
        } else if (strcmp(argv[idx], "-i") == 0) {
            login_shell = 1;
            idx++;
        } else if (strcmp(argv[idx], "-s") == 0) {
            run_shell = 1;
            idx++;
        } else if (strcmp(argv[idx], "-l") == 0) {
            list_only = 1;
            idx++;
        } else if (strcmp(argv[idx], "-h") == 0 || strcmp(argv[idx], "--help") == 0) {
            usage(argv[0]);
            return 0;
        } else {
            fprintf(stderr, "sudo: unknown option '%s'\n", argv[idx]);
            usage(argv[0]);
            return 1;
        }
    }

    uid_t ruid = getuid();
    struct passwd *caller = getpwuid(ruid);
    if (!caller) {
        fprintf(stderr, "sudo: unknown calling uid %u\n", (unsigned int)ruid);
        return 1;
    }

    /* Copy caller strings before further getpwnam/getgrnam calls reuse static libc buffers */
    char caller_name[64], caller_pw[256];
    snprintf(caller_name, sizeof(caller_name), "%s", caller->pw_name);
    snprintf(caller_pw, sizeof(caller_pw), "%s", caller->pw_passwd ? caller->pw_passwd : "");

    int rule = check_sudoers(caller);
    if (list_only) {
        struct spwd *sp = getspnam(caller_name);
        int has_pw = (sp && sp->sp_pwdp && sp->sp_pwdp[0] != '\0');
        printf("User: %s (uid=%u) | sudo=%s | password=%s\n",
               caller_name, (unsigned int)ruid,
               rule == 2 ? "NOPASSWD" : (rule == 1 ? "ALLOWED" : "DENIED"),
               has_pw ? "set" : "none (blank)");
        return rule ? 0 : 1;
    }

    if (!login_shell && !run_shell && idx >= argc) {
        usage(argv[0]);
        return 1;
    }

    if (geteuid() != 0) {
        fprintf(stderr, "sudo: must be installed setuid root (chmod 4755).\n");
        return 1;
    }

    if (rule == 0) {
        fprintf(stderr, "sudo: user '%s' is not in group 'wheel' or %s.\n",
                caller_name, SUDOERS_PATH);
        return 1;
    }

    if (rule == 1 && !authenticate_caller(caller_name, caller_pw)) {
        return 1;
    }

    struct passwd *target = getpwnam(target_name);
    if (!target) {
        fprintf(stderr, "sudo: unknown user '%s'\n", target_name);
        return 1;
    }

    char target_dir[256], target_shell[128], target_user[64];
    snprintf(target_user, sizeof(target_user), "%s", target->pw_name);
    snprintf(target_dir, sizeof(target_dir), "%s",
             (target->pw_dir && target->pw_dir[0]) ? target->pw_dir : "/");
    snprintf(target_shell, sizeof(target_shell), "%s",
             (target->pw_shell && target->pw_shell[0]) ? target->pw_shell : "/bin/sh");
    uid_t tuid = target->pw_uid;
    gid_t tgid = target->pw_gid;

    if (initgroups(target_user, tgid) != 0 || setgid(tgid) != 0 || setuid(tuid) != 0) {
        fprintf(stderr, "sudo: failed to switch credentials to %s: %s\n",
                target_user, strerror(errno));
        return 1;
    }

    char uidbuf[32], gidbuf[32];
    snprintf(uidbuf, sizeof(uidbuf), "%u", (unsigned int)ruid);
    snprintf(gidbuf, sizeof(gidbuf), "%u", (unsigned int)getgid());
    setenv("SUDO_USER", caller_name, 1);
    setenv("SUDO_UID", uidbuf, 1);
    setenv("SUDO_GID", gidbuf, 1);
    setenv("USER", target_user, 1);
    setenv("LOGNAME", target_user, 1);
    setenv("HOME", target_dir, 1);
    setenv("SHELL", target_shell, 1);
    if (!getenv("PATH")) {
        setenv("PATH", "/bin:/sbin:/usr/bin:/usr/sbin", 1);
    }

    if (login_shell || run_shell) {
        if (login_shell && chdir(target_dir) != 0) {
            fprintf(stderr, "sudo: chdir(%s) failed: %s\n", target_dir, strerror(errno));
        }
        char *sh_argv[] = { login_shell ? "-sh" : target_shell, NULL };
        if (idx < argc) {
            /* sudo -s cmd ... */
            char *alt_argv[] = { target_shell, "-c", argv[idx], NULL };
            if (idx + 1 == argc) {
                execv(target_shell, alt_argv);
            }
        }
        execv(target_shell, sh_argv);
        fprintf(stderr, "sudo: execv(%s) failed: %s\n", target_shell, strerror(errno));
        return 127;
    }

    execvp(argv[idx], &argv[idx]);
    fprintf(stderr, "sudo: %s: %s\n", argv[idx], strerror(errno));
    return (errno == ENOENT) ? 127 : 126;
}
