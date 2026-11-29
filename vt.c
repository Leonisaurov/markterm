#include "vt.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { S_GROUND, S_ESC, S_CSI, S_OSC };

static void append(char** buf, size_t* len, size_t* cap, const char* text, size_t n) {
    if (*len + n + 1 > *cap) {
        size_t next = (*cap + n + 64) * 2;
        char* grown = realloc(*buf, next);
        if (grown == NULL) return;
        *buf = grown;
        *cap = next;
    }
    memcpy(*buf + *len, text, n);
    *len += n;
    (*buf)[*len] = '\0';
}

static void append_fmt(char** buf, size_t* len, size_t* cap, const char* fmt, int value) {
    char tmp[64];
    int n = snprintf(tmp, sizeof(tmp), fmt, value);
    if (n > 0) append(buf, len, cap, tmp, (size_t)n);
}

void vt_init(Vt* vt, int rows, int cols) {
    memset(vt, 0, sizeof(*vt));
    vt->rows = rows > 0 && rows <= VT_MAX_ROWS ? rows : 24;
    vt->cols = cols > 0 && cols <= VT_MAX_COLS ? cols : 80;
    for (int r = 0; r < VT_MAX_ROWS; r++) {
        for (int c = 0; c < VT_MAX_COLS; c++) vt->cells[r][c].ch = ' ';
    }
}

void vt_resize(Vt* vt, int rows, int cols) {
    if (rows <= 0 || rows > VT_MAX_ROWS || cols <= 0 || cols > VT_MAX_COLS) return;
    vt->rows = rows;
    vt->cols = cols;
    if (vt->cx >= cols) vt->cx = cols - 1;
    if (vt->cy >= rows) vt->cy = rows - 1;
}

static void erase(Vt* vt, int r1, int r2, int c1, int c2) {
    for (int r = r1; r <= r2; r++) {
        for (int c = c1; c <= c2; c++) {
            vt->cells[r][c].ch = ' ';
            vt->cells[r][c].attr = 0;
        }
    }
}

static void scroll_up(Vt* vt) {
    VtCell saved[VT_MAX_COLS];
    memcpy(saved, vt->cells[0], (size_t)vt->cols * sizeof(VtCell));
    memcpy(vt->history[vt->hist_head], saved, (size_t)vt->cols * sizeof(VtCell));
    vt->hist_head = (vt->hist_head + 1) % VT_SCROLLBACK;
    if (vt->hist_count < VT_SCROLLBACK) vt->hist_count++;

    for (int r = 0; r < vt->rows - 1; r++) {
        memcpy(vt->cells[r], vt->cells[r + 1], (size_t)vt->cols * sizeof(VtCell));
    }
    erase(vt, vt->rows - 1, vt->rows - 1, 0, vt->cols - 1);
    vt->cy = vt->rows - 1;
}

static void put(Vt* vt, unsigned char ch) {
    if (vt->cx >= vt->cols) {
        vt->cx = 0;
        if (vt->cy + 1 >= vt->rows) scroll_up(vt);
        else vt->cy++;
    }
    vt->cells[vt->cy][vt->cx].ch = ch;
    vt->cells[vt->cy][vt->cx].attr = vt->attr;
    vt->cx++;
}

static void set_mark(Vt* vt, const char* text) {
    for (int i = 0; i < VT_MAX_MARKS; i++) {
        VtMark* m = &vt->marks[i];
        if (!m->active) {
            memset(m, 0, sizeof(*m));
            m->row = vt->cy;
            m->pos = -1;
            m->speed = 1;
            size_t n = strlen(text);
            if (n >= VT_MARK_TEXT) n = VT_MARK_TEXT - 1;
            memcpy(m->text, text, n);
            m->text[n] = '\0';
            m->len = (int)n;
            m->active = true;
            return;
        }
    }
}

static void csi(Vt* vt, const char* params, char final) {
    int p[8] = {0};
    int count = 0;
    const char* cur = params;
    while (*cur != '\0' && count < 8) {
        if (*cur >= '0' && *cur <= '9') p[count] = p[count] * 10 + (*cur - '0');
        else if (*cur == ';') count++;
        cur++;
    }
    if (count < 8) count++;

    int a = p[0] ? p[0] : 1;
    switch (final) {
        case 'A': vt->cy -= a; break;
        case 'B': vt->cy += a; break;
        case 'C': vt->cx += a; break;
        case 'D': vt->cx -= a; break;
        case 'H':
        case 'f': vt->cy = p[0] ? p[0] - 1 : 0;
                  vt->cx = p[1] ? p[1] - 1 : 0;
                  break;
        case 'J':
            if (p[0] == 2) erase(vt, 0, vt->rows - 1, 0, vt->cols - 1);
            else if (p[0] == 0) {
                erase(vt, vt->cy, vt->cy, vt->cx, vt->cols - 1);
                erase(vt, vt->cy + 1, vt->rows - 1, 0, vt->cols - 1);
            }
            break;
        case 'K': erase(vt, vt->cy, vt->cy, vt->cx, vt->cols - 1); break;
        case 'm':
            if (p[0] == 0) vt->attr = 0;
            else if (p[0] == 1) vt->attr |= 1 << 6;
            else if (p[0] == 4) vt->attr |= 1 << 7;
            break;
        default: break;
    }

    if (vt->cx < 0) vt->cx = 0;
    if (vt->cx >= vt->cols) vt->cx = vt->cols - 1;
    if (vt->cy < 0) vt->cy = 0;
    if (vt->cy >= vt->rows) vt->cy = vt->rows - 1;
}

