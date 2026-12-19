#define _XOPEN_SOURCE 700  /* ptsname() al reabrir el slave para la shell */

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
#include <sys/types.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define MARKTERM_VERSION "1.0.0"

static bool quit_requested = false;
static volatile sig_atomic_t resized = 1;
static volatile sig_atomic_t dump_requested = 0;
static volatile sig_atomic_t pending_signal = 0;
static int active_master_fd = -1;
static bool mouse_capture = true;

/* Vt is ~5 MB (cells + alternate screen + scrollback + shadow). Keeping it
   static avoids a stack overflow on systems with a 1 MB stack limit. */
static Vt vt;

#ifdef SIGWINCH
static void handle_winch(int signum) {
    (void)signum;
    resized = 1;
}
#endif

// SIGUSR1 vuelca el estado sin cerrar la sesión: el harness puede inspeccionar
// la misma app después de cada interacción.
static void handle_dump(int signum) {
    (void)signum;
    dump_requested = 1;
}

// SIGTERM/SIGHUP salen limpiamente restaurando el terminal anfitrión; un
// SIGINT externo se reenvía al hijo como Ctrl-C (semántica de terminal).
static void handle_terminate(int signum) {
    pending_signal = signum;
}

// signal() puede usar semántica de un solo disparo (el handler vuelve a
// SIG_DFL tras la primera señal). Usar sigaction mantiene resize y volcado
// funcionando durante toda la sesión.
static void install_handler(int signum, void (*handler)(int)) {
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = handler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_RESTART;
    (void)sigaction(signum, &sa, NULL);
}

typedef struct {
    bool in_esc;
    bool paste;
    char seq[32];
    size_t len;
    int mouse_bytes; /* remaining bytes of an X10 mouse report */
    bool mouse_forward;
    bool modal_esc;
    bool modal_csi;
    bool edit_esc;   /* ESC iniciado mientras el EditText tiene el foco */
    int mouse_col, mouse_row, mouse_button;
} Input;

static void forward_to_child(char* forward, size_t* forward_len,
                             const char* data, size_t len) {
    if (*forward_len + len >= 4096) return;
    memcpy(forward + *forward_len, data, len);
    *forward_len += len;
}

static void forward_mouse(Vt* v, const char* seq, size_t len, int force_button,
                          char* forward, size_t* forward_len) {
    unsigned int modes = vt_mouse_modes(v);
    if ((modes & (VT_MOUSE_1000 | VT_MOUSE_1002 | VT_MOUSE_1003)) == 0) return;
    if (modes & VT_MOUSE_1006) {
        forward_to_child(forward, forward_len, seq, len);
        return;
    }
    // The child asked for X10 but the host sends SGR: translate.
    int button = 0, col = 0, row = 0;
    sscanf(seq + 3, "%d;%d;%d", &button, &col, &row);
    if (force_button >= 0) button = force_button;
    if (col > 222) col = 222;
    if (row > 222) row = 222;
    char x10[6] = {27, '[', 'M', (char)(button + 32),
                   (char)(col + 32), (char)(row + 32)};
    forward_to_child(forward, forward_len, x10, sizeof(x10));
}

static void vt_reply(const char* data, size_t len, void* ctx) {
    int* master = ctx;
    ti_write_all(*master, data, len);
}

static void toggle_mouse_capture(void);

