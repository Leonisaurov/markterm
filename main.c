#include "pty.h"
#include "vt.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <unistd.h>

#define KEYEXPAND_VERSION "0.1.0"

static volatile sig_atomic_t resized = 1;
static int active_master_fd = -1;

static void handle_winch(int signum) {
    (void)signum;
    resized = 1;
}

static void draw(Vt* vt) {
    char* frame = vt_render(vt);
    if (frame != NULL) {
        ti_write_all(STDOUT_FILENO, frame, strlen(frame));
        free(frame);
    }
}

int main(int argc, char** argv) {
    if (argc > 1 && (strcmp(argv[1], "--version") == 0 ||
                     strcmp(argv[1], "-V") == 0)) {
        printf("markterm %s\n", KEYEXPAND_VERSION);
        return 0;
    }

    struct termios saved;
    bool have_term = ti_tty_raw(STDIN_FILENO, &saved) == 0;
    int flags = 0;
    if (have_term) {
        flags = fcntl(STDIN_FILENO, F_GETFL, 0);
        fcntl(STDIN_FILENO, F_SETFL, flags | O_NONBLOCK);
    }

    struct winsize win;
    if (ioctl(STDIN_FILENO, TIOCGWINSZ, &win) == -1) {
        memset(&win, 0, sizeof(win));
        win.ws_row = 24;
        win.ws_col = 80;
    }

    Vt vt;
    vt_init(&vt, win.ws_row, win.ws_col);

    ti_pty pty;
    ti_pty_options opts = {.termios = have_term ? &saved : NULL, .winsize = &win};
    if (ti_pty_open(&pty, &opts) == -1) {
        perror("ti_pty_open");
        return EXIT_FAILURE;
    }

    char* shell = getenv("SHELL");
    if (shell == NULL || shell[0] == '\0') shell = "/bin/sh";
    char* cmd[] = {"bash", "-l", NULL, NULL};
    if (strcmp(shell, "/bin/bash") != 0 && strcmp(shell, "bash") != 0) {
        cmd[0] = shell;
        cmd[1] = NULL;
    }
    if (argc > 1) {
        cmd[0] = argv[1];
        cmd[1] = argc > 2 ? argv[2] : NULL;
        if (argc > 3) cmd[2] = argv[3];
    }
    if (ti_pty_spawn(&pty, cmd) == -1) {
        perror("ti_pty_spawn");
        ti_pty_close(&pty);
        return EXIT_FAILURE;
    }
    active_master_fd = pty.master;
    signal(SIGWINCH, handle_winch);

    const char* enter = "\x1b[?1049h\x1b[2J\x1b[H";
    ti_write_all(STDOUT_FILENO, enter, strlen(enter));
    draw(&vt);

    char buffer[4096];
    char forward[4096];
    size_t forward_len = 0;
    int status = 0;

    for (;;) {
        if (resized) {
            resized = 0;
            if (ioctl(STDIN_FILENO, TIOCGWINSZ, &win) == 0) {
                vt_resize(&vt, win.ws_row, win.ws_col);
                ti_pty_resize(&pty, &win);
                draw(&vt);
            }
        }

        struct pollfd fds[2];
        fds[0].fd = pty.master;
        fds[0].events = POLLIN;
        fds[0].revents = 0;
        fds[1].fd = STDIN_FILENO;
        fds[1].events = POLLIN;
        fds[1].revents = 0;

        int ret = poll(fds, 2, 50);
        if (ret == -1 && errno != EINTR) break;

        if (fds[0].revents & (POLLIN | POLLHUP | POLLERR)) {
            ssize_t n = read(pty.master, buffer, sizeof(buffer));
            if (n > 0) {
                vt_feed(&vt, buffer, (size_t)n);
                draw(&vt);
            } else if (n == 0 || (n < 0 && errno != EINTR)) {
                break;
            }
        }

        if (fds[1].revents & (POLLIN | POLLHUP | POLLERR)) {
            ssize_t n = read(STDIN_FILENO, buffer, sizeof(buffer));
            if (n > 0) {
                for (ssize_t i = 0; i < n; i++) {
                    unsigned char c = (unsigned char)buffer[i];
                    if (c == 27 && i + 4 < n && memcmp(buffer + i, "\x1b[5~", 4) == 0) {
                        vt_scroll(&vt, 5);
                        draw(&vt);
                        i += 3;
                    } else if (c == 27 && i + 4 < n &&
                               memcmp(buffer + i, "\x1b[6~", 4) == 0) {
                        vt_scroll(&vt, -5);
                        draw(&vt);
                        i += 3;
                    } else if (forward_len < sizeof(forward)) {
                        forward[forward_len++] = (char)c;
                    }
                }
                if (forward_len > 0) {
                    ti_write_all(pty.master, forward, forward_len);
                    forward_len = 0;
                }
            } else {
                break;
            }
        }

        // The marquee advances even while the child is silent.
        vt_tick(&vt);
        draw(&vt);

        pid_t reaped = waitpid(pty.child, &status, WNOHANG);
        if (reaped == pty.child) {
            pty.child = -1;
            break;
        }
    }

    const char* leave = "\x1b[?1049l\x1b[0m\x1b[?25h";
    ti_write_all(STDOUT_FILENO, leave, strlen(leave));
    ti_pty_close(&pty);
    if (have_term) {
        fcntl(STDIN_FILENO, F_SETFL, flags);
        ti_tty_restore(STDIN_FILENO, &saved);
    }
    active_master_fd = -1;
    return WIFEXITED(status) ? WEXITSTATUS(status) : 0;
}
