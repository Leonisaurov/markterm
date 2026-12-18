#include "vt_internal.h"

/* From vt_core.c */
void mark_dirty_for_line(Vt* vt, int line_id);
VtCell* current(Vt* vt);
void erase(Vt* vt, int r1, int r2, int c1, int c2);
void clear_marks(Vt* vt);
void clear_marks_on_row(Vt* vt, int row);
void reset_lines(Vt* vt);
void sgr(Vt* vt, const int* p, int count);
void set_scroll_region(Vt* vt, int top, int bottom);
void scroll_region(Vt* vt, int count, bool up);
void blank_cell(Vt* vt, VtCell* cell);
void reset_attributes(Vt* vt);
void reset_state(Vt* vt);
void index_down(Vt* vt);
void reverse_index(Vt* vt);
void put_cp(Vt* vt, uint32_t cp);
void mark_dirty(Vt* vt, int row);
int next_free_id(Vt* vt);

/* From vt_elements.c */
void set_mark(Vt* vt, const char* text);
void set_separator(Vt* vt, int id);
VtMark* alloc_element(Vt* vt, int kind, int id);
void set_element_text(VtMark* m, const char* text);
VtMark* place_inline_element(Vt* vt, int kind, int id);
void show_event(Vt* vt, int line_id, const char* text, int start_col);
void dirty_modal_rows(Vt* vt);


#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { S_GROUND, S_ESC, S_CSI, S_CSI_PENDING, S_CSI_DOLLAR,
       S_OSC, S_OSC_ESC, S_CHARSET };

enum { PAL_BLK, PAL_RED, PAL_GRN, PAL_YEL, PAL_BLU, PAL_MAG, PAL_CYN, PAL_WHT };

static const uint8_t palette[16][3] = {
    {0, 0, 0}, {205, 0, 0}, {0, 205, 0}, {205, 205, 0},
    {0, 0, 205}, {205, 0, 205}, {0, 205, 205}, {229, 229, 229},
    {127, 127, 127}, {255, 0, 0}, {0, 255, 0}, {255, 255, 0},
    {0, 0, 255}, {255, 0, 255}, {0, 255, 255}, {255, 255, 255},
};


void palette256(int idx, uint8_t out[3]) {
    if (idx < 16) {
        memcpy(out, palette[idx], 3);
    } else if (idx < 232) {
        int n = idx - 16;
        int r = n / 36, g = (n % 36) / 6, b = n % 6;
        out[0] = (uint8_t)(r ? 55 + 40 * r : 0);
        out[1] = (uint8_t)(g ? 55 + 40 * g : 0);
        out[2] = (uint8_t)(b ? 55 + 40 * b : 0);
    } else {
        uint8_t gray = (uint8_t)(8 + 10 * (idx - 232));
        out[0] = out[1] = out[2] = gray;
    }
}

void reply(Vt* vt, const char* data, size_t len) {
    if (vt->reply != NULL) vt->reply(data, len, vt->reply_ctx);
}

int mode_status(Vt* vt, int mode) {
    switch (mode) {
        case 6: return vt->origin ? 1 : 0;
        case 7: return vt->autowrap ? 1 : 0;
        case 25: return vt->cursor_visible ? 1 : 0;
        case 47: case 1047: case 1049: return vt->in_alt ? 1 : 0;
        case 2004: return vt->bracketed_paste ? 1 : 0;
        case 1000: return (vt->mouse_modes & VT_MOUSE_1000) ? 1 : 0;
        case 1002: return (vt->mouse_modes & VT_MOUSE_1002) ? 1 : 0;
        case 1003: return (vt->mouse_modes & VT_MOUSE_1003) ? 1 : 0;
        case 1006: return (vt->mouse_modes & VT_MOUSE_1006) ? 1 : 0;
        default: return 2;
    }
}