void vt_feed(Vt* vt, const char* data, size_t len) {
    int state = S_GROUND;
    char params[128] = {0};
    size_t plen = 0;
    char osc[VT_MARK_TEXT + 32] = {0};
    size_t olen = 0;

    for (size_t i = 0; i < len; i++) {
        unsigned char ch = (unsigned char)data[i];
        switch (state) {
            case S_GROUND:
                if (ch == 27) state = S_ESC;
                else if (ch == '\r') vt->cx = 0;
                else if (ch == '\n' || ch == 8 || ch == 127) {
                    if (ch == '\n') {
                        if (vt->cy + 1 >= vt->rows) scroll_up(vt);
                        else vt->cy++;
                    } else if (vt->cx > 0) vt->cx--;
                } else if (ch >= 32) put(vt, ch);
                break;
            case S_ESC:
                plen = 0; params[0] = '\0';
                if (ch == '[') state = S_CSI;
                else if (ch == ']') { state = S_OSC; olen = 0; osc[0] = '\0'; }
                else state = S_GROUND;
                break;
            case S_CSI:
                if (ch >= 0x40 && ch <= 0x7e) {
                    params[plen] = '\0';
                    csi(vt, params, (char)ch);
                    state = S_GROUND;
                } else if (plen < sizeof(params) - 1) params[plen++] = (char)ch;
                break;
            case S_OSC:
                if (ch == 7 || (ch == 27 && i + 1 < len && data[i + 1] == '\\')) {
                    osc[olen] = '\0';
                    if (strncmp(osc, "9901;", 5) == 0) set_mark(vt, osc + 5);
                    if (strncmp(osc, "9902", 4) == 0) {
                        for (int m = 0; m < VT_MAX_MARKS; m++) vt->marks[m].active = false;
                    }
                    state = S_GROUND;
                } else if (olen < sizeof(osc) - 1) osc[olen++] = (char)ch;
                break;
            default: state = S_GROUND; break;
        }
    }
}

void vt_tick(Vt* vt) {
    for (int i = 0; i < VT_MAX_MARKS; i++) {
        VtMark* m = &vt->marks[i];
        if (!m->active) continue;
        m->pos += m->speed;
        if (m->pos > vt->cols) m->pos = -m->len;
    }
}

static VtCell* row_at(Vt* vt, int r) {
    if (vt->view == 0) return vt->cells[r];
    int idx = vt->hist_count - vt->view + r;
    if (idx < 0 || idx >= vt->hist_count) return NULL;
    int actual = (vt->hist_head - vt->hist_count + idx + VT_SCROLLBACK) % VT_SCROLLBACK;
    return vt->history[actual];
}

void vt_scroll(Vt* vt, int delta) {
    vt->view += delta;
    if (vt->view < 0) vt->view = 0;
    if (vt->view > vt->hist_count) vt->view = vt->hist_count;
}

char* vt_render(Vt* vt) {
    char* buf = NULL;
    size_t len = 0, cap = 0;
    append(&buf, &len, &cap, "\x1b[?25l\x1b[H", 9);
    uint16_t current_attr = UINT16_MAX;

    for (int r = 0; r < vt->rows; r++) {
        VtCell* row = row_at(vt, r);
        for (int c = 0; c < vt->cols; c++) {
            unsigned char ch = row != NULL ? row[c].ch : ' ';
            uint16_t attr = row != NULL ? row[c].attr : 0;

            // The only non-VT feature: a registered <mark> overlays its row.
            if (vt->view == 0) {
                for (int i = 0; i < VT_MAX_MARKS; i++) {
                    VtMark* m = &vt->marks[i];
                    if (!m->active || m->row != r) continue;
                    int idx = c - m->pos;
                    if (idx >= 0 && idx < m->len) {
                        ch = (unsigned char)m->text[idx];
                        attr = (1 << 6) | (1 << 7);
                    } else if (c >= m->pos && c < m->pos + m->len) {
                        ch = ' ';
                        attr = (1 << 6) | (1 << 7);
                    }
                }
            }

            if (attr != current_attr) {
                append_fmt(&buf, &len, &cap, "\x1b[0m\x1b[%dm", (attr & (1 << 6)) ? 1 : 0);
                if (attr & (1 << 7)) append(&buf, &len, &cap, "\x1b[4m", 4);
                current_attr = attr;
            }
            append(&buf, &len, &cap, (const char*)&ch, 1);
        }
        append(&buf, &len, &cap, "\x1b[K\r\n", 5);
    }
    append(&buf, &len, &cap, "\x1b[0m\x1b[?25h", 10);
    if (buf == NULL) {
        buf = malloc(1);
        if (buf != NULL) buf[0] = '\0';
    }
    return buf;
}