static void process_input(Input* in, unsigned char c, Vt* v,
                          char* forward, size_t* forward_len) {
    // Ctrl+C (0x03) se reenvía al PTY hijo: su línea de comandos lo traduce
    // en SIGINT para el grupo en primer plano, igual que una terminal normal.
    // La salida explícita de markterm es F10.
    if (in->mouse_bytes > 0) {
        if (in->mouse_bytes == 3) {
            unsigned char button = (unsigned char)(c - 32);
            in->mouse_button = button;
            if (button == 64) vt_scroll(v, 5);
            else if (button == 65) vt_scroll(v, -5);
            if (button == 64 || button == 65) in->mouse_forward = false;
        } else if (in->mouse_bytes == 2) in->mouse_col = c - 32;
        else if (in->mouse_bytes == 1) in->mouse_row = c - 32;
        if (in->mouse_forward && *forward_len < 4096) {
            forward[(*forward_len)++] = (char)c;
        }
        in->mouse_bytes--;
        if (in->mouse_bytes == 0) {
            if (in->mouse_button == 0) {
                vt_element_click(v, in->mouse_row - 1, in->mouse_col - 1, 0);
            }
            in->mouse_forward = false;
        }
        return;
    }
    if (vt_modal_active(v)) {
        if (in->modal_esc) {
            if (in->len < sizeof(in->seq) - 1) in->seq[in->len++] = (char)c;
            if (c == '[' || c == 'O') {
                in->modal_csi = true;
                return;
            }
            if (in->modal_csi && c >= 0x20 && c <= 0x3f) return;
            in->seq[in->len] = '\0';
            bool paste_start = strcmp(in->seq, "\x1b[200~") == 0;
            bool paste_end = strcmp(in->seq, "\x1b[201~") == 0;
            in->modal_esc = false;
            in->len = 0;
            if (paste_start || paste_end) {
                in->paste = paste_start;
                return;
            }
            if (strcmp(in->seq, "\x1b[M") == 0) {
                in->mouse_bytes = 3;
                in->mouse_forward = false;
                return;
            }
            if (in->modal_csi && c >= 0x40 && c <= 0x7e) {
                if (c == 'A') vt_modal_move(v, -1);  // flecha arriba
                else if (c == 'B') vt_modal_move(v, 1);  // flecha abajo
                return;
            }
            vt_modal_feed(v, 27);               // bare ESC cancels the modal
            process_input(in, c, v, forward, forward_len);
            return;
        }
        if (c == 27) {
            in->modal_esc = true;
            in->modal_csi = false;
            in->len = 0;
            if (in->len < sizeof(in->seq) - 1) in->seq[in->len++] = (char)c;
            return;
        }
        if (in->paste) {
            vt_modal_feed(v, c);
            return;
        }
        vt_modal_feed(v, c);
        return;
    }
    if (in->in_esc) {
        if (in->len < sizeof(in->seq) - 1) in->seq[in->len++] = (char)c;
        if (in->paste && strcmp(in->seq, "\x1b[201~") == 0) {
            in->paste = false;   // bracketed paste ended: do not forward marker
            in->in_esc = false;
            in->len = 0;
            return;
        }
        // '[' and ']' are introducers, not final bytes. Treating them as
        // final broke every CSI/OSC sequence and forwarded them to the shell.
        if (c >= 0x40 && c <= 0x7e && c != '[' && c != ']') {
            in->seq[in->len] = '\0';
            // F10 sale de markterm siempre, incluso con un EditText o un
            // modal con el foco.
            if (strcmp(in->seq, "\x1b[21~") == 0) {
                quit_requested = true;
                in->in_esc = false;
                in->len = 0;
                return;
            }
            if (in->edit_esc) {
                bool csi = in->seq[0] == 27 &&
                           (in->seq[1] == '[' || in->seq[1] == ']' ||
                            in->seq[1] == 'O');
                bool mouse = (c == 'M' || c == 'm') &&
                             ((csi && in->seq[1] == '[' &&
                               strncmp(in->seq + 2, "<", 1) == 0) ||
                              strcmp(in->seq, "\x1b[M") == 0);
                bool press = c == 'M';
                in->edit_esc = false;
                if (mouse) {
                    // Solo el press sobre OTRO componente libera el foco.
                    // El release del clic que enfoca el campo no debe
                    // desenfocarlo, y el release nunca se reenvía al shell.
                    if (press) {
                        int row = 0, col = 0, button = 0;
                        if (sscanf(in->seq, "\x1b[<%d;%d;%dM",
                                   &button, &col, &row) == 3) {
                            if (!vt_element_is_edit(v, row - 1, col - 1))
                                vt_edit_feed(v, 27);
                        }
                    }
                    // no return: continúa el manejo normal de in_esc
                } else if (csi) {
                    in->in_esc = false;
                    in->len = 0;
                    return;  // secuencia VT: no cancela el EditText
                } else {
                    in->in_esc = false;
                    in->len = 0;
                    vt_edit_feed(v, 27);  // ESC suelto: cancela y reprocess
                    process_input(in, c, v, forward, forward_len);
                    return;
                }
            }
            if (strcmp(in->seq, "\x1b[24~") == 0) {  // F12
                toggle_mouse_capture();
                in->in_esc = false;
                in->len = 0;
                return;
            }
            if (strcmp(in->seq, "\x1b[17~") == 0) {  // F6: foco de teclado
                vt_focus_toggle(v);
                in->in_esc = false;
                in->len = 0;
                return;
            }
            if (vt_focus_active(v)) {
                // Flechas y Tab mueven el foco; el resto de secuencias VT
                // sigue su curso normal (scroll, mouse, etc.).
                if (strcmp(in->seq, "\x1b[A") == 0 ||
                    strcmp(in->seq, "\x1b[D") == 0 ||
                    strcmp(in->seq, "\x1b[Z") == 0) {
                    (void)vt_focus_step(v, -1);
                    in->in_esc = false;
                    in->len = 0;
                    return;
                }
                if (strcmp(in->seq, "\x1b[B") == 0 ||
                    strcmp(in->seq, "\x1b[C") == 0) {
                    (void)vt_focus_step(v, 1);
                    in->in_esc = false;
                    in->len = 0;
                    return;
                }
            }
            // PageUp/PageDown with any modifier: ESC[5~ / ESC[6~ /
            // ESC[5;2~ ... Otherwise the child shell treats them as history.
            bool page_up = in->seq[0] == 27 && in->seq[1] == '[' &&
                           in->seq[2] == '5' && c == '~';
            bool page_down = in->seq[0] == 27 && in->seq[1] == '[' &&
                             in->seq[2] == '6' && c == '~';
            bool wheel_up = c == 'M' && strncmp(in->seq, "\x1b[<64", 5) == 0;
            bool wheel_down = c == 'M' && strncmp(in->seq, "\x1b[<65", 5) == 0;
            bool x10_mouse = c == 'M' && strcmp(in->seq, "\x1b[M") == 0;

            bool consumed_scroll = false;
            if (wheel_up && strncmp(in->seq, "\x1b[<", 3) == 0 &&
                sscanf(in->seq + 3, "%*d;%d;%d", &in->mouse_col, &in->mouse_row) == 2) {
                consumed_scroll = vt_element_scroll_at(
                    v, in->mouse_row - 1, in->mouse_col - 1, 5);
            }
            if (page_up || (wheel_up && !consumed_scroll)) {
                vt_scroll(v, 5);
            } else if (page_down || wheel_down) {
                bool consumed = false;
                int col = 0, row = 0;
                if (wheel_down && strncmp(in->seq, "\x1b[<", 3) == 0 &&
                    sscanf(in->seq + 3, "%*d;%d;%d", &col, &row) == 2)
                    consumed = vt_element_scroll_at(v, row - 1, col - 1, -5);
                if (!consumed) vt_scroll(v, -5);
            } else if (x10_mouse) {
                in->mouse_bytes = 3;
                in->mouse_forward =
                    (vt_mouse_modes(v) &
                     (VT_MOUSE_1000 | VT_MOUSE_1002 | VT_MOUSE_1003)) != 0;
                if (in->mouse_forward) {
                    forward_to_child(forward, forward_len, in->seq, in->len);
                }
            } else if (c == 'M' && strncmp(in->seq, "\x1b[<", 3) == 0) {
                int button = 0, col = 0, row = 0;
                sscanf(in->seq + 3, "%d;%d;%d", &button, &col, &row);
                if ((button & 32) && (button & 3) == 0 &&
                    vt_element_drag(v, row - 1, col - 1)) {
                    // Arrastre de un slider: no se reenvía al hijo.
                } else if (vt_element_click(v, row - 1, col - 1, button)) {
                    // Element consumed the click; no mouse report to the child.
                } else {
                    forward_mouse(v, in->seq, in->len, -1, forward, forward_len);
                }
            } else if (c == 'm' && strncmp(in->seq, "\x1b[<", 3) == 0) {
                // X10 has no release bit distinction: translate as button 3.
                vt_element_mouse_release(v);
                forward_mouse(v, in->seq, in->len, 3, forward, forward_len);
            } else {
                vt_snap_to_bottom(v);
                if (strcmp(in->seq, "\x1b[200~") == 0) in->paste = true;
                else if (strcmp(in->seq, "\x1b[201~") == 0) in->paste = false;
                if (*forward_len + in->len < 4096) {
                    memcpy(forward + *forward_len, in->seq, in->len);
                    *forward_len += in->len;
                }
            }
            in->in_esc = false;
            in->len = 0;
        }
        return;
    }
    if (in->paste) {
        if (c == 27) {
            in->in_esc = true;
            in->len = 0;
            if (in->len < sizeof(in->seq) - 1) in->seq[in->len++] = (char)c;
            return;
        }
        vt_snap_to_bottom(v);
        if (*forward_len < 4096) forward[(*forward_len)++] = (char)c;
        return;
    }
    if (c == 27) {
        in->in_esc = true;
        in->edit_esc = vt_edit_active(v);
        in->len = 0;
        if (in->len < sizeof(in->seq) - 1) in->seq[in->len++] = (char)c;
        return;
    }
    if (vt_edit_active(v)) {
        vt_edit_feed(v, c);
        return;
    }
    if (vt_focus_active(v)) {
        if (c == '\r' || c == '\n') {
            (void)vt_focus_activate(v);
            return;
        }
        if (c == '\t') {
            (void)vt_focus_step(v, 1);
            return;
        }
        // Otra tecla abandona el modo foco y vuelve a la shell; así no se
        // secuestra la escritura normal.
        vt_focus_clear(v);
    }
    vt_snap_to_bottom(v);
    if (*forward_len < 4096) forward[(*forward_len)++] = (char)c;
}