static void csi(Vt* vt, const char* params, char final) {
    if (params[0] == '<' && final == 'm') return;  // mouse release, bridge handles it
    if (params[0] == '>' && final == 'm') {        // modifyOtherKeys
        int level = 0;
        sscanf(params + 1, "%*d;%d", &level);  // CSI > 4 ; Pm m
        vt->modify_other_keys = level;
        return;
    }
    int p[24] = {0};
    int count = 0;
    bool private_mode = false;
    const char* cur = params;
    if (*cur == '?') { private_mode = true; cur++; }
    while (*cur != '\0' && count < 24) {
        if (*cur >= '0' && *cur <= '9') {
            int digit = *cur - '0';
            if (p[count] <= (INT_MAX - digit) / 10) p[count] = p[count] * 10 + digit;
            else p[count] = INT_MAX;
        }
        else if (*cur == ';') count++;
        cur++;
    }
    if (count < 24) count++;

    int a = p[0] ? p[0] : 1;
    switch (final) {
        case 'A': vt->cy -= a; break;
        case 'B': vt->cy += a; break;
        case 'C': vt->cx += a; break;
        case 'D': vt->cx -= a; break;
        case 'E': vt->cy += a; vt->cx = 0; break;
        case 'F': vt->cy -= a; vt->cx = 0; break;
        case 'G': vt->cx = (p[0] ? p[0] : 1) - 1; break;
        case 'H':
        case 'f':
                  vt->cy = (p[0] ? p[0] : 1) - 1;
                  vt->cx = (p[1] ? p[1] : 1) - 1;
                  if (vt->origin) {
                      vt->cy += vt->top;
                      if (vt->cy > vt->bottom) vt->cy = vt->bottom;
                  }
                  break;
        case 'd': vt->cy = (p[0] ? p[0] : 1) - 1; break;
        case 'J':
            if (p[0] == 2 || p[0] == 3) {
                erase(vt, 0, vt->rows - 1, 0, vt->cols - 1);
                // Un clear de una app en pantalla alternativa no toca los
                // elementos de la pantalla principal.
                if (!vt->in_alt) clear_marks(vt);
                if (p[0] == 3 && !vt->in_alt) {
                    vt->hist_count = 0;
                    vt->hist_head = 0;
                    vt->view = 0;
                    reset_lines(vt);
                }
            }
            else if (p[0] == 0) {
                erase(vt, vt->cy, vt->cy, vt->cx, vt->cols - 1);
                erase(vt, vt->cy + 1, vt->rows - 1, 0, vt->cols - 1);
            } else erase(vt, 0, vt->cy, 0, vt->cols - 1);
            break;
        case 'K':
            if (p[0] == 2) {
                erase(vt, vt->cy, vt->cy, 0, vt->cols - 1);
                if (!vt->in_alt) clear_marks_on_row(vt, vt->cy);
            }
            else if (p[0] == 1) erase(vt, vt->cy, vt->cy, 0, vt->cx);
            else erase(vt, vt->cy, vt->cy, vt->cx, vt->cols - 1);
            break;
        case 'X': {
            int n = a > vt->cols - vt->cx ? vt->cols - vt->cx : a;
            if (n > 0) erase(vt, vt->cy, vt->cy, vt->cx, vt->cx + n - 1);
            break;
        }
        case 'm': sgr(vt, p, count); break;
        case 'r':
            if (!private_mode) set_scroll_region(vt, p[0] - 1, p[1] - 1);
            break;
        case 'L': {  // insert lines
            int n = a;
            if (vt->cy >= vt->top && vt->cy <= vt->bottom) {
                for (int k = 0; k < n; k++) {
                    scroll_region(vt, 1, false);
                    erase(vt, vt->cy, vt->cy, 0, vt->cols - 1);
                }
            }
            break;
        }
        case 'M': {  // delete lines
            int n = a;
            for (int k = 0; k < n && vt->cy <= vt->bottom; k++) {
                scroll_region(vt, 1, true);
            }
            break;
        }
        case '@': {  // insert characters
            int n = a > vt->cols - vt->cx ? vt->cols - vt->cx : a;
            VtCell* row = current(vt);
            for (int c = vt->cols - 1; c >= vt->cx + n; c--) row[c] = row[c - n];
            for (int c = vt->cx; c < vt->cx + n && c < vt->cols; c++) {
                blank_cell(vt, &row[c]);
            }
            break;
        }
        case 'P': {  // delete characters
            int n = a > vt->cols - vt->cx ? vt->cols - vt->cx : a;
            VtCell* row = current(vt);
            for (int c = vt->cx; c + n < vt->cols; c++) row[c] = row[c + n];
            for (int c = vt->cols - n; c < vt->cols; c++) blank_cell(vt, &row[c]);
            break;
        }
        case 'S':
        case 'T': {
            int n = a > vt->rows ? vt->rows : a;
            scroll_region(vt, n, final == 'S');
            break;
        }
        case 's':
            vt->saved_x = vt->cx;
            vt->saved_y = vt->cy;
            vt->saved_cell.attr = vt->attr;
            vt->saved_cell.fg_color = vt->fg_color;
            vt->saved_cell.bg_color = vt->bg_color;
            memcpy(vt->saved_cell.fg, vt->fg, 3);
            memcpy(vt->saved_cell.bg, vt->bg, 3);
            vt->saved_origin = vt->origin;
            break;
        case 'u':
            // CSI u restaura cursor; CSI ? u es la consulta del protocolo de
            // teclado de kitty (la envía fish al arrancar) y no debe moverlo.
            if (private_mode) break;
            vt->cx = vt->saved_x;
            vt->cy = vt->saved_y;
            vt->attr = vt->saved_cell.attr;
            vt->fg_color = vt->saved_cell.fg_color;
            vt->bg_color = vt->saved_cell.bg_color;
            memcpy(vt->fg, vt->saved_cell.fg, 3);
            memcpy(vt->bg, vt->saved_cell.bg, 3);
            vt->origin = vt->saved_origin;
            break;
        case 'h':
        case 'l': {
            bool set = (final == 'h');
            if (private_mode) {
                for (int i = 0; i < count; i++) {
                    if (p[i] == 25) vt->cursor_visible = set;
                    else if (p[i] == 7) vt->autowrap = set;
                    else if (p[i] == 6) vt->origin = set;
                    else if (p[i] == 1000 || p[i] == 1002 ||
                             p[i] == 1003 || p[i] == 1006) {
                        unsigned int flag = p[i] == 1000 ? VT_MOUSE_1000 :
                                            p[i] == 1002 ? VT_MOUSE_1002 :
                                            p[i] == 1003 ? VT_MOUSE_1003 : VT_MOUSE_1006;
                        if (set) vt->mouse_modes |= flag;
                        else vt->mouse_modes &= ~flag;
                    } else if (p[i] == 2004) vt->bracketed_paste = set;
                    else if (p[i] == 1047 || p[i] == 1049 || p[i] == 47) {
                        if (vt->in_alt != set) {
                            if (set) {
                                vt->alt_x = vt->cx;
                                vt->alt_y = vt->cy;
                                vt->cx = 0;
                                vt->cy = 0;
                                // La pantalla alternativa no tiene scrollback
                                // propio, pero el historial principal se
                                // conserva intacto: abrir Neovim no borra
                                // los elementos ni el scroll anterior.
                                vt->view = 0;
                                // La pantalla principal (y sus elementos) se
                                // conserva: al salir se restauran sus anclas.
                                memcpy(vt->alt_saved_ids, vt->line_ids,
                                       sizeof(vt->line_ids));
                                // Ids nuevos para el alt: así un elemento
                                // creado dentro de una app no colisiona con
                                // las anclas que se restauran al salir.
                                for (int r = 0; r < vt->rows; r++)
                                    vt->line_ids[r] = vt->next_line_id++;
                            } else {
                                vt->cx = vt->alt_x;
                                vt->cy = vt->alt_y;
                                vt->view = 0;
                                memcpy(vt->line_ids, vt->alt_saved_ids,
                                       sizeof(vt->line_ids));
                            }
                            vt->in_alt = set;
                            vt->dirty = true;
                            vt->force_redraw = true;
                            memset(vt->alt, 0, sizeof(vt->alt));
                            for (int r = 0; r < VT_MAX_ROWS; r++) {
                                for (int c = 0; c < VT_MAX_COLS; c++) clear_cell(&vt->alt[r][c]);
                            }
                        }
                    }
                }
            }
            break;
        }
        case 'n':
            if (p[0] == 5) {
                reply(vt, "\x1b[0n", 4);
            } else if (p[0] == 6) {
                char report[32];
                int n = snprintf(report, sizeof(report), "\x1b[%d;%dR", vt->cy + 1, vt->cx + 1);
                reply(vt, report, (size_t)n);
            }
            break;
        case 'c':
            reply(vt, private_mode ? "\x1b[?1;2c" : "\x1b[?62;1;2c",
                  private_mode ? 6 : 10);
            break;
        case 'q': {
            // DECRQSS -> DECRPM: CSI Ps;Ps$y (setting;validity).
            const char* dollar = strchr(params, '$');
            if (dollar == NULL) break;
            char query[32];
            size_t qlen = (size_t)(dollar - params);
            if (qlen >= sizeof(query)) qlen = sizeof(query) - 1;
            memcpy(query, params, qlen);
            query[qlen] = '\0';
            const char* answer;
            if (qlen == 0 || strcmp(query, "0") == 0) answer = "\x1b[0;0$y";
            else if (strstr(query, "10") != NULL || strchr(query, 'q') != NULL)
                answer = "\x1b[1;0$y";  // DECSCUSR
            else if (strchr(query, 'r') != NULL) answer = "\x1b[0;2$y";  // DECSLRM
            else if (strchr(query, 'm') != NULL) answer = "\x1b[0;0$y";  // SGR
            else if (strchr(query, '"') != NULL) answer = "\x1b[61;0$y"; // DECSCL
            else answer = "\x1b[0;2$y";
            reply(vt, answer, strlen(answer));
            break;
        }
        case 'I': vt->focused = true; break;
        case 'O': vt->focused = false; break;
        case 'g':
            if (p[0] == 3) {
                for (int c = 0; c < vt->cols; c++) vt->tabs[c] = -1;
            } else {
                vt->tabs[vt->cx] = -1;
            }
            break;
        case 'b':
            for (int k = 0; k < a && vt->last_cp != 0; k++) put_cp(vt, vt->last_cp);
            break;
        case 'p':
            if (strcmp(params, "!") == 0) {  // DECSTR
                reset_state(vt);
                reset_lines(vt);
                vt->cursor_visible = true;
                vt->autowrap = true;
                vt->origin = false;
            } else if (strchr(params, '$') != NULL) {  // DECRQM
                int mode = atoi(params + (params[0] == '?' ? 1 : 0));
                char report[32];
                int n = snprintf(report, sizeof(report), "\x1b[?%d;%d$y",
                                 mode, mode_status(vt, mode));
                if (n > 0) reply(vt, report, (size_t)n);
            }
            break;
        default: break;
    }

    if (vt->cx < 0) vt->cx = 0;
    if (vt->cx >= vt->cols) vt->cx = vt->cols - 1;
    if (vt->cy < 0) vt->cy = 0;
    if (vt->cy >= vt->rows) vt->cy = vt->rows - 1;
    mark_dirty(vt, vt->cy);
}

