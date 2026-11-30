#include "vt.h"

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

static void palette256(int idx, uint8_t out[3]) {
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

static void append_cp(char** buf, size_t* len, size_t* cap, uint32_t cp) {
    char encoded[4];
    size_t n = 0;
    if (cp < 0x80) {
        encoded[n++] = (char)cp;
    } else if (cp < 0x800) {
        encoded[n++] = (char)(0xc0 | (cp >> 6));
        encoded[n++] = (char)(0x80 | (cp & 0x3f));
    } else if (cp < 0x10000) {
        encoded[n++] = (char)(0xe0 | (cp >> 12));
        encoded[n++] = (char)(0x80 | ((cp >> 6) & 0x3f));
        encoded[n++] = (char)(0x80 | (cp & 0x3f));
    } else {
        encoded[n++] = (char)(0xf0 | (cp >> 18));
        encoded[n++] = (char)(0x80 | ((cp >> 12) & 0x3f));
        encoded[n++] = (char)(0x80 | ((cp >> 6) & 0x3f));
        encoded[n++] = (char)(0x80 | (cp & 0x3f));
    }
    append(buf, len, cap, encoded, n);
}

static int pct_of(int value, int max) {
    if (max <= 0 || value <= 0) return 0;
    if (value >= max) return 100;
    return (int)(((int64_t)value * 100) / max);
}

static bool group_visible(const Vt* vt, const VtMark* m) {
    return m->group == 0 || m->group == vt->active_group;
}

static int line_id_at(Vt* vt, int r);
static int decode_utf8(const char* text, uint32_t* out, int max);
static VtMark* find_element(Vt* vt, int id);
static void dirty_modal_rows(Vt* vt);
static bool in_modal(Vt* vt, int r, int c);
static bool in_toast(Vt* vt, int r, int c);
static bool overlay_click(Vt* vt, int row, int col);
static VtMark* place_inline_element(Vt* vt, int kind, int id);
static int next_free_id(Vt* vt) {
    int id = vt->next_auto_id;
    if (vt->next_auto_id < INT_MAX) vt->next_auto_id++;
    while (find_element(vt, id) != NULL) {
        if (vt->next_auto_id < INT_MAX) id = vt->next_auto_id++;
        else if (id > 1) id--;  /* saturado: busca hacia abajo, sin desbordar */
        else return -1;         /* no hay id libre */
    }
    return id;
}
static void show_event_ex(Vt* vt, int line_id, const char* text,
                          int start_col, bool force);

static void mark_dirty(Vt* vt, int row) {
    if (row >= 0 && row < VT_MAX_ROWS) vt->dirty_rows[row] = true;
}

static void mark_dirty_for_line(Vt* vt, int line_id) {
    for (int r = 0; r < vt->rows; r++) {
        if (line_id_at(vt, r) == line_id) mark_dirty(vt, r);
    }
}

static void blank_cell(Vt* vt, VtCell* cell) {
    cell->cp = ' ';
    cell->combining = 0;
    memcpy(cell->fg, vt->fg, 3);
    memcpy(cell->bg, vt->bg, 3);
    cell->attr = vt->attr;
}

static void clear_cell(VtCell* cell) {
    cell->cp = ' ';
    cell->combining = 0;
    memset(cell->fg, 0, 3);
    memset(cell->bg, 0, 3);
    cell->attr = VT_ATTR_DEF_FG | VT_ATTR_DEF_BG;
}

static void reset_attributes(Vt* vt) {
    vt->attr = VT_ATTR_DEF_FG | VT_ATTR_DEF_BG;
    memset(vt->fg, 0, 3);
    memset(vt->bg, 0, 3);
}

static void reset_lines(Vt* vt) {
    for (int r = 0; r < VT_MAX_ROWS; r++) vt->line_ids[r] = r + 1;
    vt->next_line_id = VT_MAX_ROWS + 1;
}

static void reset_state(Vt* vt) {
    reset_attributes(vt);
    vt->cx = 0;
    vt->cy = 0;
    vt->top = 0;
    vt->bottom = vt->rows - 1;
    vt->saved_x = 0;
    vt->saved_y = 0;
    vt->saved_origin = false;
    vt->autowrap = true;
    vt->origin = false;
    vt->last_cp = 0;
    clear_cell(&vt->saved_cell);
}

void vt_init(Vt* vt, int rows, int cols) {
    memset(vt, 0, sizeof(*vt));
    vt->rows = rows > 0 && rows <= VT_MAX_ROWS ? rows : 24;
    vt->cols = cols > 0 && cols <= VT_MAX_COLS ? cols : 80;
    reset_state(vt);
    reset_lines(vt);
    vt->cursor_visible = true;
    vt->default_cps = 8;
    vt->cursor_visible_last = true; /* host terminal starts with cursor shown */
    vt->cursor_shown_x = -1;
    vt->cursor_shown_y = -1;
    vt->events_enabled = false;
    vt->next_auto_id = 100000;  /* lejos de los ids de usuario */
    vt->last_progress_id = 0;
    vt->active_group = 1;  /* primer panel activo por defecto */
    vt->reg_group = 0;
    vt->theme = 0;
    vt->edit_id = 0;
    for (int r = 0; r < VT_MAX_ROWS; r++) {
        for (int c = 0; c < VT_MAX_COLS; c++) clear_cell(&vt->cells[r][c]);
    }
    for (int c = 0; c < VT_MAX_COLS; c++) vt->tabs[c] = (c % 8 == 0 && c > 0) ? c : -1;
    for (int r = 0; r < VT_MAX_ROWS; r++) {
        vt->event_start[r] = -1;
        vt->event_line[r] = -1;
    }
    vt->state = S_GROUND;
}

void vt_resize(Vt* vt, int rows, int cols) {
    if (rows <= 0 || rows > VT_MAX_ROWS || cols <= 0 || cols > VT_MAX_COLS) return;
    vt->dirty = true;
    vt->force_redraw = true;
    vt->rows = rows;
    vt->cols = cols;
    if (vt->cx >= cols) vt->cx = cols - 1;
    if (vt->cy >= rows) vt->cy = rows - 1;
    if (vt->bottom >= rows || vt->bottom < vt->top) vt->bottom = rows - 1;
    for (int i = 0; i < VT_MAX_MARKS; i++) {
        if (vt->marks[i].active && vt->marks[i].row >= rows) {
            vt->marks[i].row = rows - 1;
        }
    }
}

static VtCell* current(Vt* vt) {
    return vt->in_alt ? vt->alt[vt->cy] : vt->cells[vt->cy];
}

static void erase(Vt* vt, int r1, int r2, int c1, int c2) {
    for (int r = r1; r <= r2; r++) {
        mark_dirty(vt, r);
        VtCell* row = vt->in_alt ? vt->alt[r] : vt->cells[r];
        for (int c = c1; c <= c2; c++) clear_cell(&row[c]);
    }
}

// Inserta filas en blanco justo debajo de `at`, desplazando el contenido
// posterior hacia abajo (como un <details> que se despliega en HTML).
static int insert_blank_lines(Vt* vt, int at, int count) {
    if (at < 0 || at >= vt->rows || count <= 0) return 0;
    if (vt->view != 0) vt->view = 0;  // el modelo físico debe coincidir
    if (at + count >= vt->rows) count = vt->rows - 1 - at;
    if (count <= 0) return 0;
    VtCell (*screen)[VT_MAX_COLS] = vt->in_alt ? vt->alt : vt->cells;
    for (int r = vt->rows - 1; r >= at + 1 + count; r--) {
        memcpy(screen[r], screen[r - count], (size_t)vt->cols * sizeof(VtCell));
        vt->line_ids[r] = vt->line_ids[r - count];
        vt->event_start[r] = vt->event_start[r - count];
        vt->event_line[r] = vt->event_line[r - count];
    }
    for (int r = at + 1; r <= at + count; r++) {
        for (int c = 0; c < vt->cols; c++) clear_cell(&screen[r][c]);
        vt->line_ids[r] = vt->next_line_id++;
        vt->event_start[r] = -1;
        vt->event_line[r] = -1;
    }
    if (vt->cy > at) vt->cy += count;
    if (vt->cy >= vt->rows) vt->cy = vt->rows - 1;
    for (int i = 0; i < VT_MAX_MARKS; i++) {
        VtMark* m = &vt->marks[i];
        if (m->active && m->row > at) m->row += count;
    }
    for (int r = 0; r < vt->rows; r++) mark_dirty(vt, r);
    vt->dirty = true;
    return count;
}

static int delete_lines(Vt* vt, int at, int count) {
    if (at < 0 || at >= vt->rows || count <= 0) return 0;
    if (vt->view != 0) vt->view = 0;
    if (at + count >= vt->rows) count = vt->rows - 1 - at;
    if (count <= 0) return 0;
    VtCell (*screen)[VT_MAX_COLS] = vt->in_alt ? vt->alt : vt->cells;
    for (int r = at + 1; r + count < vt->rows; r++) {
        memcpy(screen[r], screen[r + count], (size_t)vt->cols * sizeof(VtCell));
        vt->line_ids[r] = vt->line_ids[r + count];
        vt->event_start[r] = vt->event_start[r + count];
        vt->event_line[r] = vt->event_line[r + count];
    }
    for (int r = vt->rows - count; r < vt->rows; r++) {
        for (int c = 0; c < vt->cols; c++) clear_cell(&screen[r][c]);
        vt->line_ids[r] = vt->next_line_id++;
        vt->event_start[r] = -1;
        vt->event_line[r] = -1;
    }
    if (vt->cy > at + count) vt->cy -= count;
    for (int i = 0; i < VT_MAX_MARKS; i++) {
        VtMark* m = &vt->marks[i];
        if (m->active && m->row > at + count) m->row -= count;
    }
    for (int r = 0; r < vt->rows; r++) mark_dirty(vt, r);
    vt->dirty = true;
    return count;
}

static void write_text_row(Vt* vt, int r, const char* text, uint16_t attr) {
    if (r < 0 || r >= vt->rows) return;
    uint32_t cps[VT_MAX_COLS];
    int count = decode_utf8(text, cps, VT_MAX_COLS);
    VtCell (*screen)[VT_MAX_COLS] = vt->in_alt ? vt->alt : vt->cells;
    for (int c = 0; c < vt->cols; c++) {
        blank_cell(vt, &screen[r][c]);
        screen[r][c].cp = c < count ? cps[c] : ' ';
        screen[r][c].attr = attr;
    }
}

static void scroll_region(Vt* vt, int count, bool up) {
    if (count <= 0 || vt->bottom <= vt->top) return;

    for (int r = vt->top; r <= vt->bottom; r++) {
        mark_dirty(vt, r);
        vt->event_line[r] = -1;  // la fila física cambia de line_id
    }
    for (int n = 0; n < count; n++) {
        // Each scrolled-off line keeps its identity in the scrollback.
        if (up && !vt->in_alt && vt->top == 0) {
            memcpy(vt->history[vt->hist_head], vt->cells[0],
                   (size_t)vt->cols * sizeof(VtCell));
            vt->history_line_ids[vt->hist_head] = vt->line_ids[0];
            vt->hist_head = (vt->hist_head + 1) % VT_SCROLLBACK;
            if (vt->hist_count < VT_SCROLLBACK) vt->hist_count++;
        }

        for (int r = vt->top; r < vt->bottom; r++) {
            VtCell* a = vt->in_alt ? vt->alt[r] : vt->cells[r];
            VtCell* b = vt->in_alt ? vt->alt[r + 1] : vt->cells[r + 1];
            if (up) memcpy(a, b, (size_t)vt->cols * sizeof(VtCell));
            else memcpy(b, a, (size_t)vt->cols * sizeof(VtCell));
            vt->line_ids[up ? r : r + 1] = vt->line_ids[up ? r + 1 : r];
        }

        int edge = up ? vt->bottom : vt->top;
        VtCell* edge_row = vt->in_alt ? vt->alt[edge] : vt->cells[edge];
        for (int c = 0; c < vt->cols; c++) clear_cell(&edge_row[c]);
        vt->line_ids[edge] = vt->next_line_id++;

        // Marks are attached to line_id, not to a screen row: keep them
        // active so they reappear when their line is visible in scrollback.
        for (int m = 0; m < VT_MAX_MARKS; m++) {
            VtMark* mark = &vt->marks[m];
            if (!mark->active) continue;
            mark->row += up ? -1 : 1;
            if (mark->row < 0) mark->row = 0;
            if (mark->row >= vt->rows) mark->row = vt->rows - 1;
        }
    }
}

static void index_down(Vt* vt) {
    if (vt->cy == vt->bottom) scroll_region(vt, 1, true);
    else if (vt->cy < vt->rows - 1) vt->cy++;
}

static void reverse_index(Vt* vt) {
    if (vt->cy == vt->top) scroll_region(vt, 1, false);
    else if (vt->cy > 0) vt->cy--;
}

static bool is_wide(uint32_t cp) {
    return (cp >= 0x1100 && cp <= 0x115f) ||
           (cp >= 0x2e80 && cp <= 0xa4cf) ||
           (cp >= 0xac00 && cp <= 0xd7a3) ||
           (cp >= 0xf900 && cp <= 0xfaff) ||
           (cp >= 0xfe30 && cp <= 0xfe6f) ||
           (cp >= 0xff00 && cp <= 0xff60) ||
           (cp >= 0x1f300 && cp <= 0x1faff);
}

static bool is_combining(uint32_t cp) {
    return (cp >= 0x0300 && cp <= 0x036f) || (cp >= 0x0483 && cp <= 0x0489) ||
           (cp >= 0x0591 && cp <= 0x05bd) || (cp >= 0x1ab0 && cp <= 0x1aff) ||
           (cp >= 0x1dc0 && cp <= 0x1dff) || (cp >= 0x20d0 && cp <= 0x20ff) ||
           (cp >= 0xfe20 && cp <= 0xfe2f);
}

static void put_cp(Vt* vt, uint32_t cp) {
    if (is_combining(cp) && vt->cx > 0) {
        current(vt)[vt->cx - 1].combining = cp;
        return;
    }
    if (vt->cx >= vt->cols) {
        if (vt->autowrap) {
            vt->cx = 0;
            index_down(vt);
            mark_dirty(vt, vt->cy);
        } else {
            vt->cx = vt->cols - 1;
        }
    }
    if (!vt->autowrap && vt->cx >= vt->cols) vt->cx = vt->cols - 1;
    VtCell* row = current(vt);
    blank_cell(vt, &row[vt->cx]);
    row[vt->cx].cp = cp;
    row[vt->cx].attr |= is_wide(cp) ? VT_ATTR_WIDE : 0;
    vt->last_cp = cp;
    vt->cx++;
    if (is_wide(cp) && vt->cx < vt->cols) {
        blank_cell(vt, &row[vt->cx]);
        row[vt->cx].cp = 0;
        row[vt->cx].attr |= VT_ATTR_WIDE;
        vt->cx++;
    }
    if (!vt->autowrap && vt->cx >= vt->cols) vt->cx = vt->cols - 1;
}

static int decode_utf8(const char* text, uint32_t* out, int max) {
    int n = 0;
    const unsigned char* p = (const unsigned char*)text;
    while (*p != '\0' && (out == NULL || n < max)) {
        uint32_t cp;
        int extra;
        if (*p < 0x80) { cp = *p++; extra = 0; }
        else if ((*p & 0xe0) == 0xc0) { cp = *p++ & 0x1f; extra = 1; }
        else if ((*p & 0xf0) == 0xe0) { cp = *p++ & 0x0f; extra = 2; }
        else if ((*p & 0xf8) == 0xf0) { cp = *p++ & 0x07; extra = 3; }
        else { p++; if (out != NULL) out[n] = 0xfffd; n++; continue; }
        for (int k = 0; k < extra && *p != '\0'; k++) cp = (cp << 6) | (*p++ & 0x3f);
        if (out != NULL) out[n] = cp;
        n++;
    }
    return n;
}

static void set_mark(Vt* vt, const char* text) {
    for (int i = 0; i < VT_MAX_MARKS; i++) {
        VtMark* m = &vt->marks[i];
        if (!m->active) {
            memset(m, 0, sizeof(*m));
            m->row = vt->cy;
            m->line_id = vt->line_ids[vt->cy];
            m->group = vt->reg_group;
            m->kind = EL_MARK;
            mark_dirty(vt, vt->cy);
            m->pos = 0;
            m->cps = vt->default_cps > 0 ? vt->default_cps : 8;
            m->accum = 0;
            size_t bytes = strlen(text);
            if (bytes >= VT_MARK_TEXT) bytes = VT_MARK_TEXT - 1;
            memcpy(m->text, text, bytes);
            m->text[bytes] = '\0';
            m->len = decode_utf8(m->text, m->codepoints, VT_MARK_TEXT);
            m->active = true;
            return;
        }
    }
}

static VtMark* alloc_element(Vt* vt, int kind, int id) {
    for (int i = 0; i < VT_MAX_MARKS; i++) {
        VtMark* m = &vt->marks[i];
        if (!m->active) {
            memset(m, 0, sizeof(*m));
            m->row = vt->cy;
            m->line_id = vt->line_ids[vt->cy];
            m->kind = kind;
            m->id = id;
            m->group = vt->reg_group;
            m->value = 1;
            m->active = true;
            mark_dirty(vt, vt->cy);
            return m;
        }
    }
    return NULL;
}

static void set_element_text(VtMark* m, const char* text) {
    size_t n = strlen(text);
    if (n >= VT_MARK_TEXT) n = VT_MARK_TEXT - 1;
    memcpy(m->text, text, n);
    m->text[n] = '\0';
    m->len = decode_utf8(m->text, m->codepoints, VT_MARK_TEXT);
}

static VtMark* find_element(Vt* vt, int id) {
    for (int i = 0; i < VT_MAX_MARKS; i++) {
        if (vt->marks[i].active && vt->marks[i].id == id) return &vt->marks[i];
    }
    return NULL;
}

static void set_separator(Vt* vt) {
    for (int i = 0; i < VT_MAX_MARKS; i++) {
        VtMark* m = &vt->marks[i];
        if (!m->active) {
            memset(m, 0, sizeof(*m));
            m->row = vt->cy;
            m->line_id = vt->line_ids[vt->cy];
            m->kind = EL_HR;
            mark_dirty(vt, vt->cy);
            m->active = true;
            return;
        }
    }
}

static void clear_marks(Vt* vt) {
    for (int m = 0; m < VT_MAX_MARKS; m++) {
        if (!vt->marks[m].active) continue;
        mark_dirty_for_line(vt, vt->marks[m].line_id);
        vt->marks[m].active = false;
    }
}

static void clear_marks_on_row(Vt* vt, int row) {
    int line_id = vt->line_ids[row];
    for (int m = 0; m < VT_MAX_MARKS; m++) {
        if (vt->marks[m].active && vt->marks[m].line_id == line_id) {
            vt->marks[m].active = false;
            mark_dirty(vt, vt->marks[m].row);
        }
    }
}

static void reply(Vt* vt, const char* data, size_t len) {
    if (vt->reply != NULL) vt->reply(data, len, vt->reply_ctx);
}

static void sgr(Vt* vt, const int* p, int count) {
    for (int i = 0; i < count; i++) {
        int v = p[i];
        if (v == 0) reset_attributes(vt);
        else if (v == 1) vt->attr |= VT_ATTR_BOLD;
        else if (v == 2) vt->attr |= VT_ATTR_FAINT;
        else if (v == 3) vt->attr |= VT_ATTR_ITALIC;
        else if (v == 4) vt->attr |= VT_ATTR_UNDER;
        else if (v == 5) vt->attr |= VT_ATTR_BLINK;
        else if (v == 7) vt->attr |= VT_ATTR_REVERSE;
        else if (v == 8) vt->attr |= VT_ATTR_HIDDEN;
        else if (v == 9) vt->attr |= VT_ATTR_STRIKE;
        else if (v == 22) vt->attr &= ~(VT_ATTR_BOLD | VT_ATTR_FAINT);
        else if (v == 23) vt->attr &= ~VT_ATTR_ITALIC;
        else if (v == 24) vt->attr &= ~VT_ATTR_UNDER;
        else if (v == 25) vt->attr &= ~VT_ATTR_BLINK;
        else if (v == 27) vt->attr &= ~VT_ATTR_REVERSE;
        else if (v == 28) vt->attr &= ~VT_ATTR_HIDDEN;
        else if (v == 29) vt->attr &= ~VT_ATTR_STRIKE;
        else if (v >= 30 && v <= 37) {
            memcpy(vt->fg, palette[v - 30], 3);
            vt->attr &= ~VT_ATTR_DEF_FG;
        } else if (v == 38 && i + 4 < count && p[i + 1] == 2) {
            vt->fg[0] = (uint8_t)p[i + 2];
            vt->fg[1] = (uint8_t)p[i + 3];
            vt->fg[2] = (uint8_t)p[i + 4];
            vt->attr &= ~VT_ATTR_DEF_FG;
            i += 4;
        } else if (v == 38 && i + 1 < count && p[i + 1] == 5 && i + 2 < count) {
            int idx = p[i + 2];
            if (idx < 0) idx = 0;
            if (idx > 255) idx = 255;
            palette256(idx, vt->fg);
            vt->attr &= ~VT_ATTR_DEF_FG;
            i += 2;
        } else if (v == 39) {
            memset(vt->fg, 0, 3);
            vt->attr |= VT_ATTR_DEF_FG;
        } else if (v >= 40 && v <= 47) {
            memcpy(vt->bg, palette[v - 40], 3);
            vt->attr &= ~VT_ATTR_DEF_BG;
        } else if (v == 48 && i + 4 < count && p[i + 1] == 2) {
            vt->bg[0] = (uint8_t)p[i + 2];
            vt->bg[1] = (uint8_t)p[i + 3];
            vt->bg[2] = (uint8_t)p[i + 4];
            vt->attr &= ~VT_ATTR_DEF_BG;
            i += 4;
        } else if (v == 48 && i + 1 < count && p[i + 1] == 5 && i + 2 < count) {
            int idx = p[i + 2];
            if (idx < 0) idx = 0;
            if (idx > 255) idx = 255;
            palette256(idx, vt->bg);
            vt->attr &= ~VT_ATTR_DEF_BG;
            i += 2;
        } else if (v == 49) {
            memset(vt->bg, 0, 3);
            vt->attr |= VT_ATTR_DEF_BG;
        } else if (v >= 90 && v <= 97) {
            memcpy(vt->fg, palette[v - 90 + 8], 3);
            vt->attr &= ~VT_ATTR_DEF_FG;
        } else if (v >= 100 && v <= 107) {
            memcpy(vt->bg, palette[v - 100 + 8], 3);
            vt->attr &= ~VT_ATTR_DEF_BG;
        }
    }
}

static void set_scroll_region(Vt* vt, int top, int bottom) {
    if (top < 0) top = 0;
    if (bottom <= top || bottom >= vt->rows) bottom = vt->rows - 1;
    if (top >= bottom) return;
    vt->top = top;
    vt->bottom = bottom;
    vt->cy = top;
    vt->cx = 0;
}

static int mode_status(Vt* vt, int mode) {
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
                clear_marks(vt);  // <mark> is part of the current screen
                if (p[0] == 3) {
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
                clear_marks_on_row(vt, vt->cy);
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
            memcpy(vt->saved_cell.fg, vt->fg, 3);
            memcpy(vt->saved_cell.bg, vt->bg, 3);
            vt->saved_origin = vt->origin;
            break;
        case 'u':
            vt->cx = vt->saved_x;
            vt->cy = vt->saved_y;
            vt->attr = vt->saved_cell.attr;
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
                                // The alternate screen has no scrollback.
                                vt->hist_count = 0;
                                vt->hist_head = 0;
                                vt->view = 0;
                                reset_lines(vt);
                            } else {
                                vt->cx = vt->alt_x;
                                vt->cy = vt->alt_y;
                                vt->view = 0;
                            }
                            vt->in_alt = set;
                            clear_marks(vt);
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
            memcpy(vt->saved_cell.fg, vt->fg, 3);
            memcpy(vt->saved_cell.bg, vt->bg, 3);
            vt->saved_origin = vt->origin;
            break;
        case '8':
            vt->cx = vt->saved_x;
            vt->cy = vt->saved_y;
            vt->attr = vt->saved_cell.attr;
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

static int split_fields(char* s, char sep, char** out, int max) {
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

// Copies the idx-th '|'-separated field into out. Returns false if absent.
static bool pipe_field(const char* s, int idx, char* out, size_t cap) {
    int cur = 0;
    while (s != NULL && *s != '\0') {
        const char* end = strchr(s, '|');
        size_t len = end != NULL ? (size_t)(end - s) : strlen(s);
        if (cur == idx) {
            if (len >= cap) len = cap - 1;
            memcpy(out, s, len);
            out[len] = '\0';
            return true;
        }
        cur++;
        s = end != NULL ? end + 1 : NULL;
    }
    out[0] = '\0';
    return false;
}

static void buf_add(char* dst, size_t* n, size_t cap, const char* s) {
    while (*s != '\0' && *n + 1 < cap) dst[(*n)++] = *s++;
    dst[*n] = '\0';
}

static void buf_ch(char* dst, size_t* n, size_t cap, char ch) {
    if (*n + 1 < cap) dst[(*n)++] = ch;
    dst[*n] = '\0';
}

static void buf_num(char* dst, size_t* n, size_t cap, int v) {
    char tmp[16];
    int len = snprintf(tmp, sizeof(tmp), "%d", v);
    for (int i = 0; i < len && *n + 1 < cap; i++) dst[(*n)++] = tmp[i];
    dst[*n] = '\0';
}

// Saturates instead of overflowing when the tick counter is near INT_MAX.
static int toast_expiry(Vt* vt, int ticks) {
    if (ticks < 1) ticks = 1;
    if (ticks > 400) ticks = 400;
    if (vt->ticks > INT_MAX - ticks) return INT_MAX;
    return vt->ticks + ticks;
}

static void finish_osc(Vt* vt) {
    vt->osc[vt->olen] = '\0';
    if (strncmp(vt->osc, "9901;", 5) == 0) set_mark(vt, vt->osc + 5);
    else if (strncmp(vt->osc, "9903", 4) == 0) set_separator(vt);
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
                const size_t overhead = 12;  // OSC8 prefix + BEL + reset
                size_t room = sizeof(vt->link_host) - 1 - overhead;
                size_t ulen = strlen(m->url), tlen = strlen(m->text);
                if (ulen + tlen > room) {
                    ulen = room / 2;
                    tlen = room - ulen;
                }
                int len = snprintf(vt->link_host, sizeof(vt->link_host),
                                   "\x1b]8;;%.*s\x07%.*s\x1b]8;;\x07",
                                   (int)ulen, m->url, (int)tlen, m->text);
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
            m->value = n > 3 ? atoi(f[2]) : 0;
            if (m->value < 0) m->value = 0;
            mark_dirty_for_line(vt, m->line_id);
            vt->dirty = true;
        }
    } else if (strncmp(vt->osc, "9925;", 5) == 0) {
        // badge: id;text;action
        char* f[4];
        int n = osc_fields(vt->osc + 5, f, 4);
        VtMark* m = alloc_element(vt, EL_BADGE, n > 1 ? atoi(f[0]) : 0);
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
    } else if (strncmp(vt->osc, "9930;", 5) == 0) {
        int t = atoi(vt->osc + 5);
        if (t < 0) t = 0;
        if (t > 2) t = 2;
        if (vt->theme != t) {
            vt->theme = t;
            for (int r = 0; r < vt->rows; r++) mark_dirty(vt, r);
            vt->dirty = true;
        }
    } else if (strncmp(vt->osc, "9929;", 5) == 0) {
        // Acción genérica asociada a un elemento existente.
        char* f[4];
        int n = osc_fields(vt->osc + 5, f, 4);
        VtMark* m = find_element(vt, n > 1 ? atoi(f[0]) : 0);
        if (m != NULL && n > 1) {
            size_t len = strlen(f[1]);
            if (len >= sizeof(m->action)) len = sizeof(m->action) - 1;
            memcpy(m->action, f[1], len);
            m->action[len] = '\0';
        }
    } else if (strncmp(vt->osc, "9927;", 5) == 0) {
        // Grupo/panel al que pertenecen los elementos registrados a continuación.
        int g = atoi(vt->osc + 5);
        if (g < 0) g = 0;
        if (g > 100) g = 100;
        vt->reg_group = g;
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
        // tabs: id;tab1|tab2|...;body1|body2|...;active
        char* f[5];
        int n = osc_fields(vt->osc + 5, f, 5);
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
            joined[0] = '\0';
            for (int i = 2; i < n; i++) {
                size_t used = strlen(joined);
                size_t len = strlen(f[i]);
                if (used + len + 1 >= sizeof(joined)) break;
                joined[used++] = ';';
                memcpy(joined + used, f[i], len);
                joined[used + len] = '\0';
            }
            set_element_text(m, f[1]);
            size_t len = strlen(joined);
            memcpy(m->body, joined, len + 1);
            m->value = 0;
            mark_dirty_for_line(vt, m->line_id);
            vt->dirty = true;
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
        else vt->attr &= ~VT_ATTR_UNDER;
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
    for (int i = 0; i < VT_MAX_MARKS; i++) {
        VtMark* m = &vt->marks[i];
        if (!m->active || m->kind != EL_MARK || !group_visible(vt, m)) continue;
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

// With view=N the terminal shows the last N scrollback lines at the top and
// the live screen shifted down by N rows below them, like a real terminal.
static int history_index(Vt* vt, int r) {
    int idx = vt->hist_count - vt->view + r;
    if (idx < 0 || idx >= vt->hist_count) return -1;
    return (vt->hist_head - vt->hist_count + idx + VT_SCROLLBACK) % VT_SCROLLBACK;
}

static VtCell* row_at(Vt* vt, int r) {
    if (vt->view == 0) return vt->in_alt ? vt->alt[r] : vt->cells[r];
    if (r < vt->view) {
        int actual = history_index(vt, r);
        return actual >= 0 ? vt->history[actual] : NULL;
    }
    int screen_row = r - vt->view;
    if (screen_row < 0 || screen_row >= vt->rows) return NULL;
    return vt->in_alt ? vt->alt[screen_row] : vt->cells[screen_row];
}

unsigned int vt_mouse_modes(const Vt* vt) { return vt->mouse_modes; }

bool vt_has_active_marks(const Vt* vt) {
    for (int i = 0; i < VT_MAX_MARKS; i++) {
        if (vt->marks[i].active) return true;
    }
    return false;
}

bool vt_take_clipboard(Vt* vt, char* out, size_t cap) {
    if (!vt->clipboard_dirty) return false;
    vt->clipboard_dirty = false;
    if (cap == 0) return true;
    size_t n = strlen(vt->clipboard);
    if (n >= cap) n = cap - 1;
    memcpy(out, vt->clipboard, n);
    out[n] = '\0';
    return true;
}

// Events are written on the element's own line, never on the shell prompt.
// Silenced by default: interactions must not spam the terminal.
static void show_event(Vt* vt, int line_id, const char* text, int start_col) {
    show_event_ex(vt, line_id, text, start_col, false);
}

static void show_event_ex(Vt* vt, int line_id, const char* text,
                          int start_col, bool force) {
    (void)start_col;
    if (!vt->events_enabled && !force) return;
    int row = -1;
    for (int r = 0; r < vt->rows; r++) {
        if (line_id_at(vt, r) == line_id) { row = r; break; }
    }
    if (row < 0) return;

    uint32_t glyphs[VT_MARK_TEXT];
    int count = decode_utf8(text, glyphs, VT_MARK_TEXT);
    int col = count < vt->cols ? vt->cols - count - 1 : 0;
    VtCell* cells = vt->in_alt ? vt->alt[row] : vt->cells[row];

    // Clear from the start of the previous event as well: a shorter event
    // must not leave the tail of a longer one behind.
    int from = (vt->event_line[row] == line_id && vt->event_start[row] >= 0)
                   ? vt->event_start[row] : col;
    if (from > col) from = col;
    for (int c = from; c < vt->cols; c++) clear_cell(&cells[c]);

    for (int k = 0; k < count && col + k < vt->cols; k++) {
        blank_cell(vt, &cells[col + k]);
        cells[col + k].cp = glyphs[k];
        cells[col + k].attr |= VT_ATTR_BOLD;
    }
    vt->event_start[row] = col;
    vt->event_line[row] = line_id;
    mark_dirty(vt, row);
    vt->dirty = true;
}

static void announce_link(Vt* vt, const char* url, const char* label) {
    (void)label;
    // Registra el hipervínculo en el terminal anfitrión pero sin pintar
    // la etiqueta: si no, el host la dibuja sobre la línea del componente.
    const size_t overhead = 12;
    size_t room = sizeof(vt->link_host) - 1 - overhead;
    size_t ulen = strlen(url);
    if (ulen > room) ulen = room;
    int n = snprintf(vt->link_host, sizeof(vt->link_host),
                     "\x1b]8;;%.*s\x07\x1b]8;;\x07", (int)ulen, url);
    if (n > 0) vt->link_host_dirty = true;
}

// Crea un componente inline justo debajo del elemento que ejecuta la acción.
// Inserta una línea real (como <details>) en vez de avanzar el cursor: así el
// prompt y el contenido posterior bajan juntos y el cursor sigue alineado.
static VtMark* place_inline_element(Vt* vt, int kind, int id) {
    int at = vt->action_row > 0 ? vt->action_row : vt->cy;
    if (at < 0 || at >= vt->rows) at = vt->cy;
    if (at + 1 >= vt->rows) {
        scroll_region(vt, 1, true);
        at = vt->rows - 2;
    }
    if (insert_blank_lines(vt, at, 1) <= 0) return NULL;
    VtMark* m = alloc_element(vt, kind, id);
    if (m == NULL) return NULL;
    // El elemento creado pertenece al mismo panel que lo originó.
    if (vt->action_row >= 0 && vt->action_row < vt->rows) {
        int src_line = vt->line_ids[vt->action_row];
        for (int i = 0; i < VT_MAX_MARKS; i++) {
            if (!vt->marks[i].active || vt->marks[i].line_id != src_line) continue;
            if (vt->marks[i].group != 0) m->group = vt->marks[i].group;
            break;
        }
    }
    m->row = at + 1;
    m->line_id = vt->line_ids[at + 1];
    mark_dirty(vt, at + 1);
    return m;
}

static void run_single_action(Vt* vt, char* action) {
    // Compatibilidad con la sintaxis original progress:id:delta.
    if (strncmp(action, "progress:", 9) == 0) {
        int id = 0, delta = 0;
        sscanf(action + 9, "%d:%d", &id, &delta);
        VtMark* bar = find_element(vt, id);
        if (bar != NULL && bar->kind == EL_PROGRESS) {
            int value = bar->value + delta;
            if (value < 0) value = 0;
            if (value > 100) value = 100;
            bar->value = value;
            mark_dirty_for_line(vt, bar->line_id);
            vt->dirty = true;
        }
        return;
    }

    char* f[5];
    int n = split_fields(action, '|', f, 5);
    if (strcmp(f[0], "theme") == 0 && n > 1) {
        int t = strcmp(f[1], "sel") == 0 ? vt->modal_sel : atoi(f[1]);
        if (t < 0) t = 0;
        if (t > 2) t = 2;
        if (vt->theme != t) {
            vt->theme = t;
            for (int r = 0; r < vt->rows; r++) mark_dirty(vt, r);
            vt->dirty = true;
        }
    } else if (strcmp(f[0], "radio") == 0 && n > 2) {
        VtMark* m = find_element(vt, atoi(f[1]));
        if (m != NULL && m->kind == EL_RADIO) {
            m->value = atoi(f[2]);
            mark_dirty_for_line(vt, m->line_id);
            vt->dirty = true;
        }
    } else if (strcmp(f[0], "meteradd") == 0 && n > 2) {
        VtMark* m = find_element(vt, atoi(f[1]));
        if (m != NULL && m->kind == EL_METER) {
            m->value += atoi(f[2]);
            if (m->value < 0) m->value = 0;
            if (m->value > m->max) m->value = m->max;
            mark_dirty_for_line(vt, m->line_id);
            vt->dirty = true;
        }
    } else if (strcmp(f[0], "meter") == 0 && n > 2) {
        VtMark* m = find_element(vt, atoi(f[1]));
        if (m != NULL && m->kind == EL_METER) {
            m->value = atoi(f[2]);
            if (m->value < 0) m->value = 0;
            if (m->value > m->max) m->value = m->max;
            mark_dirty_for_line(vt, m->line_id);
            vt->dirty = true;
        }
    } else if (strcmp(f[0], "badge") == 0 && n > 2) {
        VtMark* m = find_element(vt, atoi(f[1]));
        if (m != NULL && m->kind == EL_BADGE) {
            set_element_text(m, f[2]);
            mark_dirty_for_line(vt, m->line_id);
            vt->dirty = true;
        }
    } else if (strcmp(f[0], "group") == 0 && n > 1) {
        int g = atoi(f[1]);
        if (g < 0) g = 0;
        if (g > 100) g = 100;
        vt->active_group = g;
        for (int r = 0; r < vt->rows; r++) mark_dirty(vt, r);
        vt->dirty = true;
    } else if (strcmp(f[0], "progress") == 0 && n > 2) {
        // id 0 = la barra más cercana encima del botón que ejecuta la acción.
        // Así cada toolbar mueve su propia barra sin conocer el id asignado.
        int id = atoi(f[1]);
        VtMark* bar = NULL;
        if (id == 0) {
            int best = INT_MIN;
            for (int i = 0; i < VT_MAX_MARKS; i++) {
                VtMark* p = &vt->marks[i];
                if (!p->active || p->kind != EL_PROGRESS) continue;
                if (p->row <= vt->action_row && p->row > best) {
                    best = p->row;
                    bar = p;
                }
            }
            if (bar == NULL) bar = find_element(vt, vt->last_progress_id);
        } else {
            bar = find_element(vt, id);
        }
        if (bar != NULL && bar->kind == EL_PROGRESS) {
            int value = bar->value + atoi(f[2]);
            if (value < 0) value = 0;
            if (value > 100) value = 100;
            bar->value = value;
            mark_dirty_for_line(vt, bar->line_id);
            vt->dirty = true;
        }
    } else if ((strcmp(f[0], "dialog") == 0 || strcmp(f[0], "input") == 0) && n > 2) {
        // A modal is an overlay, not a line of output: advancing the VT row
        // here would leave the host cursor one line below the shell prompt.
        int kind = strcmp(f[0], "dialog") == 0 ? EL_DIALOG : EL_INPUT;
        VtMark* m = alloc_element(vt, kind, atoi(f[1]));
        if (m != NULL) {
            set_element_text(m, f[2]);
            vt->modal_active = true;
            vt->modal_id = m->id;
            vt->modal_kind = kind;
            snprintf(vt->modal_prompt, sizeof(vt->modal_prompt), "%s", m->text);
            vt->modal_value[0] = '\0';
            vt->modal_len = 0;
            dirty_modal_rows(vt);
        }
    } else if (strcmp(f[0], "details") == 0 && n > 3) {
        VtMark* m = place_inline_element(vt, EL_DETAILS, atoi(f[1]));
        if (m == NULL) return;
        set_element_text(m, f[2]);
        size_t len = strlen(f[3]);
        if (len >= sizeof(m->body)) len = sizeof(m->body) - 1;
        memcpy(m->body, f[3], len);
        m->body[len] = '\0';
        m->value = 0;
    } else if (strcmp(f[0], "link") == 0 && n > 2) {
        VtMark* m = place_inline_element(vt, EL_LINK, 0);
        if (m != NULL) {
            size_t len = strlen(f[1]);
            if (len >= sizeof(m->url)) len = sizeof(m->url) - 1;
            memcpy(m->url, f[1], len);
            m->url[len] = '\0';
            set_element_text(m, f[2]);
            announce_link(vt, m->url, m->text);
        }
    } else if (strcmp(f[0], "mark") == 0 && n > 1) {
        VtMark* m = place_inline_element(vt, EL_MARK, 0);
        if (m != NULL) {
            set_element_text(m, f[1]);
            m->pos = 0;
            m->cps = vt->default_cps > 0 ? vt->default_cps : 8;
        }
    } else if (strcmp(f[0], "hr") == 0) {
        place_inline_element(vt, EL_HR, 0);
    } else if (strcmp(f[0], "check") == 0 && n > 1) {
        VtMark* m = find_element(vt, atoi(f[1]));
        if (m != NULL && m->kind == EL_CHECKBOX) {
            m->value = m->value ? 0 : 1;
            mark_dirty_for_line(vt, m->line_id);
            vt->dirty = true;
        }
    } else if (strcmp(f[0], "slider") == 0 && n > 2) {
        VtMark* m = find_element(vt, atoi(f[1]));
        if (m != NULL && m->kind == EL_SLIDER) {
            m->value += atoi(f[2]);
            if (m->value < 0) m->value = 0;
            if (m->value > m->max) m->value = m->max;
            mark_dirty_for_line(vt, m->line_id);
            vt->dirty = true;
        }
    } else if (strcmp(f[0], "tab") == 0 && n > 2) {
        VtMark* m = find_element(vt, atoi(f[1]));
        if (m != NULL && m->kind == EL_TABS) {
            m->value = atoi(f[2]);
            mark_dirty_for_line(vt, m->line_id);
            vt->dirty = true;
        }
    } else if (strcmp(f[0], "row") == 0 && n > 2) {
        VtMark* m = find_element(vt, atoi(f[1]));
        if (m != NULL && m->kind == EL_TABLE) {
            m->value = atoi(f[2]);
            mark_dirty_for_line(vt, m->line_id);
            vt->dirty = true;
        }
    } else if (strcmp(f[0], "toast") == 0 && n > 1) {
        VtMark* m = alloc_element(vt, EL_TOAST, 0);
        if (m != NULL) {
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
    } else if (strcmp(f[0], "select") == 0 && n > 1) {
        VtMark* m = find_element(vt, atoi(f[1]));
        if (m != NULL && m->kind == EL_SELECT) {
            vt->modal_active = true;
            vt->modal_id = m->id;
            vt->modal_kind = EL_SELECT;
            snprintf(vt->modal_prompt, sizeof(vt->modal_prompt), "%s", m->text);
            vt->modal_sel = m->value;
            dirty_modal_rows(vt);
        }
    } else if (strcmp(f[0], "close") == 0 && n > 1) {
        int id = atoi(f[1]);
        VtMark* m = find_element(vt, id);
        if (m != NULL) {
            mark_dirty_for_line(vt, m->line_id);
            m->active = false;
        }
        if (vt->modal_active && vt->modal_id == id) {
            // A closed modal must stop capturing the keyboard.
            vt->modal_active = false;
            vt->modal_value[0] = '\0';
            vt->modal_len = 0;
            dirty_modal_rows(vt);
        }
    }
}

// Varias acciones pueden encadenarse con '+'. Un '+' literal dentro de un
// campo se escribe '\+' y se conserva con un centinela hasta el split.
static void run_action(Vt* vt, const char* action) {
    if (action == NULL || action[0] == '\0') return;
    char buffer[VT_MARK_TEXT];
    size_t n = 0;
    for (size_t i = 0; action[i] != '\0' && n + 1 < sizeof(buffer); i++) {
        if (action[i] == '\\' && action[i + 1] == '+') {
            buffer[n++] = '\x01';
            i++;
        } else {
            buffer[n++] = action[i];
        }
    }
    buffer[n] = '\0';

    char* current = buffer;
    while (current != NULL) {
        char* next = strchr(current, '+');
        if (next != NULL) *next++ = '\0';
        for (char* p = current; *p != '\0'; p++) {
            if (*p == '\x01') *p = '+';
        }
        run_single_action(vt, current);
        current = next;
    }
}

bool vt_element_click(Vt* vt, int row, int col, int button) {
    if (button != 0) return false;
    if (overlay_click(vt, row, col)) return true;
    vt->action_row = row;
    int idx = vt_element_at(vt, row, col);
    if (idx < 0) return false;
    VtMark* m = &vt->marks[idx];

    if (m->kind == EL_LINK) {
        char out[VT_MARK_TEXT + 32];
        snprintf(out, sizeof(out), "URL: %s", m->url);
        // El enlace es la acción visible del componente: mostrar la URL no
        // es un log de eventos y no depende de MARKTERM_EVENTS.
        show_event_ex(vt, m->line_id, out, m->len + 2, true);
        return true;
    }
    if (m->kind == EL_BUTTON) {
        if (!m->value) return false;
        char out[VT_MARK_TEXT + 64];
        run_action(vt, m->action[0] ? m->action : m->body);
        snprintf(out, sizeof(out), "BOTON %d: %s", m->id,
                 m->body[0] ? m->body : "click");
        show_event(vt, m->line_id, out, (int)strlen(m->text) + 6);
        return true;
    }
    if (m->kind == EL_DETAILS) {
        // La fila debe resolverse en la vista en vivo: con scrollback activo
        // `row` sería una coordenada de vista, no una fila física.
        if (vt->view != 0) {
            vt->view = 0;
            for (int r = 0; r < vt->rows; r++) mark_dirty(vt, r);
            vt->dirty = true;
        }
        int row = -1;
        for (int r = 0; r < vt->rows; r++) {
            if (line_id_at(vt, r) == m->line_id) { row = r; break; }
        }
        if (row < 0) return false;
        if (!m->value) {
            int count = 1;
            for (const char* p = m->body; *p != '\0'; p++)
                if (*p == '~') count++;
            // Si no caben todas las líneas, desplaza primero la pantalla
            // hacia arriba (con scrollback) para hacer sitio.
            int room = vt->rows - 1 - row;
            if (count > room) {
                int need = count - room;
                scroll_region(vt, need, true);
                row -= need;
                if (row < 0) row = 0;
            }
            int inserted = insert_blank_lines(vt, row, count);
            if (inserted <= 0) return false;
            const char* part = m->body;
            for (int i = 0; part != NULL && i < inserted; i++) {
                const char* end = strchr(part, '~');
                size_t len = end != NULL ? (size_t)(end - part) : strlen(part);
                char text[VT_MARK_TEXT];
                if (len >= sizeof(text)) len = sizeof(text) - 1;
                memcpy(text, part, len);
                text[len] = '\0';
                write_text_row(vt, row + 1 + i, text,
                               VT_ATTR_DEF_FG | VT_ATTR_DEF_BG | VT_ATTR_BOLD);
                part = end != NULL ? end + 1 : NULL;
            }
            m->max = inserted;
            m->value = 1;
        } else {
            delete_lines(vt, row, m->max);
            m->max = 0;
            m->value = 0;
        }
        char out[128];
        snprintf(out, sizeof(out), "DETALLES %d: %s", m->id,
                 m->value ? "expandido" : "plegado");
        show_event(vt, m->line_id, out, (int)strlen(m->text) + 4);
        return true;
    }
    if (m->kind == EL_CHECKBOX) {
        m->value = m->value ? 0 : 1;
        run_action(vt, m->action[0] ? m->action : m->body);
        char out[VT_MARK_TEXT + 32];
        snprintf(out, sizeof(out), "CHECK %d: %s", m->id,
                 m->value ? "on" : "off");
        show_event(vt, m->line_id, out, (int)strlen(m->text) + 4);
        mark_dirty_for_line(vt, m->line_id);
        vt->dirty = true;
        return true;
    }
    if (m->kind == EL_SLIDER) {
        int width = vt->cols > 24 ? 16 : 8;
        if (col >= 0 && col < width) {
            int value = col * m->max / (width > 1 ? width - 1 : 1);
            if (value < 0) value = 0;
            if (value > m->max) value = m->max;
            m->value = value;
        }
        run_action(vt, m->action[0] ? m->action : m->body);
        char out[128];
        snprintf(out, sizeof(out), "SLIDER %d: %d", m->id, m->value);
        show_event(vt, m->line_id, out, width + 8);
        mark_dirty_for_line(vt, m->line_id);
        vt->dirty = true;
        return true;
    }
    if (m->kind == EL_TABS) {
        char field[VT_MARK_TEXT];
        int start = 0;
        for (int i = 0; pipe_field(m->text, i, field, sizeof(field)); i++) {
            int len = (int)strlen(field) + 2;
            if (col >= start && col < start + len) {
                m->value = i;
                vt->active_group = i + 1;  // pestaña i → panel i+1
                for (int r = 0; r < vt->rows; r++) mark_dirty(vt, r);
                vt->dirty = true;
                run_action(vt, m->action);
                char out[128];
                snprintf(out, sizeof(out), "TAB %d: %d", m->id, i);
                show_event(vt, m->line_id, out, start + len);
                mark_dirty_for_line(vt, m->line_id);
                vt->dirty = true;
                return true;
            }
            start += len + 3;  // field + ' | ' separador
        }
        return false;
    }
    if (m->kind == EL_EDIT) {
        vt->edit_id = m->id;
        mark_dirty_for_line(vt, m->line_id);
        vt->dirty = true;
        return true;
    }
    if (m->kind == EL_RADIO) {
        int pos = 0;
        char field[VT_MARK_TEXT];
        for (int i = 0; pipe_field(m->body, i, field, sizeof(field)); i++) {
            // Mismo ancho en celdas que usa el render: "( ) " + label + "  ".
            int len = 4 + decode_utf8(field, NULL, 0) + 2;
            if (col >= pos && col < pos + len) {
                m->value = i;
                char out[128];
                size_t n = (size_t)snprintf(out, sizeof(out), "RADIO %d: ", m->id);
                size_t room = sizeof(out) - n - 1;
                size_t len2 = strlen(field);
                if (len2 > room) len2 = room;
                memcpy(out + n, field, len2);
                out[n + len2] = '\0';
                show_event(vt, m->line_id, out, pos + len);
                run_action(vt, m->action);
                mark_dirty_for_line(vt, m->line_id);
                vt->dirty = true;
                return true;
            }
            pos += len;
        }
        return false;
    }
    if (m->kind == EL_BADGE) {
        run_action(vt, m->body);
        char out[128];
        size_t n = (size_t)snprintf(out, sizeof(out), "BADGE %d: ", m->id);
        size_t room = sizeof(out) - n - 1;
        size_t len = strlen(m->text);
        if (len > room) len = room;
        memcpy(out + n, m->text, len);
        out[n + len] = '\0';
        show_event(vt, m->line_id, out, (int)strlen(m->text) + 6);
        return true;
    }
    if (m->kind == EL_METER) {
        int pct = pct_of(m->value, m->max);
        char out[128];
        snprintf(out, sizeof(out), "MEDIDOR %d: %d%%", m->id, pct);
        show_event(vt, m->line_id, out, (int)strlen(m->text) + 24);
        run_action(vt, m->action);
        return true;
    }
    if (m->kind == EL_TABLE) {
        int rows = 1;
        for (const char* p = m->body; *p != '\0'; p++)
            if (*p == ';') rows++;
        if (rows > 0) m->value = (m->value + 1) % rows;
        char out[128];
        snprintf(out, sizeof(out), "FILA %d: %d", m->id, m->value);
        show_event(vt, m->line_id, out, (int)strlen(m->text) + 4);
        run_action(vt, m->action);
        mark_dirty_for_line(vt, m->line_id);
        vt->dirty = true;
        return true;
    }
    if (m->kind == EL_SELECT) {
        int selected = m->value;
        int count = 0;
        char fld[VT_MARK_TEXT];
        while (pipe_field(m->body, count, fld, sizeof(fld))) count++;
        if (selected < 0 || (count > 0 && selected >= count)) selected = 0;
        vt->modal_sel = selected;
        vt->modal_active = true;
        vt->modal_id = m->id;
        vt->modal_kind = EL_SELECT;
        snprintf(vt->modal_prompt, sizeof(vt->modal_prompt), "%s", m->text);
        vt->modal_value[0] = '\0';
        vt->modal_len = 0;
        dirty_modal_rows(vt);
        return true;
    }
    return false;
}

bool vt_take_link_host(Vt* vt, char* out, size_t cap) {
    if (!vt->link_host_dirty) return false;
    vt->link_host_dirty = false;
    if (cap == 0) return true;
    size_t n = strlen(vt->link_host);
    if (n >= cap) n = cap - 1;
    memcpy(out, vt->link_host, n);
    out[n] = '\0';
    return true;
}

bool vt_edit_active(const Vt* vt) { return vt->edit_id != 0; }

void vt_edit_feed(Vt* vt, unsigned char c) {
    VtMark* m = find_element(vt, vt->edit_id);
    if (m == NULL || m->kind != EL_EDIT) { vt->edit_id = 0; return; }
    if (c == '\r' || c == '\n') {
        char out[VT_MARK_TEXT + 32];
        size_t n = (size_t)snprintf(out, sizeof(out), "EDIT %d: %s", m->id, m->body);
        (void)n;
        show_event(vt, m->line_id, out, (int)strlen(m->text) + 8);
        run_action(vt, m->action);
        vt->edit_id = 0;
        mark_dirty_for_line(vt, m->line_id);
        return;
    }
    if (c == 27) { vt->edit_id = 0; mark_dirty_for_line(vt, m->line_id); return; }
    if (c == '\b' || c == 127) {
        size_t len = strlen(m->body);
        while (len > 0 && ((unsigned char)m->body[len - 1] & 0xc0) == 0x80)
            len--;  // retrocede al inicio del codepoint UTF-8
        if (len > 0) len--;
        m->body[len] = '\0';
    } else if (c >= 32 && strlen(m->body) + 1 < sizeof(m->body)) {
        size_t len = strlen(m->body);
        m->body[len] = (char)c;
        m->body[len + 1] = '\0';
    }
    mark_dirty_for_line(vt, m->line_id);
    vt->dirty = true;
}

bool vt_modal_active(const Vt* vt) { return vt->modal_active; }

void vt_modal_move(Vt* vt, int delta) {
    if (!vt->modal_active || vt->modal_kind != EL_SELECT) return;
    VtMark* m = find_element(vt, vt->modal_id);
    if (m == NULL) return;
    int count = 0;
    char field[VT_MARK_TEXT];
    while (pipe_field(m->body, count, field, sizeof(field))) count++;
    if (count <= 0) return;
    vt->modal_sel += delta;
    if (vt->modal_sel < 0) vt->modal_sel = count - 1;
    if (vt->modal_sel >= count) vt->modal_sel = 0;
    dirty_modal_rows(vt);
}

void vt_modal_feed(Vt* vt, unsigned char c) {
    if (!vt->modal_active) return;
    VtMark* m = find_element(vt, vt->modal_id);
    if (m != NULL) mark_dirty_for_line(vt, m->line_id);
    dirty_modal_rows(vt);

    if (vt->modal_kind == EL_SELECT && m != NULL) {
        if (c == '\r' || c == '\n') {
            char field[VT_MARK_TEXT];
            if (!pipe_field(m->body, vt->modal_sel, field, sizeof(field)))
                field[0] = '\0';
            char out[VT_MARK_TEXT + 64];
            snprintf(out, sizeof(out), "SELECT %d: %s", m->id, field);
            show_event(vt, m->line_id, out, (int)strlen(m->text) + 8);
            m->value = vt->modal_sel;
            run_action(vt, m->action);
            vt->modal_active = false;
            return;
        }
        if (c == 27) { vt->modal_active = false; return; }
        if (c >= '1' && c <= '9') {
            int idx = c - '1';
            char field[VT_MARK_TEXT];
            if (pipe_field(m->body, idx, field, sizeof(field))) vt->modal_sel = idx;
        }
        return;
    }

    if (c == '\r' || c == '\n') {
        char out[VT_MARK_TEXT + 64];
        // No OSC reply to the child: the shell would treat it as ordinary
        // keystrokes. markterm owns the event and renders it on the element.
        snprintf(out, sizeof(out), "%s %s: %s",
                 vt->modal_kind == EL_INPUT ? "INPUT" : "DIALOGO",
                 "valor", vt->modal_value);
        VtMark* modal = find_element(vt, vt->modal_id);
        int col = modal != NULL ? (int)strlen(modal->text) +
                                   (int)strlen(vt->modal_value) + 2 : 0;
        show_event(vt, modal != NULL ? modal->line_id : vt->line_ids[vt->cy],
                   out, col);
        vt->modal_active = false;
        return;
    }
    if (c == 27) {
        vt->modal_active = false;
        return;
    }
    if (c == '\b' || c == 127) {
        if (vt->modal_len > 0) vt->modal_value[--vt->modal_len] = '\0';
        return;
    }
    if (c >= 32 && vt->modal_len + 1 < sizeof(vt->modal_value)) {
        vt->modal_value[vt->modal_len++] = (char)c;
        vt->modal_value[vt->modal_len] = '\0';
    }
}

bool vt_element_is_edit(const Vt* vt, int row, int col) {
    int idx = vt_element_at(vt, row, col);
    return idx >= 0 && vt->marks[idx].kind == EL_EDIT;
}

int vt_element_at(const Vt* vt, int row, int col) {
    if (row < 0 || row >= vt->rows || col < 0 || col >= vt->cols) return -1;
    int line_id = line_id_at((Vt*)vt, row);
    // The renderer lets later elements win when they overlap; clicks must
    // resolve in the same order.
    for (int i = VT_MAX_MARKS - 1; i >= 0; i--) {
        const VtMark* m = &vt->marks[i];
        if (!m->active || !group_visible(vt, m) || m->line_id != line_id) continue;
        int width = 0;
        if (m->kind == EL_LINK) width = m->len;
        else if (m->kind == EL_BUTTON) width = decode_utf8(m->text, NULL, 0) + 4;
        else if (m->kind == EL_DETAILS) width = decode_utf8(m->text, NULL, 0) + 3;
        else if (m->kind == EL_CHECKBOX) width = decode_utf8(m->text, NULL, 0) + 4;
        else if (m->kind == EL_SLIDER) width = vt->cols + 20;
        else if (m->kind == EL_TABS) width = vt->cols;
        else if (m->kind == EL_TABLE) width = vt->cols;
        else if (m->kind == EL_SELECT) width = decode_utf8(m->text, NULL, 0) + 32;
        else if (m->kind == EL_RADIO) width = vt->cols;
        else if (m->kind == EL_BADGE) width = decode_utf8(m->text, NULL, 0) + 6;
        else if (m->kind == EL_METER) width = decode_utf8(m->text, NULL, 0) + 30;
        else if (m->kind == EL_EDIT) width = decode_utf8(m->text, NULL, 0) + 32;
        if (col < width) return i;
    }
    return -1;
}

bool vt_take_title(Vt* vt) {
    if (!vt->title_dirty) return false;
    vt->title_dirty = false;
    return true;
}

void vt_snap_to_bottom(Vt* vt) {
    if (vt->view == 0) return;
    vt->view = 0;
    for (int r = 0; r < vt->rows; r++) mark_dirty(vt, r);
    vt->dirty = true;
}

void vt_scroll(Vt* vt, int delta) {
    if (vt->in_alt) return;  // alternate screen has no scrollback
    int before = vt->view;
    vt->view += delta;
    if (vt->view < 0) vt->view = 0;
    if (vt->view > vt->hist_count) vt->view = vt->hist_count;
    if (vt->view != before) {
        // No full clear here: the differential renderer already compares
        // against the previously displayed view and only rewrites changed
        // cells. Clearing produced huge bursts and visible corruption.
        for (int r = 0; r < vt->rows; r++) mark_dirty(vt, r);
        vt->dirty = true;
    }
}

static void emit_sgr(Vt* vt, char** buf, size_t* len, size_t* cap,
                     uint16_t attr, const uint8_t fg[3], const uint8_t bg[3]) {
    append(buf, len, cap, "\x1b[0m", 4);
    if (attr & VT_ATTR_BOLD) append(buf, len, cap, "\x1b[1m", 4);
    if (attr & VT_ATTR_FAINT) append(buf, len, cap, "\x1b[2m", 4);
    if (attr & VT_ATTR_ITALIC) append(buf, len, cap, "\x1b[3m", 4);
    if (attr & VT_ATTR_UNDER) append(buf, len, cap, "\x1b[4m", 4);
    if (attr & VT_ATTR_BLINK) append(buf, len, cap, "\x1b[5m", 4);
    if (attr & VT_ATTR_HIDDEN) append(buf, len, cap, "\x1b[8m", 4);
    if (attr & VT_ATTR_STRIKE) append(buf, len, cap, "\x1b[9m", 4);

    const uint8_t* f = fg;
    const uint8_t* b = bg;
    if (attr & VT_ATTR_REVERSE) { f = bg; b = fg; }
    static const uint8_t light_fg[3] = {30, 30, 35};
    static const uint8_t light_bg[3] = {245, 245, 245};
    static const uint8_t dark_fg[3] = {220, 220, 225};
    static const uint8_t dark_bg[3] = {18, 18, 24};
    char tmp[64];
    if (attr & VT_ATTR_DEF_FG) {
        if (vt->theme == 1) f = light_fg;
        else if (vt->theme == 2) f = dark_fg;
    }
    if (attr & VT_ATTR_DEF_BG) {
        if (vt->theme == 1) b = light_bg;
        else if (vt->theme == 2) b = dark_bg;
    }
    if ((attr & VT_ATTR_DEF_FG) && vt->theme == 0) append(buf, len, cap, "\x1b[39m", 5);
    else {
        int n = snprintf(tmp, sizeof(tmp), "\x1b[38;2;%d;%d;%dm", f[0], f[1], f[2]);
        if (n > 0) append(buf, len, cap, tmp, (size_t)n);
    }
    if ((attr & VT_ATTR_DEF_BG) && vt->theme == 0) append(buf, len, cap, "\x1b[49m", 5);
    else {
        int n = snprintf(tmp, sizeof(tmp), "\x1b[48;2;%d;%d;%dm", b[0], b[1], b[2]);
        if (n > 0) append(buf, len, cap, tmp, (size_t)n);
    }
}

static int line_id_at(Vt* vt, int r) {
    if (vt->view == 0) return vt->line_ids[r];
    if (r < vt->view) {
        int actual = history_index(vt, r);
        return actual >= 0 ? vt->history_line_ids[actual] : -1;
    }
    int screen_row = r - vt->view;
    return screen_row >= 0 && screen_row < vt->rows ? vt->line_ids[screen_row] : -1;
}

// El telón de fondo del modal atenúa toda la pantalla, así que al abrir,
// escribir o cerrar hay que repintar todas las filas.
static void dirty_modal_rows(Vt* vt) {
    for (int r = 0; r < vt->rows; r++) mark_dirty(vt, r);
    vt->dirty = true;
}

// Geometría derivada del estado, no del último render: un clic puede llegar
// en la misma iteración en que se recibió el OSC, antes de dibujar la caja.
static void modal_geometry(Vt* vt, int* top, int* left, int* w, int* h) {
    int width = vt->cols - 10;
    if (width > 60) width = 60;
    if (width < 12) width = vt->cols;
    if (width < 4 || width > VT_MAX_COLS) { *h = 0; return; }
    int height = vt->modal_kind == EL_DIALOG ? 5 : 3;
    if (vt->modal_kind == EL_SELECT) {
        VtMark* sel = find_element(vt, vt->modal_id);
        int opts = 0;
        char fld[VT_MARK_TEXT];
        if (sel != NULL) {
            while (pipe_field(sel->body, opts, fld, sizeof(fld))) opts++;
        }
        height = 2 + opts;
        if (height < 3) height = 3;
    }
    if (height > 6) height = 6;
    int t = (vt->rows - height) / 2;
    if (t < 0) t = 0;
    *top = t;
    *left = (vt->cols - width) / 2;
    *w = width;
    *h = height;
}

static bool in_modal(Vt* vt, int r, int c) {
    if (!vt->modal_active) return false;
    int top, left, w, h;
    modal_geometry(vt, &top, &left, &w, &h);
    return h > 0 && r >= top && r < top + h && c >= left && c < left + w;
}

static bool in_toast(Vt* vt, int r, int c) {
    VtMark* m = find_element(vt, vt->toast_id);
    if (m == NULL || !m->active || vt->ticks > m->expiry) return false;
    int w = (int)strlen(m->text) + 4;
    if (w < 12) w = 12;
    if (w > vt->cols - 2) w = vt->cols - 2;
    if (w < 6) return false;
    int h = 3;
    int left = vt->cols - w - 1;
    int top = vt->rows > h ? vt->rows - h - 1 : 0;
    return r >= top && r < top + h && c >= left && c < left + w;
}

// Un clic sobre una capa flotante se consume: no debe activar el elemento
// que queda debajo ni reenviarse al proceso hijo.
static bool overlay_click(Vt* vt, int row, int col) {
    if (in_modal(vt, row, col) || in_toast(vt, row, col)) return true;
    return false;
}

// Rellena el interior de una fila del modal con un texto UTF-8.
static void modal_text(Vt* vt, int rr, const char* text, uint16_t attr) {
    uint32_t cps[VT_MAX_COLS];
    int count = decode_utf8(text, cps, VT_MAX_COLS);
    for (int c = 1; c < vt->modal_w - 1; c++) {
        int pos = c - 1;
        vt->modal_cps[rr][c] = pos < count ? cps[pos] : ' ';
        vt->modal_attrs[rr][c] = attr;
    }
}

// Construye una caja flotante encima de la pantalla normal: borde, título,
// prompt y campo de entrada. No modifica celdas del modelo VT.
static void build_modal(Vt* vt) {
    vt->modal_painted_top = vt->modal_top;
    vt->modal_painted_h = 0;
    vt->modal_h = 0;
    if (!vt->modal_active) return;

    int top, left, w, h;
    modal_geometry(vt, &top, &left, &w, &h);
    if (h == 0) return;

    vt->modal_w = w;
    vt->modal_h = h;
    vt->modal_left = left;
    vt->modal_top = top;
    vt->modal_painted_top = top;
    vt->modal_painted_h = h;

    uint16_t border_attr = VT_ATTR_DEF_FG | VT_ATTR_DEF_BG | VT_ATTR_BOLD;
    uint16_t inner_attr = VT_ATTR_DEF_FG | VT_ATTR_DEF_BG;

    for (int rr = 0; rr < h; rr++) {
        for (int c = 0; c < w; c++) {
            uint32_t cp = ' ';
            uint16_t attr = inner_attr;
            if (rr == 0 || rr == h - 1) {
                attr = border_attr;
                if (c == 0) cp = rr == 0 ? 0x256d : 0x2570;          // ╭ ╰
                else if (c == w - 1) cp = rr == 0 ? 0x256e : 0x256f; // ╮ ╯
                else cp = 0x2500;                                    // ─
            } else if (c == 0 || c == w - 1) {
                cp = 0x2502;                                         // │
                attr = border_attr;
            }
            vt->modal_cps[rr][c] = cp;
            vt->modal_attrs[rr][c] = attr;
        }
    }

    if (vt->modal_kind == EL_DIALOG) {
        modal_text(vt, 1, " Dialogo", border_attr);
        char line[VT_MARK_TEXT];
        size_t plen = strlen(vt->modal_prompt);
        if (plen >= sizeof(line) - 1) plen = sizeof(line) - 2;
        line[0] = ' ';
        memcpy(line + 1, vt->modal_prompt, plen);
        line[plen + 1] = '\0';
        modal_text(vt, 2, line, inner_attr);
        char field[VT_MARK_TEXT];
        size_t n = strlen(vt->modal_value);
        if (n >= sizeof(field) - 2) n = sizeof(field) - 3;
        field[0] = ' ';
        memcpy(field + 1, vt->modal_value, n);
        field[n + 1] = '_';
        field[n + 2] = '\0';
        modal_text(vt, 3, field, VT_ATTR_REVERSE | VT_ATTR_DEF_FG | VT_ATTR_DEF_BG);
    } else if (vt->modal_kind == EL_SELECT) {
        char title[VT_MARK_TEXT];
        size_t tn = 0;
        buf_add(title, &tn, sizeof(title), " Selecciona: ");
        buf_add(title, &tn, sizeof(title), vt->modal_prompt);
        modal_text(vt, 1, title, border_attr);
        VtMark* sel = find_element(vt, vt->modal_id);
        char fld[VT_MARK_TEXT];
        for (int rr = 2; rr < h - 1; rr++) {
            int idx = rr - 2;
            if (sel == NULL || !pipe_field(sel->body, idx, fld, sizeof(fld))) continue;
            char line[VT_MARK_TEXT];
            size_t n = 0;
            buf_ch(line, &n, sizeof(line), ' ');
            buf_num(line, &n, sizeof(line), idx + 1);
            buf_add(line, &n, sizeof(line), ". ");
            buf_add(line, &n, sizeof(line), fld);
            uint16_t attr = idx == vt->modal_sel
                                ? (VT_ATTR_REVERSE | VT_ATTR_DEF_FG | VT_ATTR_DEF_BG)
                                : inner_attr;
            modal_text(vt, rr, line, attr);
        }
    } else {
        char field[VT_MARK_TEXT];
        const char* prompt = vt->modal_prompt[0] ? vt->modal_prompt : "Entrada";
        size_t p = strlen(prompt);
        if (p >= sizeof(field) - 4) p = sizeof(field) - 5;
        field[0] = ' ';
        memcpy(field + 1, prompt, p);
        field[p + 1] = ':';
        field[p + 2] = ' ';
        p += 3;
        size_t v = strlen(vt->modal_value);
        if (p + v >= sizeof(field) - 1) v = sizeof(field) - 2 - p;
        memcpy(field + p, vt->modal_value, v);
        p += v;
        field[p++] = '_';
        field[p] = '\0';
        modal_text(vt, 1, field, VT_ATTR_REVERSE | VT_ATTR_DEF_FG | VT_ATTR_DEF_BG);
    }
}

// Notificación flotante abajo a la derecha: caja pequeña que caduca sola.
static void build_toast(Vt* vt) {
    vt->toast_h = 0;
    VtMark* m = find_element(vt, vt->toast_id);
    if (m == NULL || !m->active || vt->ticks > m->expiry) return;
    int w = (int)strlen(m->text) + 4;
    if (w < 12) w = 12;
    if (w > vt->cols - 2) w = vt->cols - 2;
    if (w < 6) return;
    int h = 3;
    vt->toast_w = w;
    vt->toast_h = h;
    vt->toast_left = vt->cols - w - 1;
    vt->toast_top = vt->rows > h ? vt->rows - h - 1 : 0;

    uint16_t border = VT_ATTR_BOLD | VT_ATTR_DEF_FG | VT_ATTR_DEF_BG;
    for (int rr = 0; rr < h; rr++) {
        for (int c = 0; c < w; c++) {
            uint32_t cp = ' ';
            uint16_t attr = border;
            if (rr == 0 || rr == h - 1) {
                if (c == 0) cp = rr == 0 ? 0x256d : 0x2570;
                else if (c == w - 1) cp = rr == 0 ? 0x256e : 0x256f;
                else cp = 0x2500;
            } else if (c == 0 || c == w - 1) {
                cp = 0x2502;
            }
            vt->toast_cps[rr][c] = cp;
            vt->toast_attrs[rr][c] = attr;
        }
    }
    char line[VT_MARK_TEXT];
    size_t n = 0;
    buf_ch(line, &n, sizeof(line), ' ');
    buf_add(line, &n, sizeof(line), m->text);
    uint32_t cps[VT_MAX_COLS];
    int count = decode_utf8(line, cps, VT_MAX_COLS);
    for (int c = 1; c < w - 1; c++) {
        int pos = c - 1;
        vt->toast_cps[1][c] = pos < count ? cps[pos] : ' ';
        vt->toast_attrs[1][c] = VT_ATTR_DEF_FG | VT_ATTR_DEF_BG;
    }
}

static VtCell rendered_cell(Vt* vt, int r, int c, uint64_t mark_mask) {
    VtCell cell;
    VtCell* row = row_at(vt, r);
    if (row == NULL) clear_cell(&cell);
    else cell = row[c];
    if (cell.cp == 0) cell.cp = ' ';

    // Overlay geometry is computed once per frame by build_modal/build_toast.
    if (vt->modal_h > 0 && r >= vt->modal_top &&
        r < vt->modal_top + vt->modal_h && c >= vt->modal_left &&
        c < vt->modal_left + vt->modal_w) {
        int lr = r - vt->modal_top, lc = c - vt->modal_left;
        cell.cp = vt->modal_cps[lr][lc] ? vt->modal_cps[lr][lc] : ' ';
        cell.combining = 0;  // no heredar marcas diacríticas del modelo VT
        cell.attr = vt->modal_attrs[lr][lc];
        if (cell.attr & VT_ATTR_REVERSE) {
            // Campo de entrada: texto oscuro sobre fondo claro.
            cell.attr &= ~(VT_ATTR_REVERSE | VT_ATTR_DEF_FG | VT_ATTR_DEF_BG);
            cell.fg[0] = cell.fg[1] = cell.fg[2] = 0;
            cell.bg[0] = cell.bg[1] = cell.bg[2] = 255;
        }
        return cell;
    }
    if (vt->toast_h > 0 && r >= vt->toast_top &&
        r < vt->toast_top + vt->toast_h && c >= vt->toast_left &&
        c < vt->toast_left + vt->toast_w) {
        int lr = r - vt->toast_top, lc = c - vt->toast_left;
        cell.cp = vt->toast_cps[lr][lc] ? vt->toast_cps[lr][lc] : ' ';
        cell.combining = 0;
        cell.attr = vt->toast_attrs[lr][lc];
        return cell;
    }

    // Non-VT elements follow their line_id, including into the scrollback.
    if (mark_mask == 0) return cell;
    uint64_t mask = mark_mask;
    while (mask != 0) {
        int i = __builtin_ctzll(mask);
        mask &= mask - 1;
        VtMark* m = &vt->marks[i];
        if (!group_visible(vt, m)) continue;

        if (m->kind == EL_HR) {
            cell.cp = ' ';
            // Fondo blanco explícito con texto negro explícito: sin DEF_FG
            // la paleta del tema no puede dejar fg claro sobre bg claro.
            cell.attr = VT_ATTR_BOLD;
            cell.fg[0] = cell.fg[1] = cell.fg[2] = 0;
            cell.bg[0] = cell.bg[1] = cell.bg[2] = 255;
            continue;
        }
        if (m->kind == EL_PROGRESS) {
            char bar[VT_MARK_TEXT];
            int pct = m->value < 0 ? 0 : m->value > 100 ? 100 : m->value;
            int width = vt->cols > 20 ? 20 : vt->cols;
            int n = snprintf(bar, sizeof(bar), "[");
            for (int k = 0; k < width && n < (int)sizeof(bar) - 1; k++) {
                bar[n++] = k < width * pct / 100 ? '#' : '-';
            }
            n += snprintf(bar + n, sizeof(bar) - (size_t)n, "] %d%%", pct);
            cell.cp = c < n ? (uint32_t)(unsigned char)bar[c] : ' ';
            cell.attr = VT_ATTR_BOLD | VT_ATTR_DEF_FG | VT_ATTR_DEF_BG;
            continue;
        }

        uint16_t style = VT_ATTR_DEF_FG | VT_ATTR_DEF_BG;
        uint32_t glyphs[VT_MARK_TEXT];
        if (m->kind == EL_EDIT) {
            char line[VT_MARK_TEXT];
            size_t nn = 0;
            buf_add(line, &nn, sizeof(line), " ");
            buf_add(line, &nn, sizeof(line), m->text);
            buf_add(line, &nn, sizeof(line), ": ");
            buf_add(line, &nn, sizeof(line), m->body);
            buf_add(line, &nn, sizeof(line), vt->edit_id == m->id ? "_ ]" : " ]");
            int count = decode_utf8(line, glyphs, VT_MARK_TEXT);
            if (c >= count) continue;
            cell.cp = glyphs[c];
            style |= VT_ATTR_BOLD;
            cell.attr = style;
            continue;
        }
        if (m->kind == EL_RADIO || m->kind == EL_BADGE || m->kind == EL_METER) {
            char line[VT_MARK_TEXT];
            size_t n = 0;
            if (m->kind == EL_RADIO) {
                char field[VT_MARK_TEXT];
                for (int i = 0; pipe_field(m->body, i, field, sizeof(field)); i++) {
                    buf_add(line, &n, sizeof(line), i == m->value ? "(•) " : "( ) ");
                    buf_add(line, &n, sizeof(line), field);
                    buf_add(line, &n, sizeof(line), "  ");
                }
            } else if (m->kind == EL_BADGE) {
                buf_add(line, &n, sizeof(line), "⟦ ");
                buf_add(line, &n, sizeof(line), m->text);
                buf_add(line, &n, sizeof(line), " ⟧");
            } else {
                int width = vt->cols > 30 ? 12 : 6;
                int pct = pct_of(m->value, m->max);
                int filled = pct * width / 100;
                buf_add(line, &n, sizeof(line), m->text);
                buf_add(line, &n, sizeof(line), " [");
                for (int k = 0; k < width; k++)
                    buf_ch(line, &n, sizeof(line), k < filled ? '=' : '.');
                buf_ch(line, &n, sizeof(line), ']');
                buf_num(line, &n, sizeof(line), pct);
                buf_add(line, &n, sizeof(line), "%");
            }
            int count = decode_utf8(line, glyphs, VT_MARK_TEXT);
            if (c >= count) continue;
            cell.cp = glyphs[c];
            style |= m->kind == EL_BADGE ? VT_ATTR_BOLD | VT_ATTR_REVERSE
                                         : VT_ATTR_BOLD;
            cell.attr = style;
            continue;
        }
        switch (m->kind) {
            case EL_MARK: {
                int idx = c - m->pos;
                if (idx >= 0 && idx < m->len) cell.cp = m->codepoints[idx];
                else if (c >= m->pos && c < m->pos + m->len) cell.cp = ' ';
                else continue;
                style |= VT_ATTR_BOLD | VT_ATTR_UNDER;
                break;
            }
            case EL_LINK:
                if (c >= m->len) continue;
                cell.cp = m->codepoints[c];
                style |= VT_ATTR_UNDER;
                break;
            case EL_BUTTON: {
                char box[VT_MARK_TEXT];
                snprintf(box, sizeof(box), "[ %s ]", m->text);
                int count = decode_utf8(box, glyphs, VT_MARK_TEXT);
                if (c >= count) continue;
                cell.cp = glyphs[c];
                style |= m->value ? VT_ATTR_BOLD : VT_ATTR_HIDDEN;
                break;
            }
            case EL_DETAILS: {
                char line[VT_MARK_TEXT];
                snprintf(line, sizeof(line), "%c %s",
                         m->value ? 'v' : '>', m->text);
                int count = decode_utf8(line, glyphs, VT_MARK_TEXT);
                if (c >= count) continue;
                cell.cp = glyphs[c];
                style |= VT_ATTR_BOLD;
                break;
            }
            case EL_CHECKBOX: {
                char line[VT_MARK_TEXT];
                size_t n = 0;
                buf_add(line, &n, sizeof(line), m->value ? "[x] " : "[ ] ");
                buf_add(line, &n, sizeof(line), m->text);
                int count = decode_utf8(line, glyphs, VT_MARK_TEXT);
                if (c >= count) continue;
                cell.cp = glyphs[c];
                style |= VT_ATTR_BOLD;
                break;
            }
            case EL_SLIDER: {
                char line[VT_MARK_TEXT];
                size_t n = 0;
                int width = vt->cols > 24 ? 16 : 8;
                int pct = pct_of(m->value, m->max);
                if (pct < 0) pct = 0;
                if (pct > 100) pct = 100;
                int filled = pct * width / 100;
                buf_ch(line, &n, sizeof(line), '[');
                for (int k = 0; k < width; k++)
                    buf_ch(line, &n, sizeof(line), k < filled ? '#' : '-');
                buf_add(line, &n, sizeof(line), "] ");
                buf_num(line, &n, sizeof(line), pct);
                buf_add(line, &n, sizeof(line), "% ");
                buf_add(line, &n, sizeof(line), m->text);
                int count = decode_utf8(line, glyphs, VT_MARK_TEXT);
                if (c >= count) continue;
                cell.cp = glyphs[c];
                style |= VT_ATTR_BOLD;
                break;
            }
            case EL_TABS: {
                char line[VT_MARK_TEXT];
                size_t n = 0;
                char field[VT_MARK_TEXT];
                for (int i = 0; pipe_field(m->text, i, field, sizeof(field)); i++) {
                    if (i > 0) {
                        buf_ch(line, &n, sizeof(line), ' ');
                        buf_ch(line, &n, sizeof(line), '|');
                        buf_ch(line, &n, sizeof(line), ' ');
                    }
                    buf_add(line, &n, sizeof(line), i == m->value ? "[" : " ");
                    buf_add(line, &n, sizeof(line), field);
                    buf_add(line, &n, sizeof(line), i == m->value ? "]" : " ");
                }
                buf_ch(line, &n, sizeof(line), ' ');
                if (pipe_field(m->body, m->value, field, sizeof(field)))
                    buf_add(line, &n, sizeof(line), field);
                int count = decode_utf8(line, glyphs, VT_MARK_TEXT);
                if (c >= count) continue;
                cell.cp = glyphs[c];
                style |= VT_ATTR_BOLD;
                break;
            }
            case EL_TABLE: {
                char line[VT_MARK_TEXT];
                size_t n = 0;
                char field[VT_MARK_TEXT];
                buf_add(line, &n, sizeof(line), m->text);
                buf_add(line, &n, sizeof(line), "  ");
                const char* part = m->body;
                for (int row = 0; part != NULL && *part != '\0'; row++) {
                    const char* end = strchr(part, ';');
                    size_t len = end != NULL ? (size_t)(end - part) : strlen(part);
                    buf_add(line, &n, sizeof(line), row == m->value ? ">" : " ");
                    for (size_t k = 0; k < len; k++)
                        buf_ch(line, &n, sizeof(line), part[k]);
                    buf_add(line, &n, sizeof(line), "  ");
                    part = end != NULL ? end + 1 : NULL;
                }
                (void)field;
                int count = decode_utf8(line, glyphs, VT_MARK_TEXT);
                if (c >= count) continue;
                cell.cp = glyphs[c];
                style |= VT_ATTR_BOLD;
                break;
            }
            case EL_SELECT: {
                char line[VT_MARK_TEXT];
                size_t n = 0;
                char field[VT_MARK_TEXT];
                buf_add(line, &n, sizeof(line), "[ ");
                buf_add(line, &n, sizeof(line), m->text);
                buf_add(line, &n, sizeof(line), ": ");
                if (pipe_field(m->body, m->value, field, sizeof(field)))
                    buf_add(line, &n, sizeof(line), field);
                buf_add(line, &n, sizeof(line), " v ]");
                int count = decode_utf8(line, glyphs, VT_MARK_TEXT);
                if (c >= count) continue;
                cell.cp = glyphs[c];
                style |= VT_ATTR_BOLD;
                break;
            }
            case EL_TOAST:
                // Las notificaciones se dibujan solo en su capa flotante.
                continue;
            case EL_INPUT:
            case EL_DIALOG:
                // Only the floating overlay draws modals. Once it closes the
                // element leaves no primitive inline text behind.
                continue;
            default:
                continue;
        }
        cell.attr = style;
    }
    if (vt->modal_h > 0) cell.attr |= VT_ATTR_FAINT;  // backdrop atenuado
    return cell;
}

static bool cell_equal(const VtCell* a, const VtCell* b) {
    return a->cp == b->cp && a->combining == b->combining && a->attr == b->attr &&
           memcmp(a->fg, b->fg, 3) == 0 && memcmp(a->bg, b->bg, 3) == 0;
}

static void append_cursor(char** buf, size_t* len, size_t* cap, int row, int col) {
    char tmp[32];
    int n = snprintf(tmp, sizeof(tmp), "\x1b[%d;%dH", row + 1, col + 1);
    if (n > 0) append(buf, len, cap, tmp, (size_t)n);
}

// Emits only cells that changed since the previous frame. This keeps a moving
// <mark> to a handful of bytes per tick instead of redrawing the whole screen.
char* vt_render(Vt* vt) {
    char* buf = NULL;
    size_t len = 0, cap = 0;
    bool full = !vt->shadow_valid || vt->force_redraw;
    build_modal(vt);
    build_toast(vt);

    if (full) {
        append(&buf, &len, &cap, "\x1b[2J", 4);
        vt->force_redraw = false;
    }

    // Precompute rows that can be overlaid, so the hot per-cell loop never
    // scans the mark table when no mark is on that row.
    uint64_t mark_mask[VT_MAX_ROWS];
    memset(mark_mask, 0, sizeof(mark_mask));
    for (int i = 0; i < VT_MAX_MARKS; i++) {
        if (!vt->marks[i].active || !group_visible(vt, &vt->marks[i])) continue;
        int id = vt->marks[i].line_id;
        for (int r = 0; r < vt->rows; r++) {
            if (line_id_at(vt, r) == id) {
                mark_mask[r] |= (uint64_t)1 << i;
                break;
            }
        }
    }

    bool wrote_cells = false;
    bool in_run = false;
    int run_row = 0, prev_col = -1;
    bool style_set = false;
    uint16_t last_attr = 0;
    uint8_t last_fg[3] = {0}, last_bg[3] = {0};

    for (int r = 0; r < vt->rows; r++) {
        if (!full && !vt->dirty_rows[r]) continue;
        vt->dirty_rows[r] = false;
        for (int c = 0; c < vt->cols; c++) {
            VtCell cell = rendered_cell(vt, r, c, mark_mask[r]);
            if (!full && cell_equal(&cell, &vt->shadow[r][c])) {
                in_run = false;
                continue;
            }

            if (!in_run || run_row != r || prev_col != c - 1) {
                append_cursor(&buf, &len, &cap, r, c);
                in_run = true;
                run_row = r;
                style_set = false;
            }
            if (!style_set || cell.attr != last_attr ||
                memcmp(cell.fg, last_fg, 3) != 0 || memcmp(cell.bg, last_bg, 3) != 0) {
                emit_sgr(vt, &buf, &len, &cap, cell.attr, cell.fg, cell.bg);
                style_set = true;
                last_attr = cell.attr;
                memcpy(last_fg, cell.fg, 3);
                memcpy(last_bg, cell.bg, 3);
            }
            append_cp(&buf, &len, &cap, cell.cp);
            if (cell.combining != 0) append_cp(&buf, &len, &cap, cell.combining);
            wrote_cells = true;
            vt->shadow[r][c] = cell;
            prev_col = c;
        }
        in_run = false;
    }

    if (vt->shadow_valid == false) vt->shadow_valid = true;
    if (vt->cursor_visible != vt->cursor_visible_last) {
        append(&buf, &len, &cap,
               vt->cursor_visible ? "\x1b[?25h" : "\x1b[?25l", 6);
        vt->cursor_visible_last = vt->cursor_visible;
    }
    // Cell writes leave the host cursor at the end of the last run, so we
    // must restore it after every frame that emitted any cell, even when the
    // emulated cursor itself has not moved.
    if (vt->cursor_visible &&
        (wrote_cells || vt->cx != vt->cursor_shown_x ||
         vt->cy != vt->cursor_shown_y)) {
        append_cursor(&buf, &len, &cap, vt->cy, vt->cx);
        vt->cursor_shown_x = vt->cx;
        vt->cursor_shown_y = vt->cy;
    }

    vt->dirty = false;
    if (buf == NULL) {
        buf = malloc(1);
        if (buf != NULL) buf[0] = '\0';
    }
    return buf;
}

uint32_t vt_cell(const Vt* vt, int row, int col) {
    if (row < 0 || row >= vt->rows || col < 0 || col >= vt->cols) return 0;
    return (vt->in_alt ? vt->alt[row] : vt->cells[row])[col].cp;
}

uint16_t vt_cell_attr(const Vt* vt, int row, int col) {
    if (row < 0 || row >= vt->rows || col < 0 || col >= vt->cols) return 0;
    return (vt->in_alt ? vt->alt[row] : vt->cells[row])[col].attr;
}

int vt_cursor_x(const Vt* vt) { return vt->cx; }
int vt_cursor_y(const Vt* vt) { return vt->cy; }
bool vt_mark_active(const Vt* vt, int index) {
    return index >= 0 && index < VT_MAX_MARKS && vt->marks[index].active;
}
int vt_mark_row(const Vt* vt, int index) {
    return index >= 0 && index < VT_MAX_MARKS ? vt->marks[index].row : -1;
}
const char* vt_title(const Vt* vt) { return vt->title; }
bool vt_bracketed_paste(const Vt* vt) { return vt->bracketed_paste; }