// stdout puede quedar sin bloqueo si comparte la descripción de archivo con
// stdin (el harness los abre con el mismo pty). Un frame debe llegar entero:
// esperar a que el host drene en vez de abandonar y perder el resto.
static bool write_host(const char* data, size_t len) {
    size_t offset = 0;
    while (offset < len) {
        ssize_t n = write(STDOUT_FILENO, data + offset, len - offset);
        if (n > 0) {
            offset += (size_t)n;
            continue;
        }
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            struct pollfd pfd = {STDOUT_FILENO, POLLOUT, 0};
            int ready;
            do {
                ready = poll(&pfd, 1, -1);
            } while (ready < 0 && errno == EINTR);
            if (ready >= 0) continue;
        }
        return false;
    }
    return true;
}

// F12 alterna la captura de ratón. Con captura desactivada el terminal
// anfitrión vuelve a manejar el ratón y se puede seleccionar texto.
static void toggle_mouse_capture(void) {
    mouse_capture = !mouse_capture;
    const char* seq = mouse_capture
        ? "\x1b[?1000h\x1b[?1002h\x1b[?1006h"
        : "\x1b[?1000l\x1b[?1002l\x1b[?1006l";
    (void)write_host(seq, strlen(seq));
}

static void restore_host_terminal(bool have_term, int flags,
                                  const struct termios* saved) {
    if (!have_term) return;
    if (flags >= 0) (void)fcntl(STDIN_FILENO, F_SETFL, flags);
    (void)ti_tty_restore(STDIN_FILENO, saved);
}