static void esc(Vt* vt, char final) {
    switch (final) {
        case '7':
            vt->saved_x = vt->cx;
            vt->saved_y = vt->cy;
            vt->saved_cell.attr = vt->attr;
            vt->saved_cell.fg_color = vt->fg_color;
            vt->saved_cell.bg_color = vt->bg_color;
            memcpy(vt->saved_cell.fg, vt->fg, 3);
            memcpy(vt->saved_cell.bg, vt->bg, 3);
            vt->saved_origin = vt->origin;
            break;
        case '8':
            vt->cx = vt->saved_x;
            vt->cy = vt->saved_y;
            vt->attr = vt->saved_cell.attr;
            vt->fg_color = vt->saved_cell.fg_color;
            vt->bg_color = vt->saved_cell.bg_color;
            memcpy(vt->fg, vt->saved_cell.fg, 3);
            memcpy(vt->bg, vt->saved_cell.bg, 3);
            vt->origin = vt->saved_origin;
            break;
        case 'D': index_down(vt); break;
        case 'M': reverse_index(vt); break;
        case 'c': {
            clear_marks(vt);
            vt->in_alt = false;
            vt->bracketed_paste = false;
            vt->cursor_visible = true;
            for (int r = 0; r < VT_MAX_ROWS; r++) {
                mark_dirty(vt, r);
                for (int c = 0; c < VT_MAX_COLS; c++) clear_cell(&vt->cells[r][c]);
            }
            reset_state(vt);
            reset_lines(vt);
            vt->state = S_GROUND;
            break;
        }
        case 'H':
            for (int c = 0; c < vt->cols; c++) {
                if (vt->tabs[c] < 0) { vt->tabs[c] = vt->cx; break; }
            }
            break;
        case 'Z': reply(vt, "\x1b[?62;1;2;6;9;15;22c", 20); break;
        default: break;
    }
}

static void utf8_byte(Vt* vt, unsigned char ch) {
    if (vt->utf8_need == 0) {
        if (ch < 0x80) put_cp(vt, ch);
        else if ((ch & 0xe0) == 0xc0) { vt->utf8_cp = ch & 0x1f; vt->utf8_need = 1; }
        else if ((ch & 0xf0) == 0xe0) { vt->utf8_cp = ch & 0x0f; vt->utf8_need = 2; }
        else if ((ch & 0xf8) == 0xf0) { vt->utf8_cp = ch & 0x07; vt->utf8_need = 3; }
        else put_cp(vt, 0xfffd);
        return;
    }
    if ((ch & 0xc0) != 0x80) {
        vt->utf8_need = 0;
        put_cp(vt, 0xfffd);
        put_cp(vt, ch);
        return;
    }
    vt->utf8_cp = (vt->utf8_cp << 6) | (ch & 0x3f);
    vt->utf8_need--;
    if (vt->utf8_need == 0) put_cp(vt, vt->utf8_cp);
}

int split_fields(char* s, char sep, char** out, int max) {
    int n = 0;
    out[n++] = s;
    while (n < max && (s = strchr(s, sep)) != NULL) {
        *s = '\0';
        s++;
        out[n++] = s;
    }
    return n;
}

static int osc_fields(char* s, char** out, int max) {
    return split_fields(s, ';', out, max);
}

int toast_expiry(Vt* vt, int ticks) {
    if (ticks < 1) ticks = 1;
    if (ticks > 400) ticks = 400;
    if (vt->ticks > INT_MAX - ticks) return INT_MAX;
    return vt->ticks + ticks;
}

