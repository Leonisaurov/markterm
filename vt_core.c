#include "vt_internal.h"

/* Cross-TU functions (defined in vt_parser.c / vt_elements.c / vt_render.c) */
void mark_dirty(Vt* vt, int row);
void palette256(int idx, uint8_t out[3]);
void clear_marks(Vt* vt);
void clear_marks_on_row(Vt* vt, int row);
void show_event(Vt* vt, int line_id, const char* text, int start_col);
void show_event_ex(Vt* vt, int line_id, const char* text, int start_col, bool force);
void dirty_modal_rows(Vt* vt);


#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

enum { S_GROUND, S_ESC, S_CSI, S_CSI_PENDING, S_CSI_DOLLAR,
       S_OSC, S_OSC_ESC, S_CHARSET };

void append(char** buf, size_t* len, size_t* cap, const char* text, size_t n) {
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

void append_cp(char** buf, size_t* len, size_t* cap, uint32_t cp) {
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

int pct_of(int value, int max) {
    if (max <= 0 || value <= 0) return 0;
    if (value >= max) return 100;
    return (int)(((int64_t)value * 100) / max);
}

static int hex_digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

typedef struct {
    const char* name;
    uint8_t rgb[3];
} NamedColor;

/* Curated palette: the same names are understood by the Python demo helper. */
static const NamedColor named_colors[] = {
    {"black",   {15, 23, 42}},   {"slate",  {100, 116, 139}},
    {"gray",    {148, 163, 184}},{"silver", {203, 213, 225}},
    {"white",   {241, 245, 249}},{"navy",   {30, 58, 138}},
    {"red",     {248, 113, 113}},{"crimson",{225, 29, 72}},
    {"coral",   {255, 127, 107}},{"orange", {251, 146, 60}},
    {"amber",   {245, 158, 11}}, {"gold",   {234, 179, 8}},
    {"yellow",  {250, 204, 21}}, {"lime",   {163, 230, 53}},
    {"green",   {74, 222, 128}}, {"emerald",{16, 185, 129}},
    {"teal",    {45, 212, 191}}, {"cyan",   {34, 211, 238}},
    {"sky",     {56, 189, 248}}, {"blue",   {96, 165, 250}},
    {"indigo",  {129, 140, 248}},{"violet", {167, 139, 250}},
    {"purple",  {192, 132, 252}},{"magenta",{232, 121, 249}},
    {"pink",    {244, 114, 182}},{"ink",    {2, 6, 23}},
};

bool parse_color(const char* text, uint8_t rgb[3]) {
    if (text == NULL || text[0] == '\0') return false;
    if (text[0] == '#' && strlen(text) == 7) {
        uint8_t value[3];
        for (int i = 0; i < 3; i++) {
            int hi = hex_digit(text[1 + i * 2]);
            int lo = hex_digit(text[2 + i * 2]);
            if (hi < 0 || lo < 0) return false;
            value[i] = (uint8_t)((hi << 4) | lo);
        }
        memcpy(rgb, value, 3);
        return true;
    }
    for (size_t i = 0; i < sizeof(named_colors) / sizeof(named_colors[0]); i++) {
        if (strcasecmp(text, named_colors[i].name) == 0) {
            memcpy(rgb, named_colors[i].rgb, 3);
            return true;
        }
    }
    return false;
}

uint16_t parse_attr_tokens(const char* text) {
    uint16_t out = 0;
    if (text == NULL) return 0;
    const char* p = text;
    while (*p != '\0') {
        while (*p != '\0' && strchr(" ,+|", *p) != NULL) p++;
        const char* start = p;
        while (*p != '\0' && strchr(" ,+|", *p) == NULL) p++;
        size_t len = (size_t)(p - start);
        if (len == 0) continue;
        char token[32];
        if (len >= sizeof(token)) len = sizeof(token) - 1;
        memcpy(token, start, len);
        token[len] = '\0';
        if (strcasecmp(token, "bold") == 0) out |= VT_ATTR_BOLD;
        else if (strcasecmp(token, "faint") == 0 || strcasecmp(token, "dim") == 0) out |= VT_ATTR_FAINT;
        else if (strcasecmp(token, "italic") == 0) out |= VT_ATTR_ITALIC;
        else if (strcasecmp(token, "underline") == 0 || strcasecmp(token, "under") == 0) out |= VT_ATTR_UNDER;
        else if (strcasecmp(token, "blink") == 0) out |= VT_ATTR_BLINK;
        else if (strcasecmp(token, "reverse") == 0) out |= VT_ATTR_REVERSE;
        else if (strcasecmp(token, "hidden") == 0) out |= VT_ATTR_HIDDEN;
        else if (strcasecmp(token, "strike") == 0) out |= VT_ATTR_STRIKE;
        else if (strcasecmp(token, "none") == 0 || strcasecmp(token, "plain") == 0) return 0;
    }
    return out;
}

static bool style_field_unset(const char* s) {
    return s == NULL || s[0] == '\0' || strcasecmp(s, "-") == 0 ||
           strcasecmp(s, "default") == 0 || strcasecmp(s, "inherit") == 0 ||
           strcasecmp(s, "auto") == 0 || strcasecmp(s, "reset") == 0;
}

bool parse_style_fields(char** fields, VtStyle* out) {
    memset(out, 0, sizeof(*out));
    if (fields == NULL) return false;
    if (!style_field_unset(fields[0]) && parse_color(fields[0], out->fg))
        out->mask |= (uint8_t)VT_STYLE_FG;
    if (!style_field_unset(fields[1]) && parse_color(fields[1], out->bg))
        out->mask |= (uint8_t)VT_STYLE_BG;
    if (!style_field_unset(fields[2])) {
        out->attr = parse_attr_tokens(fields[2]);
        out->mask |= (uint8_t)VT_STYLE_ATTR;
    }
    return out->mask != 0;
}

void inherit_style(VtMark* mark, const VtStyle* pending) {
    if (pending != NULL) mark->style = *pending;
}

void merge_style(VtStyle* dst, const VtStyle* src) {
    if (src->mask & VT_STYLE_FG) {
        memcpy(dst->fg, src->fg, 3);
        dst->mask |= (uint8_t)VT_STYLE_FG;
    }
    if (src->mask & VT_STYLE_BG) {
        memcpy(dst->bg, src->bg, 3);
        dst->mask |= (uint8_t)VT_STYLE_BG;
    }
    if (src->mask & VT_STYLE_ATTR) {
        dst->attr = src->attr;
        dst->mask |= (uint8_t)VT_STYLE_ATTR;
    }
}

bool group_visible(const Vt* vt, const VtMark* m) {
    // Los elementos pertenecen a la pantalla principal: mientras una app
    // ocupa la pantalla alternativa quedan ocultos, pero no se destruyen.
    if (vt->in_alt) return false;
    return m->group == 0 || m->group == vt->active_group;
}

void mark_dirty_for_line(Vt* vt, int line_id) {
    for (int r = 0; r < vt->rows; r++) {
        if (line_id_at(vt, r) == line_id) mark_dirty(vt, r);
    }
}

void blank_cell(Vt* vt, VtCell* cell) {
    cell->cp = ' ';
    cell->combining = 0;
    memcpy(cell->fg, vt->fg, 3);
    memcpy(cell->bg, vt->bg, 3);
    cell->fg_color = vt->fg_color;
    cell->bg_color = vt->bg_color;
    cell->attr = vt->attr;
}

void clear_cell(VtCell* cell) {
    cell->cp = ' ';
    cell->combining = 0;
    memset(cell->fg, 0, 3);
    memset(cell->bg, 0, 3);
    /* Sin canal explícito: el anfitrión aporta su color por defecto. */
    cell->fg_color = VT_COLOR_DEFAULT;
    cell->bg_color = VT_COLOR_DEFAULT;
    cell->attr = VT_ATTR_DEF_FG | VT_ATTR_DEF_BG;
}

/*
 * Convierte un índice de la paleta ANSI/256 al RGB que el anfitrión usará.
 * El resultado también se guarda en la celda: es una instantánea útil para
 * depuración y para tests, pero la fuente de verdad es el índice codificado con VT_COLOR_MAKE_INDEX(),
 * de modo que un cambio de paleta en el anfitrión afecta a las celdas ya pintadas.
 */
void palette_index_rgb(int idx, uint8_t out[3]) {
    if (idx < 0) idx = 0;
    if (idx < 16) {
        static const uint8_t ansi[16][3] = {
            {0, 0, 0}, {205, 0, 0}, {0, 205, 0}, {205, 205, 0},
            {0, 0, 205}, {205, 0, 205}, {0, 205, 205}, {229, 229, 229},
            {127, 127, 127}, {255, 0, 0}, {0, 255, 0}, {255, 255, 0},
            {0, 0, 255}, {255, 0, 255}, {0, 255, 255}, {255, 255, 255},
        };
        memcpy(out, ansi[idx], 3);
        return;
    }
    if (idx < 232) {
        int n = idx - 16;
        int r = n / 36, g = (n % 36) / 6, b = n % 6;
        out[0] = (uint8_t)(r ? 55 + 40 * r : 0);
        out[1] = (uint8_t)(g ? 55 + 40 * g : 0);
        out[2] = (uint8_t)(b ? 55 + 40 * b : 0);
        return;
    }
    uint8_t gray = (uint8_t)(8 + 10 * (idx - 232));
    out[0] = out[1] = out[2] = gray;
}

void reset_attributes(Vt* vt) {
    vt->attr = VT_ATTR_DEF_FG | VT_ATTR_DEF_BG;
    vt->fg_color = VT_COLOR_DEFAULT;
    vt->bg_color = VT_COLOR_DEFAULT;
    memset(vt->fg, 0, 3);
    memset(vt->bg, 0, 3);
}

void reset_lines(Vt* vt) {
    for (int r = 0; r < VT_MAX_ROWS; r++) vt->line_ids[r] = r + 1;
    vt->next_line_id = VT_MAX_ROWS + 1;
}

void reset_state(Vt* vt) {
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
    char* render_buf = vt->render_buf;
    size_t render_cap = vt->render_cap;
    char* graphics_buf = vt->graphics_buf;
    size_t graphics_cap = vt->graphics_cap;
    if (vt->marks != NULL && vt->marks_cap > 0) {
        for (int i = 0; i < vt->marks_cap; i++) free(vt->marks[i].image_pixels);
        free(vt->marks);
        free(vt->image_slots);
    }
    memset(vt, 0, sizeof(*vt));
    vt->render_buf = render_buf;
    vt->render_cap = render_cap;
    vt->graphics_buf = graphics_buf;
    vt->graphics_cap = graphics_cap;
    vt->render_len = 0;
    if (vt->render_buf != NULL) vt->render_buf[0] = '\0';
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
    vt->reg_x = 0;
    vt->theme = 0;
    vt->edit_id = 0;
    vt->focus_index = -1;
    vt->focus_mode = false;
    vt->drag_id = 0;
    vt->marks_cap = VT_MAX_MARKS;
    vt->marks = calloc((size_t)vt->marks_cap, sizeof(VtMark));
    vt->image_slots = calloc((size_t)vt->marks_cap, sizeof(VtImageSlot));
    if (vt->marks == NULL || vt->image_slots == NULL) {
        free(vt->marks);
        free(vt->image_slots);
        vt->marks = NULL;
        vt->image_slots = NULL;
        vt->marks_cap = 0;
    }
    vt->spawn_count = 0;
    for (int i = 0; i < VT_MAX_SPAWN_FDS; i++) vt->spawn_fds[i] = -1;
    for (int i = 0; i < VT_MAX_VIDEOS; i++) vt->videos[i].fd = -1;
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

void vt_deinit(Vt* vt) {
    if (vt == NULL) return;
    video_shutdown(vt);
    for (int i = 0; i < vt->spawn_count; i++) {
        if (vt->spawn_fds[i] >= 0) { close(vt->spawn_fds[i]); vt->spawn_fds[i] = -1; }
    }
    vt->spawn_count = 0;
    for (int i = 0; i < vt->marks_cap; i++) {
        free(vt->marks[i].image_pixels);
        vt->marks[i].image_pixels = NULL;
    }
    free(vt->marks);
    vt->marks = NULL;
    free(vt->image_slots);
    vt->image_slots = NULL;
    vt->marks_cap = 0;
    free(vt->render_buf);
    vt->render_buf = NULL;
    vt->render_len = 0;
    vt->render_cap = 0;
    free(vt->graphics_buf);
    vt->graphics_buf = NULL;
    vt->graphics_cap = 0;
}

void vt_resize(Vt* vt, int rows, int cols) {
    if (rows <= 0 || rows > VT_MAX_ROWS || cols <= 0 || cols > VT_MAX_COLS) return;
    int old_rows = vt->rows;
    vt->dirty = true;
    vt->force_redraw = true;

    // Redistribución vertical: al encoger, las filas superiores pasan al
    // historial (se conserva el prompt abajo); al crecer se añaden filas
    // limpias al final. La pantalla alternativa no tiene scrollback.
    if (!vt->in_alt && rows < old_rows) {
        int drop = old_rows - rows;
        for (int n = 0; n < drop; n++) {
            memcpy(vt->history[vt->hist_head], vt->cells[0],
                   (size_t)vt->cols * sizeof(VtCell));
            vt->history_line_ids[vt->hist_head] = vt->line_ids[0];
            vt->hist_head = (vt->hist_head + 1) % VT_SCROLLBACK;
            if (vt->hist_count < VT_SCROLLBACK) vt->hist_count++;
            for (int r = 0; r < old_rows - 1; r++) {
                memcpy(vt->cells[r], vt->cells[r + 1],
                       (size_t)vt->cols * sizeof(VtCell));
                vt->line_ids[r] = vt->line_ids[r + 1];
                vt->event_start[r] = vt->event_start[r + 1];
                vt->event_line[r] = vt->event_line[r + 1];
            }
            if (vt->cy > 0) vt->cy--;
            for (int i = 0; i < vt->marks_cap; i++) {
                if (vt->marks[i].active && vt->marks[i].row > 0)
                    vt->marks[i].row--;
            }
        }
    } else if (!vt->in_alt && rows > old_rows) {
        for (int r = old_rows; r < rows; r++) {
            for (int c = 0; c < cols; c++) clear_cell(&vt->cells[r][c]);
            vt->line_ids[r] = vt->next_line_id++;
            vt->event_start[r] = -1;
            vt->event_line[r] = -1;
        }
    }

    vt->rows = rows;
    vt->cols = cols;
    if (vt->cx >= cols) vt->cx = cols - 1;
    if (vt->cy >= rows) vt->cy = rows - 1;
    if (vt->bottom >= rows || vt->bottom < vt->top) vt->bottom = rows - 1;
    for (int i = 0; i < vt->marks_cap; i++) {
        if (!vt->marks[i].active) continue;
        if (vt->marks[i].row >= rows) vt->marks[i].row = rows - 1;
        if (vt->marks[i].x >= cols) vt->marks[i].x = cols - 1;
    }
    vt_sweep_expelled(vt);
}

VtCell* current(Vt* vt) {
    return vt->in_alt ? vt->alt[vt->cy] : vt->cells[vt->cy];
}

void erase(Vt* vt, int r1, int r2, int c1, int c2) {
    for (int r = r1; r <= r2; r++) {
        mark_dirty(vt, r);
        VtCell* row = vt->in_alt ? vt->alt[r] : vt->cells[r];
        for (int c = c1; c <= c2; c++) clear_cell(&row[c]);
    }
}

int insert_blank_lines(Vt* vt, int at, int count) {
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
    for (int i = 0; i < vt->marks_cap; i++) {
        VtMark* m = &vt->marks[i];
        if (m->active && m->row > at) m->row += count;
    }
    for (int r = 0; r < vt->rows; r++) mark_dirty(vt, r);
    vt->dirty = true;
    return count;
}

int delete_lines(Vt* vt, int at, int count) {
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
    for (int i = 0; i < vt->marks_cap; i++) {
        VtMark* m = &vt->marks[i];
        if (m->active && m->row > at + count) m->row -= count;
    }
    for (int r = 0; r < vt->rows; r++) mark_dirty(vt, r);
    vt->dirty = true;
    return count;
}

void write_text_row(Vt* vt, int r, const char* text, uint16_t attr) {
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

void scroll_region(Vt* vt, int count, bool up) {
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
        for (int m = 0; m < vt->marks_cap; m++) {
            VtMark* mark = &vt->marks[m];
            if (!mark->active) continue;
            mark->row += up ? -1 : 1;
            if (mark->row < 0) mark->row = 0;
            if (mark->row >= vt->rows) mark->row = vt->rows - 1;
        }
    }
    // Las líneas que salieron del anillo de scrollback ya no existen: sus
    // componentes se expulsan y liberan recursos en vez de quedar invisibles
    // ocupando una entrada para siempre.
    vt_sweep_expelled(vt);
}

void index_down(Vt* vt) {
    if (vt->cy == vt->bottom) scroll_region(vt, 1, true);
    else if (vt->cy < vt->rows - 1) vt->cy++;
}

void reverse_index(Vt* vt) {
    if (vt->cy == vt->top) scroll_region(vt, 1, false);
    else if (vt->cy > 0) vt->cy--;
}

bool is_wide(uint32_t cp) {
    return (cp >= 0x1100 && cp <= 0x115f) ||
           (cp >= 0x2e80 && cp <= 0xa4cf) ||
           (cp >= 0xac00 && cp <= 0xd7a3) ||
           (cp >= 0xf900 && cp <= 0xfaff) ||
           (cp >= 0xfe30 && cp <= 0xfe6f) ||
           (cp >= 0xff00 && cp <= 0xff60) ||
           (cp >= 0x1f300 && cp <= 0x1faff);
}

bool is_combining(uint32_t cp) {
    return (cp >= 0x0300 && cp <= 0x036f) || (cp >= 0x0483 && cp <= 0x0489) ||
           (cp >= 0x0591 && cp <= 0x05bd) || (cp >= 0x1ab0 && cp <= 0x1aff) ||
           (cp >= 0x1dc0 && cp <= 0x1dff) || (cp >= 0x20d0 && cp <= 0x20ff) ||
           (cp >= 0xfe20 && cp <= 0xfe2f);
}

void put_cp(Vt* vt, uint32_t cp) {
    bool wide = false;
    if (cp >= 0x300) {
        if (is_combining(cp) && vt->cx > 0) {
            current(vt)[vt->cx - 1].combining = cp;
            return;
        }
        wide = is_wide(cp);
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
    row[vt->cx].attr |= wide ? VT_ATTR_WIDE : 0;
    vt->last_cp = cp;
    vt->cx++;
    if (wide && vt->cx < vt->cols) {
        blank_cell(vt, &row[vt->cx]);
        row[vt->cx].cp = 0;
        row[vt->cx].attr |= VT_ATTR_WIDE;
        vt->cx++;
    }
    if (!vt->autowrap && vt->cx >= vt->cols) vt->cx = vt->cols - 1;
}

int decode_utf8(const char* text, uint32_t* out, int max) {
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

static void set_index_color(Vt* vt, int is_bg, int idx) {
    if (idx < 0) idx = 0;
    if (idx > 255) idx = 255;
    uint8_t* dst = is_bg ? vt->bg : vt->fg;
    palette_index_rgb(idx, dst);
    if (is_bg) vt->bg_color = VT_COLOR_MAKE_INDEX(idx);
    else vt->fg_color = VT_COLOR_MAKE_INDEX(idx);
}

void sgr(Vt* vt, const int* p, int count) {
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
        else if (v == 22) vt->attr &= (uint16_t)~(VT_ATTR_BOLD | VT_ATTR_FAINT);
        else if (v == 23) vt->attr &= (uint16_t)~VT_ATTR_ITALIC;
        else if (v == 24) vt->attr &= (uint16_t)~VT_ATTR_UNDER;
        else if (v == 25) vt->attr &= (uint16_t)~VT_ATTR_BLINK;
        else if (v == 27) vt->attr &= (uint16_t)~VT_ATTR_REVERSE;
        else if (v == 28) vt->attr &= (uint16_t)~VT_ATTR_HIDDEN;
        else if (v == 29) vt->attr &= (uint16_t)~VT_ATTR_STRIKE;
        else if (v >= 30 && v <= 37) {
            set_index_color(vt, 0, v - 30);
            vt->attr &= (uint16_t)~VT_ATTR_DEF_FG;
        } else if (v == 38 && i + 4 < count && p[i + 1] == 2) {
            vt->fg[0] = (uint8_t)p[i + 2];
            vt->fg[1] = (uint8_t)p[i + 3];
            vt->fg[2] = (uint8_t)p[i + 4];
            vt->fg_color = VT_COLOR_SET_RGB;
            vt->attr &= (uint16_t)~VT_ATTR_DEF_FG;
            i += 4;
        } else if (v == 38 && i + 1 < count && p[i + 1] == 5 && i + 2 < count) {
            int idx = p[i + 2];
            if (idx < 0) idx = 0;
            if (idx > 255) idx = 255;
            set_index_color(vt, 0, idx);
            vt->attr &= (uint16_t)~VT_ATTR_DEF_FG;
            i += 2;
        } else if (v == 38 || v == 48) {
            /* 38/48:n:pi;false:... y 38/48;2;r;g;b se recorren como TrueColor
             * y 38/48;5;n como índice; cualquier otra forma se ignora sin
             * dejar el canal a medias. */
            if (i + 1 < count && p[i + 1] == 2 && i + 4 < count) {
                if (v == 38) {
                    vt->fg[0] = (uint8_t)p[i + 2];
                    vt->fg[1] = (uint8_t)p[i + 3];
                    vt->fg[2] = (uint8_t)p[i + 4];
                    vt->fg_color = VT_COLOR_SET_RGB;
                } else {
                    vt->bg[0] = (uint8_t)p[i + 2];
                    vt->bg[1] = (uint8_t)p[i + 3];
                    vt->bg[2] = (uint8_t)p[i + 4];
                    vt->bg_color = VT_COLOR_SET_RGB;
                }
                vt->attr &= (uint16_t)~((v == 38) ? VT_ATTR_DEF_FG : VT_ATTR_DEF_BG);
                i += 4;
            } else if (i + 1 < count && p[i + 1] == 5 && i + 2 < count) {
                int idx = p[i + 2];
                if (idx < 0) idx = 0;
                if (idx > 255) idx = 255;
                set_index_color(vt, v == 48, idx);
                vt->attr &= (uint16_t)~((v == 38) ? VT_ATTR_DEF_FG : VT_ATTR_DEF_BG);
                i += 2;
            }
        } else if (v == 39) {
            vt->fg_color = VT_COLOR_DEFAULT;
            vt->attr |= VT_ATTR_DEF_FG;
        } else if (v >= 40 && v <= 47) {
            set_index_color(vt, 1, v - 40);
            vt->attr &= (uint16_t)~VT_ATTR_DEF_BG;
        } else if (v == 49) {
            vt->bg_color = VT_COLOR_DEFAULT;
            vt->attr |= VT_ATTR_DEF_BG;
        } else if (v >= 90 && v <= 97) {
            set_index_color(vt, 0, v - 90 + 8);
            vt->attr &= (uint16_t)~VT_ATTR_DEF_FG;
        } else if (v >= 100 && v <= 107) {
            set_index_color(vt, 1, v - 100 + 8);
            vt->attr &= (uint16_t)~VT_ATTR_DEF_BG;
        }
    }
}

void set_scroll_region(Vt* vt, int top, int bottom) {
    if (top < 0) top = 0;
    if (bottom <= top || bottom >= vt->rows) bottom = vt->rows - 1;
    if (top >= bottom) return;
    vt->top = top;
    vt->bottom = bottom;
    vt->cy = top;
    vt->cx = 0;
}

bool pipe_field(const char* s, int idx, char* out, size_t cap) {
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

void buf_add(char* dst, size_t* n, size_t cap, const char* s) {
    while (*s != '\0' && *n + 1 < cap) dst[(*n)++] = *s++;
    dst[*n] = '\0';
}

void buf_ch(char* dst, size_t* n, size_t cap, char ch) {
    if (*n + 1 < cap) dst[(*n)++] = ch;
    dst[*n] = '\0';
}

void buf_num(char* dst, size_t* n, size_t cap, int v) {
    char tmp[16];
    int len = snprintf(tmp, sizeof(tmp), "%d", v);
    for (int i = 0; i < len && *n + 1 < cap; i++) dst[(*n)++] = tmp[i];
    dst[*n] = '\0';
}

int history_index(Vt* vt, int r) {
    int idx = vt->hist_count - vt->view + r;
    if (idx < 0 || idx >= vt->hist_count) return -1;
    return (vt->hist_head - vt->hist_count + idx + VT_SCROLLBACK) % VT_SCROLLBACK;
}

VtCell* row_at(Vt* vt, int r) {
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