static void graphics_host_write(const char* data, size_t len, void* ctx) {
    (void)ctx;
    (void)write_host(data, len);
}

// Cambia el modo gráfico desde la acción graphtoggle del demo. Al pasar a
// off se borran del host las imágenes ya transmitidas; al volver a kitty el
// siguiente draw() retransmite las imágenes presentes.
static void set_graphics_mode(Vt* v, int mode) {
    if (mode == VT_GRAPHICS_OFF) {
        vt_graphics_clear(v, graphics_host_write, NULL);
        v->graphics_mode = VT_GRAPHICS_OFF;
    } else {
        v->graphics_mode = VT_GRAPHICS_KITTY;
    }
}

static long long monotonic_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void draw(Vt* v) {
    const char* frame = vt_render(v);
    if (frame != NULL) {
        size_t n = strlen(frame);
        if (n > 0 && !write_host(frame, n)) {
            // El frame no llegó entero al host: el shadow ya lo da por
            // pintado, así que repintar todo en el siguiente ciclo para no
            // dejar celdas perdidas.
            v->force_redraw = true;
            v->dirty = true;
        }
    }
    // La imagen nativa va aparte del texto: se transmite/coloca solo cuando
    // cambia la imagen o su posición.
    vt_graphics_emit(v, graphics_host_write, NULL);
}