void finish_osc(Vt* vt) {
    vt->osc[vt->olen] = '\0';
    if (strncmp(vt->osc, "9901;", 5) == 0) set_mark(vt, vt->osc + 5);
    else if (strncmp(vt->osc, "9903", 4) == 0) {
        // 9903[;<id>]: id opcional para poder cerrar el separador al relanzar.
        int id = vt->osc[4] == ';' ? atoi(vt->osc + 5) : 0;
        set_separator(vt, id);
    }
    else if (strncmp(vt->osc, "9904;", 5) == 0) {
        int cps = atoi(vt->osc + 5);
        if (cps >= 1 && cps <= 60) vt->default_cps = cps;
    } else if (strncmp(vt->osc, "9902", 4) == 0) {
        clear_marks(vt);
    } else if (strncmp(vt->osc, "9905;", 5) == 0) {
        char* f[4];
        int n = osc_fields(vt->osc + 5, f, 4);
        VtMark* m = alloc_element(vt, EL_LINK, 0);
        if (m != NULL) {
            if (n > 1) {
                size_t len = strlen(f[0]);
                if (len >= sizeof(m->url)) len = sizeof(m->url) - 1;
                memcpy(m->url, f[0], len);
                m->url[len] = '\0';
            }
            set_element_text(m, n > 1 ? f[1] : f[0]);
            if (m->url[0] != '\0') {
                // Solo el OSC8, sin etiqueta: si se incluye el texto, el host
                // lo pinta en la posición actual del cursor (no en la fila
                // del elemento) y corrompe el repintado.
                const size_t overhead = 12;  // OSC8 prefix + BEL + reset
                size_t room = sizeof(vt->link_host) - 1 - overhead;
                size_t ulen = strlen(m->url);
                if (ulen > room) ulen = room;
                int len = snprintf(vt->link_host, sizeof(vt->link_host),
                                   "\x1b]8;;%.*s\x07\x1b]8;;\x07",
                                   (int)ulen, m->url);
                if (len > 0) vt->link_host_dirty = true;
            }
        }
    } else if (strncmp(vt->osc, "9923;", 5) == 0) {
        // radio: id;label1|label2|...;selected
        char* f[5];
        int n = osc_fields(vt->osc + 5, f, 5);
        VtMark* m = find_element(vt, n > 1 ? atoi(f[0]) : 0);
        if (m == NULL || m->kind != EL_RADIO)
            m = alloc_element(vt, EL_RADIO, n > 1 ? atoi(f[0]) : 0);
        if (m != NULL && n > 2) {
            size_t len = strlen(f[1]);
            if (len >= sizeof(m->body)) len = sizeof(m->body) - 1;
            memcpy(m->body, f[1], len);
            m->body[len] = '\0';
            m->value = n > 2 ? atoi(f[2]) : 0;
            if (m->value < 0) m->value = 0;
            mark_dirty_for_line(vt, m->line_id);
            vt->dirty = true;
        }
    } else if (strncmp(vt->osc, "9925;", 5) == 0) {
        // badge: id;text;action — update in place if exists
        char* f[4];
        int n = osc_fields(vt->osc + 5, f, 4);
        VtMark* m = find_element(vt, n > 1 ? atoi(f[0]) : 0);
        if (m == NULL || m->kind != EL_BADGE) m = alloc_element(vt, EL_BADGE, n > 1 ? atoi(f[0]) : 0);
        if (m != NULL && n > 1) {
            set_element_text(m, f[1]);
            if (n > 2) {
                size_t len = strlen(f[2]);
                if (len >= sizeof(m->body)) len = sizeof(m->body) - 1;
                memcpy(m->body, f[2], len);
                m->body[len] = '\0';
            }
            mark_dirty_for_line(vt, m->line_id);
            vt->dirty = true;
        }
    } else if (strncmp(vt->osc, "9928;", 5) == 0) {
        // meter: id;label;value;max (solo lectura)
        char* f[5];
        int n = osc_fields(vt->osc + 5, f, 5);
        VtMark* m = find_element(vt, n > 1 ? atoi(f[0]) : 0);
        if (m == NULL || m->kind != EL_METER)
            m = alloc_element(vt, EL_METER, n > 1 ? atoi(f[0]) : 0);
        if (m != NULL && n > 2) {
            set_element_text(m, f[1]);
            m->max = n > 3 ? atoi(f[3]) : 100;
            if (m->max < 1) m->max = 100;
            m->value = atoi(f[2]);
            if (m->value < 0) m->value = 0;
            if (m->value > m->max) m->value = m->max;
            mark_dirty_for_line(vt, m->line_id);
            vt->dirty = true;
        }
    } else if (strncmp(vt->osc, "9936;", 5) == 0) {
        // sparkline: id;label;v1,v2,...;max. Actualiza el mismo id sin crear
        // otra fila; el historial se recorta a VT_SPARK_MAX muestras.
        char* f[7];
        int n = osc_fields(vt->osc + 5, f, 7);
        VtMark* m = find_element(vt, n > 1 ? atoi(f[0]) : 0);
        if (m == NULL || m->kind != EL_SPARKLINE)
            m = alloc_element(vt, EL_SPARKLINE, n > 1 ? atoi(f[0]) : 0);
        if (m != NULL && n > 1) {
            set_element_text(m, f[1]);
            if (n > 2) {
                int max = n > 3 ? atoi(f[3]) : 100;
                if (max < 1) max = 100;
                if (max > 1000000) max = 1000000;
                sparkline_set(m, f[2], max);
            }
            if (n > 4) {
                size_t len = strlen(f[4]);
                if (len >= sizeof(m->unit)) len = sizeof(m->unit) - 1;
                memcpy(m->unit, f[4], len);
                m->unit[len] = '\0';
            }
            mark_dirty_for_line(vt, m->line_id);
            vt->dirty = true;
        }
    } else if (strncmp(vt->osc, "9931;", 5) == 0) {
        // edittext: id;label;valor
        char* f[6];
        int n = osc_fields(vt->osc + 5, f, 6);
        VtMark* m = find_element(vt, n > 1 ? atoi(f[0]) : 0);
        if (m == NULL || m->kind != EL_EDIT)
            m = alloc_element(vt, EL_EDIT, n > 1 ? atoi(f[0]) : 0);
        if (m != NULL && n > 2) {
            set_element_text(m, f[1]);
            size_t len = strlen(f[2]);
            if (len >= sizeof(m->body)) len = sizeof(m->body) - 1;
            memcpy(m->body, f[2], len);
            m->body[len] = '\0';
            if (n > 3) {
                len = strlen(f[3]);
                if (len >= sizeof(m->action)) len = sizeof(m->action) - 1;
                memcpy(m->action, f[3], len);
                m->action[len] = '\0';
            }
            mark_dirty_for_line(vt, m->line_id);
            vt->dirty = true;
        }
    } else if (strncmp(vt->osc, "9934;", 5) == 0) {
        // text: id;texto — etiqueta estática de una línea, sin interacción.
        char* f[4];
        int n = osc_fields(vt->osc + 5, f, 4);
        VtMark* m = find_element(vt, n > 1 ? atoi(f[0]) : 0);
        if (m == NULL || m->kind != EL_TEXT)
            m = alloc_element(vt, EL_TEXT, n > 1 ? atoi(f[0]) : 0);
        if (m != NULL && n > 1) {
            set_element_text(m, f[1]);
            mark_dirty_for_line(vt, m->line_id);
            vt->dirty = true;
        }
    } else if (strncmp(vt->osc, "9937;", 5) == 0) {
        // image: id;label;path — PPM P6 local, dibujado con medios bloques.
        char* f[4];
        int n = osc_fields(vt->osc + 5, f, 4);
        int id = n > 1 ? atoi(f[0]) : 0;
        VtMark* m = find_element(vt, id);
        if (m == NULL || m->kind != EL_IMAGE)
            m = alloc_element(vt, EL_IMAGE, id);
        if (m != NULL && n > 2) {
            set_element_text(m, f[1]);
            if (image_load(vt, m, f[2])) {
                mark_dirty_for_line(vt, m->line_id);
                vt->dirty = true;
            } else if (m->image_pixels == NULL) {
                // No dejar un elemento fantasma si la carga inicial falla.
                m->active = false;
            }
        }
    } else if (strncmp(vt->osc, "9938;", 5) == 0) {
        // spinner: id;etiqueta[;estilo] — indicador animado de una línea.
        char* f[4];
        int n = osc_fields(vt->osc + 5, f, 4);
        VtMark* m = find_element(vt, n > 1 ? atoi(f[0]) : 0);
        if (m == NULL || m->kind != EL_SPINNER)
            m = alloc_element(vt, EL_SPINNER, n > 1 ? atoi(f[0]) : 0);
        if (m != NULL && n > 1) {
            set_element_text(m, f[1]);
            m->value = n > 2 ? spinner_style(f[2]) : VT_SPINNER_BRAILLE;
            mark_dirty_for_line(vt, m->line_id);
            vt->dirty = true;
        }
    } else if (strncmp(vt->osc, "9939;", 5) == 0) {
        // menu: id;etiqueta;item[=accion]~item2[=accion]...;indice
        char* f[5];
        int n = osc_fields(vt->osc + 5, f, 5);
        VtMark* m = find_element(vt, n > 1 ? atoi(f[0]) : 0);
        if (m == NULL || m->kind != EL_MENU)
            m = alloc_element(vt, EL_MENU, n > 1 ? atoi(f[0]) : 0);
        if (m != NULL && n > 2) {
            set_element_text(m, f[1]);
            size_t len = strlen(f[2]);
            if (len >= sizeof(m->body)) len = sizeof(m->body) - 1;
            memcpy(m->body, f[2], len);
            m->body[len] = '\0';
            m->value = n > 3 ? atoi(f[3]) : 0;
            int count = menu_count(m);
            if (m->value < 0) m->value = 0;
            if (count > 0 && m->value >= count) m->value = count - 1;
            mark_dirty_for_line(vt, m->line_id);
            vt->dirty = true;
        }
    } else if (strncmp(vt->osc, "9940;", 5) == 0) {
        // list: id;titulo;item1|item2|...;indice;filas_visibles
        char* f[6];
        int n = osc_fields(vt->osc + 5, f, 6);
        VtMark* m = find_element(vt, n > 1 ? atoi(f[0]) : 0);
        if (m == NULL || m->kind != EL_LIST)
            m = alloc_element(vt, EL_LIST, n > 1 ? atoi(f[0]) : 0);
        if (m != NULL && n > 2) {
            set_element_text(m, f[1]);
            list_update(vt, m, f[2], n > 3 ? atoi(f[3]) : 0,
                        n > 4 ? atoi(f[4]) : 0);
        }
    } else if (strncmp(vt->osc, "9930;", 5) == 0) {
        int t = atoi(vt->osc + 5);
        if (t < 0) t = 0;
        if (t > 2) t = 2;
        if (vt->theme != t) {
            vt->theme = t;
            for (int r = 0; r < vt->rows; r++) mark_dirty(vt, r);
            /* El tema se aplica al emitir: las celdas no cambian, pero la
             * salida sí. Fuerza un frame completo para no dejar colores
             * resueltos con el tema anterior en el shadow diferencial. */
            vt->force_redraw = true;
            vt->dirty = true;
        }
    } else if (strncmp(vt->osc, "9932;", 5) == 0) {
        // Estilo pendiente: se aplica a los elementos registrados después.
        // "9932;reset" vuelve al estilo por defecto del tema.
        char* f[4] = {NULL, NULL, NULL, NULL};
        osc_fields(vt->osc + 5, f, 4);
        VtStyle next;
        if (parse_style_fields(f, &next)) vt->reg_style = next;
        else memset(&vt->reg_style, 0, sizeof(vt->reg_style));
    } else if (strncmp(vt->osc, "9933;", 5) == 0) {
        // Cambia el estilo de un elemento ya creado. id 0 = toast activo.
        char* f[5] = {NULL, NULL, NULL, NULL, NULL};
        int n = osc_fields(vt->osc + 5, f, 5);
        int id = n > 1 ? atoi(f[0]) : 0;
        VtMark* m = id == 0 ? find_element(vt, vt->toast_id) : find_element(vt, id);
        VtStyle next;
        char* fields[3] = {f[1], f[2], f[3]};
        if (m != NULL && parse_style_fields(fields, &next)) {
            merge_style(&m->style, &next);
            mark_dirty_for_line(vt, m->line_id);
            vt->dirty = true;
        }
    } else if (strncmp(vt->osc, "9929;", 5) == 0) {
        // Acción genérica: "9929;id;action" setea action, o "9929;cmd|..." ejecuta.
        char* f[4];
        int n = osc_fields(vt->osc + 5, f, 4);
        if (n == 1 && strchr(f[0], '|') != NULL) {
            run_action(vt, NULL, f[0]);
        } else {
            VtMark* m = find_element(vt, n > 1 ? atoi(f[0]) : 0);
            if (m != NULL && n > 1) {
                size_t len = strlen(f[1]);
                if (len >= sizeof(m->action)) len = sizeof(m->action) - 1;
                memcpy(m->action, f[1], len);
                m->action[len] = '\0';
            }
        }
    } else if (strncmp(vt->osc, "9927;", 5) == 0) {
        // Grupo/panel al que pertenecen los elementos registrados a continuación.
        int g = atoi(vt->osc + 5);
        if (g < 0) g = 0;
        if (g > 100) g = 100;
        vt->reg_group = g;
    } else if (strncmp(vt->osc, "9935;", 5) == 0) {
        // Columna del siguiente elemento. Permite layouts en varias columnas.
        int x = atoi(vt->osc + 5);
        if (x < 0) x = 0;
        if (x >= vt->cols) x = vt->cols - 1;
        vt->reg_x = x;
    } else if (strncmp(vt->osc, "9907;", 5) == 0 ||
               strncmp(vt->osc, "9922;", 5) == 0) {
        char* f[4];
        int n = osc_fields(vt->osc + 5, f, 4);
        int id = n > 1 ? atoi(f[0]) : 0;
        bool update = vt->osc[3] == '2';  // 9922: actualizar por id
        VtMark* m = update ? find_element(vt, id) : NULL;
        if (m != NULL && m->kind != EL_PROGRESS) m = NULL;
        if (m == NULL) {
            // Crear: si el id ya está en uso, usar uno libre para que
            // aparezcan dos barras aunque el script repita el id.
            int new_id = find_element(vt, id) != NULL ? next_free_id(vt) : id;
            m = alloc_element(vt, EL_PROGRESS, new_id);
        } else {
            mark_dirty_for_line(vt, m->line_id);
        }
        if (m != NULL && n > 1) {
            m->value = atoi(f[1]);
            if (m->value < 0) m->value = 0;
            if (m->value > 100) m->value = 100;
            vt->last_progress_id = m->id;
            mark_dirty_for_line(vt, m->line_id);
            vt->dirty = true;
        }
    } else if (strncmp(vt->osc, "9921;", 5) == 0) {
        // Crea siempre una barra nueva con id único (nunca colisiona).
        char* f[4];
        int n = osc_fields(vt->osc + 5, f, 4);
        int id = next_free_id(vt);
        VtMark* m = id < 0 ? NULL : alloc_element(vt, EL_PROGRESS, id);
        if (m != NULL && n > 0) {
            m->value = atoi(f[0]);
            if (m->value < 0) m->value = 0;
            if (m->value > 100) m->value = 100;
            vt->last_progress_id = id;
            mark_dirty_for_line(vt, m->line_id);
            vt->dirty = true;
        }
    } else if (strncmp(vt->osc, "9908;", 5) == 0) {
        char* f[4];
        int n = osc_fields(vt->osc + 5, f, 4);
        VtMark* m = alloc_element(vt, EL_BUTTON, n > 1 ? atoi(f[0]) : 0);
        if (m != NULL && n > 1) {
            set_element_text(m, f[1]);
            if (n > 2) {
                size_t len = strlen(f[2]);
                if (len >= sizeof(m->body)) len = sizeof(m->body) - 1;
                memcpy(m->body, f[2], len);
                m->body[len] = '\0';
            }
        }
    } else if (strncmp(vt->osc, "9909;", 5) == 0) {
        char* f[4];
        int n = osc_fields(vt->osc + 5, f, 4);
        VtMark* m = find_element(vt, n > 1 ? atoi(f[0]) : 0);
        if (m != NULL && m->kind == EL_BUTTON && n > 1) m->value = atoi(f[1]);
    } else if (strncmp(vt->osc, "9906;", 5) == 0) {
        char* f[4];
        int n = osc_fields(vt->osc + 5, f, 4);
        VtMark* m = find_element(vt, n > 1 ? atoi(f[0]) : 0);
        if (m != NULL && m->kind == EL_DETAILS && n > 1) m->value = atoi(f[1]);
    } else if (strncmp(vt->osc, "9913;", 5) == 0) {
        char* f[4];
        int n = osc_fields(vt->osc + 5, f, 4);
        VtMark* m = alloc_element(vt, EL_DETAILS, n > 1 ? atoi(f[0]) : 0);
        if (m != NULL && n > 1) {
            set_element_text(m, f[1]);
            m->value = 0;  // collapsed
            if (n > 2) {
                size_t len = strlen(f[2]);
                if (len >= sizeof(m->body)) len = sizeof(m->body) - 1;
                memcpy(m->body, f[2], len);
                m->body[len] = '\0';
            }
        }
    } else if (strncmp(vt->osc, "9911;", 5) == 0 ||
               strncmp(vt->osc, "9912;", 5) == 0) {
        char* f[4];
        int kind = vt->osc[3] == '1' ? EL_INPUT : EL_DIALOG;
        int n = osc_fields(vt->osc + 5, f, 4);
        VtMark* m = alloc_element(vt, kind, n > 1 ? atoi(f[0]) : 0);
        if (m != NULL && n > 1) {
            set_element_text(m, f[1]);
            vt->modal_active = true;
            vt->modal_id = m->id;
            vt->modal_kind = kind;
            size_t len = strlen(f[1]);
            if (len >= sizeof(vt->modal_prompt)) len = sizeof(vt->modal_prompt) - 1;
            memcpy(vt->modal_prompt, f[1], len);
            vt->modal_prompt[len] = '\0';
            vt->modal_value[0] = '\0';
            vt->modal_len = 0;
            dirty_modal_rows(vt);
        }
    } else if (strncmp(vt->osc, "9914;", 5) == 0) {
        char* f[4];
        int n = osc_fields(vt->osc + 5, f, 4);
        int id = n > 1 ? atoi(f[0]) : 0;
        if (n > 1 && strcmp(f[1], "end") == 0) {
            if (vt->modal_active && vt->modal_id == id) {
                vt->modal_active = false;
                dirty_modal_rows(vt);
            }
        } else {
            VtMark* m = find_element(vt, id);
            if (m != NULL && (m->kind == EL_INPUT || m->kind == EL_DIALOG)) {
                vt->modal_active = true;
                vt->modal_id = id;
                vt->modal_kind = m->kind;
                snprintf(vt->modal_prompt, sizeof(vt->modal_prompt), "%s", m->text);
                vt->modal_value[0] = '\0';
                vt->modal_len = 0;
                dirty_modal_rows(vt);
            }
        }
    } else if (strncmp(vt->osc, "9915;", 5) == 0) {
        // checkbox: id;label;action;state
        char* f[5];
        int n = osc_fields(vt->osc + 5, f, 5);
        VtMark* m = find_element(vt, n > 1 ? atoi(f[0]) : 0);
        if (m == NULL || m->kind != EL_CHECKBOX)
            m = alloc_element(vt, EL_CHECKBOX, n > 1 ? atoi(f[0]) : 0);
        if (m != NULL && n > 1) {
            set_element_text(m, f[1]);
            if (n > 2) {
                size_t len = strlen(f[2]);
                if (len >= sizeof(m->body)) len = sizeof(m->body) - 1;
                memcpy(m->body, f[2], len);
                m->body[len] = '\0';
            }
            m->value = n > 3 ? atoi(f[3]) : 0;
            mark_dirty_for_line(vt, m->line_id);
            vt->dirty = true;
        }
    } else if (strncmp(vt->osc, "9916;", 5) == 0) {
        // select: id;label;opt1|opt2|...;selected
        char* f[5];
        int n = osc_fields(vt->osc + 5, f, 5);
        VtMark* m = find_element(vt, n > 1 ? atoi(f[0]) : 0);
        if (m == NULL || m->kind != EL_SELECT)
            m = alloc_element(vt, EL_SELECT, n > 1 ? atoi(f[0]) : 0);
        if (m != NULL && n > 2) {
            set_element_text(m, f[1]);
            size_t len = strlen(f[2]);
            if (len >= sizeof(m->body)) len = sizeof(m->body) - 1;
            memcpy(m->body, f[2], len);
            m->body[len] = '\0';
            m->value = n > 3 ? atoi(f[3]) : 0;
            if (m->value < 0) m->value = 0;
            int opts = 0;
            char fld[VT_MARK_TEXT];
            while (pipe_field(m->body, opts, fld, sizeof(fld))) opts++;
            if (opts > 0 && m->value >= opts) m->value = 0;
            mark_dirty_for_line(vt, m->line_id);
            vt->dirty = true;
        }
    } else if (strncmp(vt->osc, "9917;", 5) == 0) {
        // tabs: id;tab1|tab2|...;body1|body2|...;active[;base_grupo]
        char* f[6];
        int n = osc_fields(vt->osc + 5, f, 6);
        VtMark* m = find_element(vt, n > 1 ? atoi(f[0]) : 0);
        if (m == NULL || m->kind != EL_TABS)
            m = alloc_element(vt, EL_TABS, n > 1 ? atoi(f[0]) : 0);
        if (m != NULL && n > 2) {
            set_element_text(m, f[1]);
            size_t len = strlen(f[2]);
            if (len >= sizeof(m->body)) len = sizeof(m->body) - 1;
            memcpy(m->body, f[2], len);
            m->body[len] = '\0';
            m->value = n > 3 ? atoi(f[3]) : 0;
            m->group_base = n > 4 ? atoi(f[4]) : 0;
            mark_dirty_for_line(vt, m->line_id);
            vt->dirty = true;
        }
    } else if (strncmp(vt->osc, "9918;", 5) == 0) {
        // toast: id;text;ticks
        char* f[4];
        int n = osc_fields(vt->osc + 5, f, 4);
        VtMark* m = alloc_element(vt, EL_TOAST, n > 1 ? atoi(f[0]) : 0);
        if (m != NULL && n > 1) {
            set_element_text(m, f[1]);
            int ticks = n > 2 ? atoi(f[2]) : 40;
            int tid = next_free_id(vt);
            if (tid < 0) { m->active = false; return; }
            m->id = tid;
            m->expiry = toast_expiry(vt, ticks);
            vt->toast_id = m->id;
            for (int r = 0; r < vt->rows; r++) mark_dirty(vt, r);
            vt->dirty = true;
        }
    } else if (strncmp(vt->osc, "9919;", 5) == 0) {
        // table: id;header|header;row|row;row|row  (rows separated by ';')
        char* f[8];
        int n = osc_fields(vt->osc + 5, f, 8);
        VtMark* m = find_element(vt, n > 1 ? atoi(f[0]) : 0);
        if (m == NULL || m->kind != EL_TABLE)
            m = alloc_element(vt, EL_TABLE, n > 1 ? atoi(f[0]) : 0);
        if (m != NULL && n > 2) {
            char joined[VT_MARK_TEXT];
            size_t used = 0;
            joined[0] = '\0';
            for (int i = 2; i < n; i++) {
                size_t len = strlen(f[i]);
                size_t extra = len + (i > 2 ? 1 : 0);
                if (used + extra + 1 >= sizeof(joined)) break;
                if (i > 2) joined[used++] = ';';
                memcpy(joined + used, f[i], len);
                used += len;
                joined[used] = '\0';
            }
            set_element_text(m, f[1]);
            size_t len = strlen(joined);
            memcpy(m->body, joined, len + 1);
            m->value = 0;
            if (strchr(m->body, '~') != NULL) table_relayout(vt, m);
            else {
                mark_dirty_for_line(vt, m->line_id);
                vt->dirty = true;
            }
        }
    } else if (strncmp(vt->osc, "9920;", 5) == 0) {
        // slider: id;label;value;max
        char* f[5];
        int n = osc_fields(vt->osc + 5, f, 5);
        VtMark* m = find_element(vt, n > 1 ? atoi(f[0]) : 0);
        if (m == NULL || m->kind != EL_SLIDER)
            m = alloc_element(vt, EL_SLIDER, n > 1 ? atoi(f[0]) : 0);
        if (m != NULL && n > 2) {
            set_element_text(m, f[1]);
            m->max = n > 3 ? atoi(f[3]) : 100;
            if (m->max < 1) m->max = 100;
            m->value = atoi(f[2]);
            if (m->value < 0) m->value = 0;
            if (m->value > m->max) m->value = m->max;
            mark_dirty_for_line(vt, m->line_id);
            vt->dirty = true;
        }
    } else if (strncmp(vt->osc, "52;", 3) == 0) {
        const char* value = strchr(vt->osc + 3, ';');
        size_t sel_len = value != NULL ? (size_t)(value - (vt->osc + 3)) : 0;
        if (sel_len >= sizeof(vt->clipboard_sel)) sel_len = sizeof(vt->clipboard_sel) - 1;
        memcpy(vt->clipboard_sel, vt->osc + 3, sel_len);
        vt->clipboard_sel[sel_len] = '\0';
        value = value != NULL ? value + 1 : vt->osc + 3;
        size_t n = strlen(value);
        if (n >= sizeof(vt->clipboard)) n = sizeof(vt->clipboard) - 1;
        memcpy(vt->clipboard, value, n);
        vt->clipboard[n] = '\0';
        vt->clipboard_dirty = true;
    } else if (strncmp(vt->osc, "8;", 2) == 0) {
        const char* semi = strchr(vt->osc + 2, ';');
        const char* uri = semi != NULL ? semi + 1 : vt->osc + 2;
        size_t n = strlen(uri);
        if (n >= sizeof(vt->hyperlink)) n = sizeof(vt->hyperlink) - 1;
        memcpy(vt->hyperlink, uri, n);
        vt->hyperlink[n] = '\0';
        if (vt->hyperlink[0] != '\0') vt->attr |= VT_ATTR_UNDER;
        else vt->attr &= (uint16_t)~VT_ATTR_UNDER;
    } else if (strncmp(vt->osc, "0;", 2) == 0 || strncmp(vt->osc, "2;", 2) == 0) {
        size_t n = strlen(vt->osc + 2);
        if (n >= sizeof(vt->title)) n = sizeof(vt->title) - 1;
        memcpy(vt->title, vt->osc + 2, n);
        vt->title[n] = '\0';
        vt->title_dirty = true;
    }
    vt->state = S_GROUND;
}