static void write_state(const char* path, Vt* v) {
    if (path == NULL) return;
    char* json = vt_dump_json(v);
    if (json == NULL) return;
    FILE* f = fopen(path, "w");
    if (f != NULL) {
        (void)fputs(json, f);
        (void)fclose(f);
    }
    free(json);
}

/* Un comando envuelto que deja elementos vivos deja el PTY sin slave: el
   master sigue abierto, así que se reabre el slave para lanzar una shell y
   que la sesión no quede congelada esperando a que el usuario salga. Devuelve
   el pid de la shell o -1 si no se pudo reabrir. */
static pid_t spawn_fallback_shell(ti_pty* pty, const struct termios* termios,
                                  const struct winsize* win) {
    if (pty == NULL || pty->master == -1) return -1;
    const char* slave_name = ptsname(pty->master);
    if (slave_name == NULL) return -1;
    int slave = open(slave_name, O_RDWR | O_NOCTTY | O_CLOEXEC);
    if (slave == -1) return -1;
    if (termios != NULL) (void)tcsetattr(slave, TCSANOW, termios);
    if (win != NULL) (void)ioctl(slave, TIOCSWINSZ, win);
    pty->slave = slave;

    char* shell = getenv("SHELL");
    if (shell == NULL || shell[0] == '\0') shell = "/bin/sh";
    /* La shell de respaldo debe quedar interactiva para no morir al primer
       EOF: en Darwin /bin/bash sin -l ni -i lee el PTY como script y sale
       al instante (Studio moría con 0 tras el toast de métricas). bash
       acepta -l y -i a la vez; zsh/fish igual. Para sh/zsh se usa -i. */
    char* cmd[4] = {shell, NULL, NULL, NULL};
    if (strcmp(shell, "/bin/bash") == 0 || strcmp(shell, "bash") == 0) {
        cmd[1] = "-l"; cmd[2] = "-i";
    } else {
        cmd[1] = "-i";
    }
    if (ti_pty_spawn(pty, cmd) == -1) {
        close(slave);
        pty->slave = -1;
        return -1;
    }
    return pty->child;
}

// El portapapeles puede originarse en salida del hijo o en un clic sobre un
// enlace; por eso se vacía una vez por iteración, después de ambas entradas.
static void flush_clipboard(Vt* v) {
    char clip[256];
    if (!vt_take_clipboard(v, clip, sizeof(clip))) return;
    char buf[320];
    int n = snprintf(buf, sizeof(buf), "\x1b]52;%s;%s\x07",
                     v->clipboard_sel, clip);
    if (n > 0) (void)write_host(buf, (size_t)n);
}