void vt_feed(Vt* vt, const char* data, size_t len) {
    if (len > 0) {
        vt->dirty = true;
        mark_dirty(vt, vt->cy);
        // Large chunks can cross many rows; marking the whole (small) grid
        // once per chunk is cheaper than a check on every character.
        if (len > 64) {
            for (int r = 0; r < vt->rows; r++) mark_dirty(vt, r);
        }
    }
    for (size_t i = 0; i < len; i++) {
        unsigned char ch = (unsigned char)data[i];
        switch (vt->state) {
            case S_GROUND:
                if (ch == 27) vt->state = S_ESC;
                else if (ch == '\r') vt->cx = 0;
                else if (ch == '\n') { index_down(vt); mark_dirty(vt, vt->cy); }
                else if (ch == '\b') { if (vt->cx > 0) vt->cx--; }
                else if (ch == '\t') {
                    for (int c = vt->cx + 1; c < vt->cols; c++) {
                        if (vt->tabs[c] >= 0) { vt->cx = c; break; }
                    }
                    if (vt->cx + 1 >= vt->cols) vt->cx = vt->cols - 1;
                } else if (ch == 7) { /* BEL: ignore */ }
                else utf8_byte(vt, ch);
                break;
            case S_ESC:
                vt->plen = 0;
                vt->params[0] = '\0';
                if (ch == '[') { vt->state = S_CSI; vt->csi_saw_dollar = false; }
                else if (ch == ']') { vt->state = S_OSC; vt->olen = 0; vt->osc[0] = '\0'; }
                else if (ch == '(' || ch == ')') vt->state = S_CHARSET;
                else { esc(vt, (char)ch); vt->state = S_GROUND; }
                break;
            case S_CHARSET:
                vt->state = S_GROUND;  // consume the charset designator
                break;
            case S_CSI:
                if (ch == '$') {
                    vt->csi_saw_dollar = true;
                    if (vt->plen < sizeof(vt->params) - 1) {
                        vt->params[vt->plen++] = (char)ch;
                    }
                } else if (!vt->csi_saw_dollar &&
                           (((ch == 'r' || ch == 'm' || ch == 'q') &&
                             (vt->plen == 0 ||
                              (vt->plen == 1 && vt->params[0] == ' '))) ||
                            (ch == 'p' && vt->plen == 1 && vt->params[0] == '"'))) {
                    // A leading letter may be a DECRQSS parameter (`CSI r$q`)
                    // or a normal final (`CSI A`): decide with the next byte.
                    vt->pending_final = (char)ch;
                    vt->state = S_CSI_PENDING;
                } else if (ch >= 0x40 && ch <= 0x7e &&
                           (!vt->csi_saw_dollar || ch == 'q' || ch == 'p')) {
                    vt->params[vt->plen] = '\0';
                    csi(vt, vt->params, (char)ch);
                    vt->state = S_GROUND;
                    vt->csi_saw_dollar = false;
                } else if (vt->plen < sizeof(vt->params) - 1) {
                    vt->params[vt->plen++] = (char)ch;
                }
                break;
            case S_CSI_PENDING:
                if (ch == '$') {
                    // Wait for the next byte: '$' is a DECRQSS intermediate
                    // only if followed by q/p; otherwise it is literal text.
                    vt->dollar_pending = vt->pending_final;
                    vt->state = S_CSI_DOLLAR;
                } else {
                    vt->params[vt->plen] = '\0';
                    csi(vt, vt->params, vt->pending_final);
                    vt->state = S_GROUND;
                    vt->csi_saw_dollar = false;
                    vt_feed(vt, (const char*)&ch, 1);
                }
                break;
            case S_CSI_DOLLAR:
                if (ch == 'q' || ch == 'p') {
                    if (vt->plen < sizeof(vt->params) - 1) {
                        vt->params[vt->plen++] = vt->dollar_pending;
                    }
                    vt->params[vt->plen++] = '$';
                    vt->csi_saw_dollar = true;
                    vt->state = S_CSI;
                    vt_feed(vt, (const char*)&ch, 1);
                } else {
                    vt->params[vt->plen] = '\0';
                    csi(vt, vt->params, vt->dollar_pending);
                    vt->state = S_GROUND;
                    vt->csi_saw_dollar = false;
                    vt_feed(vt, "$", 1);
                    vt_feed(vt, (const char*)&ch, 1);
                }
                break;
            case S_OSC:
                if (ch == 7) finish_osc(vt);
                else if (ch == 27) vt->state = S_OSC_ESC;
                else if (vt->olen < sizeof(vt->osc) - 1) vt->osc[vt->olen++] = (char)ch;
                break;
            case S_OSC_ESC:
                if (ch == '\\' || ch == 7) finish_osc(vt);
                else {
                    finish_osc(vt);
                    vt_feed(vt, (const char*)&ch, 1);
                }
                break;
            default:
                vt->state = S_GROUND;
                break;
        }
    }
}

void vt_tick(Vt* vt) {
    if (vt->ticks < INT_MAX) vt->ticks++;
    video_tick(vt);
    if (vt->toast_id > 0) {
        VtMark* toast = find_element(vt, vt->toast_id);
        if (toast != NULL && toast->active && vt->ticks >= toast->expiry) {
            mark_dirty_for_line(vt, toast->line_id);
            toast->active = false;
            vt->toast_id = 0;
            for (int r = 0; r < vt->rows; r++) mark_dirty(vt, r);
            vt->dirty = true;
        }
    }
    for (int i = 0; i < vt->marks_cap; i++) {
        VtMark* m = &vt->marks[i];
        if (!m->active || !group_visible(vt, m)) continue;
        if (m->kind == EL_SPINNER) {
            // 40 ticks/s: un frame cada 4 ticks (10 fps), barato de redibujar.
            m->accum++;
            if (m->accum >= 4) {
                m->accum = 0;
                m->pos = (m->pos + 1) % spinner_frame_count(m->value);
                mark_dirty_for_line(vt, m->line_id);
                vt->dirty = true;
            }
            continue;
        }
        if (m->kind != EL_MARK) continue;
        // 40 ticks per second; move at cps cells/second without drift.
        m->accum += m->cps;
        if (m->accum >= 40) {
            m->accum -= 40;
            m->pos++;
            if (m->pos > vt->cols) m->pos = -m->len;
            mark_dirty_for_line(vt, m->line_id);
            vt->dirty = true;
        }
    }
}