int main(int argc, char** argv) {
    bool demo = false;
    bool dump_state = false;
    const char* dump_path = NULL;
    int argi = 1;
    while (argi < argc) {
        if (strcmp(argv[argi], "--version") == 0 || strcmp(argv[argi], "-V") == 0) {
            printf("markterm %s\n", MARKTERM_VERSION);
            return 0;
        }
        if (strcmp(argv[argi], "--help") == 0 || strcmp(argv[argi], "-h") == 0) {
            printf("Uso: markterm [--demo] [--dump-state PATH] [COMANDO [ARG...]]\n"
                   "Puente PTY que añade elementos interactivos sobre escape codes.\n"
                   "Opciones: -V/--version, -h/--help, --demo, --dump-state PATH\n"
                   "MARKTERM_GRAPHICS=kitty|off fuerza/desactiva imágenes nativas.\n"
                   "F6: foco de teclado (flechas/Tab, Enter activa).\n"
                   "Si COMANDO termina y deja elementos, se abre una shell\n"
                   "debajo; F10 sale en cualquier momento. Ctrl+C interrumpe\n"
                   "el proceso en primer plano (no cierra markterm).\n"
                   "SIGUSR1 vuelca el estado a PATH sin salir.\n");
            return 0;
        }
        if (strcmp(argv[argi], "--demo") == 0) { demo = true; argi++; continue; }
        if (strcmp(argv[argi], "--dump-state") == 0) {
            if (argi + 1 >= argc) { fprintf(stderr, "--dump-state requiere PATH\n"); return 2; }
            dump_state = true; dump_path = argv[argi + 1]; argi += 2; continue;
        }
        break;
    }
    bool wrapped_command = argc > argi;

    struct termios saved;
    bool have_term = ti_tty_raw(STDIN_FILENO, &saved) == 0;
    int flags = -1;
    if (have_term) {
        flags = fcntl(STDIN_FILENO, F_GETFL, 0);
        if (flags >= 0) (void)fcntl(STDIN_FILENO, F_SETFL, flags | O_NONBLOCK);
    }

    struct winsize win;
    if (ioctl(STDIN_FILENO, TIOCGWINSZ, &win) == -1) {
        memset(&win, 0, sizeof(win));
        win.ws_row = 24;
        win.ws_col = 80;
    }

    vt_init(&vt, win.ws_row, win.ws_col);
    vt.graphics_mode = vt_graphics_detect();
    vt.graphics_mode_set = set_graphics_mode;
    vt.reply = vt_reply;

    ti_pty pty;
    ti_pty_options opts = {.termios = have_term ? &saved : NULL, .winsize = &win};
    if (ti_pty_open(&pty, &opts) == -1) {
        perror("ti_pty_open");
        restore_host_terminal(have_term, flags, &saved);
        return EXIT_FAILURE;
    }

    setenv("MARKTERM", "1", 1);  // scripts can detect the private escape environment
    char* shell = getenv("SHELL");
    if (shell == NULL || shell[0] == '\0') shell = "/bin/sh";
    char** cmd;
    if (argc > argi) {
        cmd = calloc((size_t)(argc - argi + 1), sizeof(char*));
    } else {
        cmd = calloc(3, sizeof(char*));
    }
    if (cmd == NULL) {
        fprintf(stderr, "markterm: sin memoria para los argumentos\n");
        ti_pty_close(&pty);
        restore_host_terminal(have_term, flags, &saved);
        return EXIT_FAILURE;
    }
    if (argc > argi) {
        for (int i = argi; i < argc; i++) cmd[i - argi] = argv[i];
    } else {
        cmd[0] = shell;
        if (strcmp(shell, "/bin/bash") == 0 || strcmp(shell, "bash") == 0) {
            cmd[1] = "-l";
        }
    }
    if (ti_pty_spawn(&pty, cmd) == -1) {
        perror("ti_pty_spawn");
        free(cmd);
        ti_pty_close(&pty);
        restore_host_terminal(have_term, flags, &saved);
        return EXIT_FAILURE;
    }
    free(cmd);
    active_master_fd = pty.master;
    vt.reply_ctx = &pty.master;
#ifdef SIGWINCH
    install_handler(SIGWINCH, handle_winch);
#endif
    install_handler(SIGUSR1, handle_dump);
    install_handler(SIGTERM, handle_terminate);
    install_handler(SIGHUP, handle_terminate);
    install_handler(SIGINT, handle_terminate);

    const char* speed_env = getenv("MARKTERM_SPEED");
    if (speed_env != NULL) {
        int cps = atoi(speed_env);
        if (cps >= 1 && cps <= 60) vt.default_cps = cps;
    }

    // Element events are off by default so clicks and dialog answers do not
    // print anything on the terminal. Opt in with MARKTERM_EVENTS=1.
    const char* diag_env = getenv("MARKTERM_DIAG_GEOMETRY");
    if (diag_env != NULL && diag_env[0] != '\0' && strcmp(diag_env, "0") != 0) {
        vt.diag_geometry = true;
    }

    const char* events_env = getenv("MARKTERM_EVENTS");
    if (events_env != NULL &&
        (strcmp(events_env, "1") == 0 || strcmp(events_env, "true") == 0 ||
         strcmp(events_env, "yes") == 0)) {
        vt.events_enabled = true;
    }

    if (demo) {
        // Push the shell prompt below the two demo rows.
        ti_write_all(pty.master, "\n\n", 2);
        const char* setup =
            "\x1b[1;1H\x1b]9901;MARKTERM\x07\x1b[2;1H\x1b]9903\x07\x1b[3;1H";
        vt_feed(&vt, setup, strlen(setup));
    }

    // Save the host cursor before taking over the alternate screen.
    (void)write_host("\x1b[s", 3);
    // Ask the host terminal to send wheel events to us instead of scrolling
    // its own scrollback. SGR (1006) is the modern, unambiguous format.
    const char* no_mouse = getenv("MARKTERM_NO_MOUSE");
    if (no_mouse != NULL && strcmp(no_mouse, "1") == 0) mouse_capture = false;
    const char* mouse_on = mouse_capture
        ? "\x1b[?1000h\x1b[?1002h\x1b[?1006h\x1b[?7l"
        : "\x1b[?7l";
    (void)write_host(mouse_on, strlen(mouse_on));
    const char* enter = "\x1b[?1049h\x1b[2J\x1b[H";
    (void)write_host(enter, strlen(enter));
    draw(&vt);

    char buffer[4096];
    char forward[4096];
    size_t forward_len = 0;
    Input input = {0};
    bool child_gone = false;
    int status = 0;
    // Estado del comando envuelto: la shell de respaldo lo reemplaza en
    // pty.child, pero markterm debe salir con el código del comando.
    int wrapped_status = -1;
    // 40 ticks por segundo: el reloj manda, para que una animación o un
    // VideoView corran a su velocidad real aunque el render tarde más.
    long long next_tick = monotonic_ms() + 25;

    for (;;) {
        if (resized) {
            resized = 0;
            if (ioctl(STDIN_FILENO, TIOCGWINSZ, &win) == 0) {
                vt_resize(&vt, win.ws_row, win.ws_col);
                ti_pty_resize(&pty, &win);
            }
        }

        struct pollfd fds[2 + VT_MAX_SPAWN_FDS];
        int nfds = 0;
        fds[nfds].fd = child_gone ? -1 : pty.master;
        fds[nfds].events = POLLIN;
        fds[nfds].revents = 0;
        int pty_idx = nfds++;
        fds[nfds].fd = STDIN_FILENO;
        fds[nfds].events = POLLIN;
        fds[nfds].revents = 0;
        int stdin_idx = nfds++;
        int spawn_base = nfds;
        int spawn_n = 0;
        {
            int sfds[VT_MAX_SPAWN_FDS];
            vt_collect_spawn_fds(&vt, sfds, &spawn_n, VT_MAX_SPAWN_FDS);
            for (int i = 0; i < spawn_n; i++) {
                fds[nfds].fd = sfds[i];
                fds[nfds].events = POLLIN;
                fds[nfds].revents = 0;
                nfds++;
            }
        }

        // No animation: sleep until real input arrives instead of waking
        // 40 times a second. With active marks, wake exactly at the next tick.
        int wait_ms = 1000;
        if (vt_needs_tick(&vt)) {
            long long until = next_tick - monotonic_ms();
            wait_ms = until < 0 ? 0 : (int)until;
            if (wait_ms > 25) wait_ms = 25;
        }
        int ret = poll(fds, (nfds_t)nfds, wait_ms);
        if (ret == -1 && errno != EINTR) break;

        if (pending_signal != 0) {
            int sig = (int)pending_signal;
            pending_signal = 0;
            if (sig == SIGINT) {
                if (!child_gone) (void)ti_write_all(pty.master, "\x03", 1);
            } else {
                quit_requested = true;
            }
        }

        /* Spawned actions (curl helpers, etc.) pipe OSC back to markterm. */
        vt_drain_spawn_fds(&vt);

        if (fds[pty_idx].revents & (POLLIN | POLLHUP | POLLERR)) {
            ssize_t n = read(pty.master, buffer, sizeof(buffer));
            if (n > 0) {
                vt_feed(&vt, buffer, (size_t)n);
                if (vt_take_title(&vt)) {
                    char title_buf[512];
                    int len = snprintf(title_buf, sizeof(title_buf),
                                       "\x1b]0;%s\x07", vt.title);
                    if (len > 0) {
                        (void)write_host(title_buf, (size_t)len);
                    }
                }
                char link[VT_MARK_TEXT];
                if (vt_take_link_host(&vt, link, sizeof(link))) {
                    (void)write_host(link, strlen(link));
                }
            } else if (n == 0 || (n < 0 && errno != EINTR)) {
                if (vt_has_active_marks(&vt) && !child_gone) {
                    child_gone = true;
                } else if (!child_gone) {
                    break;
                }
            }
        }

        if (fds[stdin_idx].revents & (POLLIN | POLLHUP | POLLERR)) {
            ssize_t n = read(STDIN_FILENO, buffer, sizeof(buffer));
            if (n > 0) {
                for (ssize_t i = 0; i < n; i++) {
                    unsigned char ch = (unsigned char)buffer[i];
                    // Con el comando envuelto ya terminado no hay shell a la
                    // que reenviar: q cierra la vista sin mezclarlo con un
                    // Ctrl-C. En una shell interactiva la tecla sigue normal.
                    // Un campo de texto o el modo foco también reciben la
                    // tecla: ahí q es texto normal, no una orden de salida.
                    if (child_gone && ch == 'q' && !input.in_esc &&
                        !input.paste && input.mouse_bytes == 0 &&
                        !vt_modal_active(&vt) && !vt_edit_active(&vt) &&
                        !vt_focus_active(&vt)) {
                        quit_requested = true;
                        break;
                    }
                    process_input(&input, ch, &vt, forward, &forward_len);
                }
                if (forward_len > 0 && !child_gone) {
                    ti_write_all(pty.master, forward, forward_len);
                    forward_len = 0;
                }
            } else {
                break;
            }
        }

        flush_clipboard(&vt);

        (void)spawn_base; (void)spawn_n;
        if (quit_requested) break;

        if (dump_requested) {
            dump_requested = 0;
            if (dump_state) write_state(dump_path, &vt);
        }

        // Emite solo las celdas que cambiaron, una vez por tanda de ticks.
        long long now = monotonic_ms();
        int pending = 0;
        if (now >= next_tick) {
            pending = (int)((now - next_tick) / 25) + 1;
            next_tick += (long long)pending * 25;
            if (pending > 8) {
                // Tras una pausa larga no conviene una ráfaga de ticks.
                pending = 8;
                next_tick = now + 25;
            }
            for (int i = 0; i < pending; i++) vt_tick(&vt);
        }
        // La entrada (teclado, resize) también marca filas sucias: pintar
        // sin esperar al siguiente tick mantiene la respuesta inmediata.
        if (vt.dirty) draw(&vt);

        if (pty.child > 0) {
            pid_t reaped = waitpid(pty.child, &status, WNOHANG);
            if (reaped == pty.child) {
                pty.child = -1;
                if (wrapped_command && vt_has_active_marks(&vt)) {
                    // Un script de un tiro puede dejar elementos vivos. En vez
                    // de congelar la vista hasta Ctrl+C, se lanza una shell en
                    // el mismo PTY para seguir trabajando debajo.
                    if (wrapped_status < 0) wrapped_status = status;
                    if (spawn_fallback_shell(&pty, &saved, &win) > 0) {
                        wrapped_command = false;
                        child_gone = false;
                        // Enter vacío: el eco deja la línea limpia antes del
                        // prompt de la shell nueva.
                        (void)ti_write_all(pty.master, "\n", 1);
                    } else {
                        child_gone = true;
                    }
                } else {
                    // The interactive shell exited: leave markterm with it.
                    break;
                }
            }
        }
    }

    // Leave the alternate screen and give the host its cursor back exactly
    // where it was, visible, with default attributes.
    vt_graphics_clear(&vt, graphics_host_write, NULL);
    const char* mouse_off = mouse_capture
        ? "\x1b[?7h\x1b[?1000l\x1b[?1002l\x1b[?1006l"
        : "\x1b[?7h";
    (void)write_host(mouse_off, strlen(mouse_off));
    const char* leave = "\x1b[?1049l\x1b[0m\x1b[u\x1b[?25h";
    (void)write_host(leave, strlen(leave));
    ti_pty_close(&pty);
    if (dump_state) write_state(dump_path, &vt);
    restore_host_terminal(have_term, flags, &saved);
    vt_deinit(&vt);
    active_master_fd = -1;
    if (wrapped_status >= 0) status = wrapped_status;
    return WIFEXITED(status) ? WEXITSTATUS(status) : 0;
}
