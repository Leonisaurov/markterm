#define _POSIX_C_SOURCE 200809L
#include "vt_internal.h"

#include <ctype.h>

/* From vt_core.c */
void mark_dirty(Vt* vt, int row);
void mark_dirty_for_line(Vt* vt, int line_id);
void erase(Vt* vt, int r1, int r2, int c1, int c2);
int insert_blank_lines(Vt* vt, int at, int count);
int delete_lines(Vt* vt, int at, int count);
void write_text_row(Vt* vt, int r, const char* text, uint16_t attr);
void blank_cell(Vt* vt, VtCell* cell);
int next_free_id(Vt* vt);

/* From vt_core.c */
void scroll_region(Vt* vt, int count, bool up);
int split_fields(char* s, char sep, char** out, int max);
int toast_expiry(Vt* vt, int ticks);
void dirty_modal_rows(Vt* vt);

/* From vt_parser.c */
void reply(Vt* vt, const char* data, size_t len);


#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>


static bool details_expand(Vt* vt, VtMark* m);
static int element_visual_width(const Vt* vt, const VtMark* m);
static void details_collapse(Vt* vt, VtMark* m);
static void details_refresh(Vt* vt, VtMark* m);

int next_free_id(Vt* vt) {
    int id = vt->next_auto_id;
    if (vt->next_auto_id < INT_MAX) vt->next_auto_id++;
    while (find_element(vt, id) != NULL) {
        if (vt->next_auto_id < INT_MAX) id = vt->next_auto_id++;
        else if (id > 1) id--;  /* saturado: busca hacia abajo, sin desbordar */
        else return -1;         /* no hay id libre */
    }
    return id;
}

void show_event_ex(Vt* vt, int line_id, const char* text,
                          int start_col, bool force);

void mark_dirty(Vt* vt, int row) {
    if (row >= 0 && row < VT_MAX_ROWS) vt->dirty_rows[row] = true;
}

/* Devuelve una entrada libre. Si todas están ocupadas duplica la capacidad y
 * conserva la identidad por índice; los punteros se reobtienen tras crecer. */
static VtMark* free_mark_slot(Vt* vt) {
    for (int i = 0; i < vt->marks_cap; i++) {
        if (!vt->marks[i].active) return &vt->marks[i];
    }
    int old = vt->marks_cap;
    int next = old > 0 ? old * 2 : VT_MAX_MARKS;
    if (next < VT_MAX_MARKS) next = VT_MAX_MARKS;
    if (next > 65536) return NULL;
    VtMark* nm = calloc((size_t)next, sizeof(VtMark));
    VtImageSlot* ns = calloc((size_t)next, sizeof(VtImageSlot));
    if (nm == NULL || ns == NULL) {
        free(nm);
        free(ns);
        return NULL;
    }
    if (old > 0) {
        memcpy(nm, vt->marks, (size_t)old * sizeof(VtMark));
        memcpy(ns, vt->image_slots, (size_t)old * sizeof(VtImageSlot));
    }
    free(vt->marks);
    free(vt->image_slots);
    vt->marks = nm;
    vt->image_slots = ns;
    vt->marks_cap = next;
    return &vt->marks[old];
}

void set_mark(Vt* vt, const char* text) {
    VtMark* m = free_mark_slot(vt);
    if (m == NULL) return;
    image_release(m);
    memset(m, 0, sizeof(*m));
    m->row = vt->cy;
    m->line_id = vt->line_ids[vt->cy];
    m->x = vt->reg_x;
    m->group = vt->reg_group;
    inherit_style(m, &vt->reg_style);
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
}

VtMark* alloc_element(Vt* vt, int kind, int id) {
    VtMark* m = free_mark_slot(vt);
    if (m == NULL) return NULL;
    image_release(m);
    memset(m, 0, sizeof(*m));
    m->row = vt->cy;
    m->line_id = vt->line_ids[vt->cy];
    m->x = vt->reg_x;
    m->kind = kind;
    m->id = id;
    m->group = vt->reg_group;
    inherit_style(m, &vt->reg_style);
    m->value = 1;
    m->active = true;
    mark_dirty(vt, vt->cy);
    return m;
}

void set_element_text(VtMark* m, const char* text) {
    size_t n = strlen(text);
    if (n >= VT_MARK_TEXT) n = VT_MARK_TEXT - 1;
    memcpy(m->text, text, n);
    m->text[n] = '\0';
    m->len = decode_utf8(m->text, m->codepoints, VT_MARK_TEXT);
}

int menu_count(const VtMark* m) {
    if (m == NULL || m->body[0] == '\0') return 0;
    int count = 1;
    for (const char* p = m->body; *p != '\0'; p++) {
        if (*p == '~') count++;
    }
    return count;
}

static const char* menu_part(const VtMark* m, int index, size_t* len) {
    if (m == NULL || index < 0) return NULL;
    const char* part = m->body;
    for (int i = 0; part != NULL; i++) {
        const char* end = strchr(part, '~');
        size_t n = end != NULL ? (size_t)(end - part) : strlen(part);
        if (i == index) {
            *len = n;
            return part;
        }
        part = end != NULL ? end + 1 : NULL;
    }
    return NULL;
}

static void copy_trimmed(char* out, size_t cap, const char* text, size_t len) {
    if (cap == 0) return;
    size_t start = 0;
    while (start < len && (text[start] == ' ' || text[start] == '\t')) start++;
    while (len > start && (text[len - 1] == ' ' || text[len - 1] == '\t')) len--;
    size_t n = len - start;
    if (n >= cap) n = cap - 1;
    memcpy(out, text + start, n);
    out[n] = '\0';
}

bool menu_item(const VtMark* m, int index, char* label, size_t label_cap,
               char* action, size_t action_cap) {
    if (label_cap > 0) label[0] = '\0';
    if (action_cap > 0) action[0] = '\0';
    size_t len = 0;
    const char* part = menu_part(m, index, &len);
    if (part == NULL) return false;
    const char* eq = memchr(part, '=', len);
    size_t label_len = eq != NULL ? (size_t)(eq - part) : len;
    copy_trimmed(label, label_cap, part, label_len);
    if (eq != NULL) {
        copy_trimmed(action, action_cap, eq + 1, len - label_len - 1);
    } else if (m != NULL && action_cap > 0) {
        size_t n = strlen(m->action);
        if (n >= action_cap) n = action_cap - 1;
        memcpy(action, m->action, n);
        action[n] = '\0';
    }
    return true;
}

VtMark* find_element(Vt* vt, int id) {
    for (int i = 0; i < vt->marks_cap; i++) {
        if (vt->marks[i].active && vt->marks[i].id == id) return &vt->marks[i];
    }
    return NULL;
}

void set_separator(Vt* vt, int id) {
    VtMark* m = free_mark_slot(vt);
    if (m == NULL) return;
    image_release(m);
    memset(m, 0, sizeof(*m));
    m->row = vt->cy;
    m->line_id = vt->line_ids[vt->cy];
    m->kind = EL_HR;
    m->id = id;
    inherit_style(m, &vt->reg_style);
    mark_dirty(vt, vt->cy);
    m->active = true;
}

void clear_marks(Vt* vt) {
    for (int m = 0; m < vt->marks_cap; m++) {
        if (!vt->marks[m].active) continue;
        mark_dirty_for_line(vt, vt->marks[m].line_id);
        image_release_dirty(vt, &vt->marks[m]);
        vt->marks[m].active = false;
    }
    vt->focus_mode = false;
    vt->focus_index = -1;
}

void clear_marks_on_row(Vt* vt, int row) {
    int line_id = vt->line_ids[row];
    for (int m = 0; m < vt->marks_cap; m++) {
        if (vt->marks[m].active && vt->marks[m].line_id == line_id) {
            image_release_dirty(vt, &vt->marks[m]);
            vt->marks[m].active = false;
            mark_dirty(vt, vt->marks[m].row);
        }
    }
}

static int element_top_row(const Vt* vt, const VtMark* m) {
    for (int r = 0; r < vt->rows; r++) {
        if (line_id_at((Vt*)vt, r) == m->line_id) return r;
    }
    return -1;
}

bool vt_line_id_alive(Vt* vt, int line_id) {
    if (line_id <= 0) return false;
    if (vt->in_alt) return true;
    for (int r = 0; r < vt->rows; r++) {
        if (vt->line_ids[r] == line_id) return true;
    }
    for (int i = 0; i < vt->hist_count; i++) {
        int actual = (vt->hist_head - vt->hist_count + i + VT_SCROLLBACK)
                     % VT_SCROLLBACK;
        if (vt->history_line_ids[actual] == line_id) return true;
    }
    return false;
}

/* Un componente cuya línea ya salió del historial queda expulsado: a
 * diferencia de oculto (panel inactivo o alt screen), sus recursos se liberan
 * y su entrada queda reutilizable. */
void vt_sweep_expelled(Vt* vt) {
    if (vt->in_alt) return;
    for (int i = 0; i < vt->marks_cap; i++) {
        VtMark* m = &vt->marks[i];
        if (!m->active) continue;
        if (vt_line_id_alive(vt, m->line_id)) continue;
        image_release(m);
        m->active = false;
        m->expelled = true;
        if (vt->focus_index == i) {
            vt->focus_mode = false;
            vt->focus_index = -1;
        }
        if (vt->edit_id == m->id) vt->edit_id = 0;
        if (vt->toast_id == m->id) vt->toast_id = 0;
        if (vt->drag_id == m->id) vt->drag_id = 0;
        if (vt->modal_active && vt->modal_id == m->id) vt->modal_active = false;
        vt->dirty = true;
    }
}

int mark_visible_top(Vt* vt, const VtMark* m) {
    int line_id = m->line_id;
    for (int r = 0; r < vt->rows; r++) {
        if (line_id_at(vt, r) == line_id) return r;
    }
    // El ancla pudo quedar justo por encima de la ventana, en el historial:
    // las imágenes se recortan por arriba en vez de desaparecer de golpe.
    for (int idx = vt->hist_count - 1; idx >= 0; idx--) {
        int actual = (vt->hist_head - vt->hist_count + idx + VT_SCROLLBACK)
                     % VT_SCROLLBACK;
        if (vt->history_line_ids[actual] == line_id)
            return (idx - vt->hist_count) + vt->view;
    }
    // Con scrollback activo el ancla puede estar en la pantalla pero fuera de
    // la ventana visible; se devuelve su fila desplazada.
    for (int sr = 0; sr < vt->rows; sr++) {
        if (vt->line_ids[sr] == line_id) return sr + vt->view;
    }
    return INT_MIN;
}

int list_item_count(const VtMark* m) {
    if (m == NULL || m->body[0] == '\0') return 0;
    int count = 1;
    for (const char* p = m->body; *p != '\0'; p++) {
        if (*p == '|') count++;
    }
    return count;
}

void list_part(const VtMark* m, int index, char* out, size_t cap) {
    if (cap == 0) return;
    out[0] = '\0';
    if (m == NULL || index < 0) return;
    const char* part = m->body;
    for (int i = 0; part != NULL; i++) {
        const char* end = strchr(part, '|');
        size_t n = end != NULL ? (size_t)(end - part) : strlen(part);
        if (i == index) {
            if (n >= cap) n = cap - 1;
            memcpy(out, part, n);
            out[n] = '\0';
            return;
        }
        part = end != NULL ? end + 1 : NULL;
    }
}

// Las filas de la lista son texto VT real, como el bloque de <details>: asi
// scrollean con la pantalla y no hace falta que el renderer pinte multfila.
static void list_paint(Vt* vt, VtMark* m) {
    if (m == NULL || m->kind != EL_LIST) return;
    int top = element_top_row(vt, m);
    if (top < 0) return;
    for (int i = 0; i < m->max; i++) {
        int index = m->pos + i;
        char item[VT_MARK_TEXT];
        char line[VT_MARK_TEXT];
        size_t n = 0;
        list_part(m, index, item, sizeof(item));
        buf_add(line, &n, sizeof(line), index == m->value ? "> " : "  ");
        buf_add(line, &n, sizeof(line), item);
        // Las filas insertadas son VT real: si el panel no está activo se
        // reservan en blanco, sin filtrar texto de otro panel.
        if (!group_visible(vt, m)) line[0] = '\0';
        write_text_row(vt, top + 1 + i, line,
                       !group_visible(vt, m)
                           ? (VT_ATTR_DEF_FG | VT_ATTR_DEF_BG)
                           : (index == m->value
                               ? (VT_ATTR_REVERSE | VT_ATTR_BOLD)
                               : (VT_ATTR_DEF_FG | VT_ATTR_DEF_BG)));
        mark_dirty(vt, top + 1 + i);
    }
    vt->dirty = true;
}

void list_select(Vt* vt, VtMark* m, int index) {
    if (m == NULL || m->kind != EL_LIST) return;
    int count = list_item_count(m);
    if (count <= 0) return;
    if (index < 0) index = 0;
    if (index >= count) index = count - 1;
    m->value = index;
    if (m->max > 0) {
        if (index < m->pos) m->pos = index;
        if (index >= m->pos + m->max) m->pos = index - m->max + 1;
        list_paint(vt, m);
    }
    mark_dirty_for_line(vt, m->line_id);
    vt->dirty = true;
}

void list_scroll(Vt* vt, VtMark* m, int delta) {
    if (m == NULL || m->kind != EL_LIST) return;
    int maxpos = list_item_count(m) - m->max;
    if (maxpos < 0) maxpos = 0;
    m->pos += delta;
    if (m->pos < 0) m->pos = 0;
    if (m->pos > maxpos) m->pos = maxpos;
    list_paint(vt, m);
}

// ---------------------------------------------------------------------------
// Tablas: compactas en una línea o multilínea (filas separadas por `~`,
// insertadas como texto VT bajo la cabecera). Selección y ordenamiento.
// ---------------------------------------------------------------------------
static const char* table_next_sep(const char* p) {
    const char* semi = strchr(p, ';');
    const char* tilde = strchr(p, '~');
    if (semi == NULL) return tilde;
    if (tilde == NULL) return semi;
    return semi < tilde ? semi : tilde;
}

int table_row_count(const VtMark* m) {
    if (m == NULL || m->body[0] == '\0') return 0;
    int count = 1;
    for (const char* p = m->body; *p != '\0'; p++)
        if (*p == ';' || *p == '~') count++;
    return count;
}

static void table_row_text(const VtMark* m, int index, char* out, size_t cap) {
    if (cap == 0) return;
    out[0] = '\0';
    if (m == NULL || index < 0) return;
    const char* part = m->body;
    for (int i = 0; part != NULL; i++) {
        const char* end = table_next_sep(part);
        size_t n = end != NULL ? (size_t)(end - part) : strlen(part);
        if (i == index) {
            if (n >= cap) n = cap - 1;
            memcpy(out, part, n);
            out[n] = '\0';
            return;
        }
        part = end != NULL ? end + 1 : NULL;
    }
}

static void table_paint(Vt* vt, VtMark* m) {
    if (m == NULL || m->kind != EL_TABLE || m->max <= 0) return;
    int top = element_top_row(vt, m);
    if (top < 0) return;
    for (int i = 0; i < m->max; i++) {
        int index = m->pos + i;
        char row[VT_MARK_TEXT];
        char line[VT_MARK_TEXT];
        size_t n = 0;
        table_row_text(m, index, row, sizeof(row));
        buf_add(line, &n, sizeof(line), index == m->value ? "> " : "  ");
        buf_add(line, &n, sizeof(line), row);
        if (!group_visible(vt, m)) line[0] = '\0';
        write_text_row(vt, top + 1 + i, line,
                       !group_visible(vt, m)
                           ? (VT_ATTR_DEF_FG | VT_ATTR_DEF_BG)
                           : (index == m->value
                               ? (VT_ATTR_REVERSE | VT_ATTR_BOLD)
                               : (VT_ATTR_DEF_FG | VT_ATTR_DEF_BG)));
        mark_dirty(vt, top + 1 + i);
    }
    vt->dirty = true;
}

static void repaint_group_rows(Vt* vt) {
    for (int i = 0; i < vt->marks_cap; i++) {
        VtMark* m = &vt->marks[i];
        if (!m->active || m->max <= 0) continue;
        if (m->kind == EL_LIST) list_paint(vt, m);
        else if (m->kind == EL_TABLE) table_paint(vt, m);
    }
}

void table_relayout(Vt* vt, VtMark* m) {
    if (m == NULL || m->kind != EL_TABLE) return;
    int top = element_top_row(vt, m);
    if (m->max > 0 && top >= 0) {
        delete_lines(vt, top, m->max);
        m->max = 0;
        top = element_top_row(vt, m);
    }
    if (top < 0) return;
    if (strchr(m->body, '~') == NULL) {
        mark_dirty_for_line(vt, m->line_id);
        vt->dirty = true;
        return;
    }
    int count = table_row_count(m);
    int room = vt->rows - 1 - top;
    if (count > room) count = room;
    if (count <= 0) return;
    int inserted = insert_blank_lines(vt, top, count);
    if (inserted <= 0) return;
    m->max = inserted;
    if (m->value < 0) m->value = 0;
    if (m->value >= table_row_count(m)) m->value = table_row_count(m) - 1;
    int maxpos = table_row_count(m) - inserted;
    if (maxpos < 0) maxpos = 0;
    if (m->pos > maxpos) m->pos = maxpos;
    table_paint(vt, m);
    if (vt->cy <= top + inserted) {
        vt->cy = top + inserted + 1;
        if (vt->cy >= vt->rows) vt->cy = vt->rows - 1;
    }
    mark_dirty_for_line(vt, m->line_id);
    vt->dirty = true;
}

static void table_field(const char* row, int column, char* out, size_t cap) {
    if (cap == 0) return;
    out[0] = '\0';
    const char* p = row;
    for (int c = 0; p != NULL; c++) {
        const char* end = strchr(p, '|');
        size_t n = end != NULL ? (size_t)(end - p) : strlen(p);
        if (c == column) {
            size_t start = 0;
            while (start < n && (p[start] == ' ' || p[start] == '\t')) start++;
            while (n > start && (p[n - 1] == ' ' || p[n - 1] == '\t')) n--;
            size_t len = n - start;
            if (len >= cap) len = cap - 1;
            memcpy(out, p + start, len);
            out[len] = '\0';
            return;
        }
        p = end != NULL ? end + 1 : NULL;
    }
}

static bool numeric_field(const char* text, long* out) {
    if (text[0] == '\0') return false;
    char* end = NULL;
    long v = strtol(text, &end, 10);
    if (end == NULL || *end != '\0') return false;
    *out = v;
    return true;
}

bool table_sort(Vt* vt, VtMark* m, int column) {
    if (m == NULL || m->kind != EL_TABLE || column < 0) return false;
    char copy[VT_MARK_TEXT];
    size_t blen = strlen(m->body);
    if (blen >= sizeof(copy)) blen = sizeof(copy) - 1;
    memcpy(copy, m->body, blen);
    copy[blen] = '\0';
    char* rows[128];
    int count = 0;
    char* p = copy;
    while (p != NULL && count < 128) {
        rows[count++] = p;
        char* end = (char*)table_next_sep(p);
        if (end != NULL) {
            *end = '\0';
            p = end + 1;
        } else {
            p = NULL;
        }
    }
    if (count < 2) return false;
    // Orden estable por inserción: numérico si ambos valores lo son.
    for (int i = 1; i < count; i++) {
        char* key = rows[i];
        int j = i - 1;
        char key_field[64];
        table_field(key, column, key_field, sizeof(key_field));
        long key_num = 0;
        bool key_is_num = numeric_field(key_field, &key_num);
        while (j >= 0) {
            char prev_field[64];
            table_field(rows[j], column, prev_field, sizeof(prev_field));
            long prev_num = 0;
            bool prev_is_num = numeric_field(prev_field, &prev_num);
            int cmp;
            if (key_is_num && prev_is_num) cmp = prev_num > key_num ? 1 : -1;
            else cmp = strcmp(prev_field, key_field);
            if (cmp <= 0) break;
            rows[j + 1] = rows[j];
            j--;
        }
        rows[j + 1] = key;
    }
    bool multi = strchr(m->body, '~') != NULL;
    char joined[VT_MARK_TEXT];
    size_t used = 0;
    joined[0] = '\0';
    for (int i = 0; i < count; i++) {
        const char* sep = i + 1 < count ? (multi ? "~" : ";") : "";
        size_t rl = strlen(rows[i]);
        size_t sl = strlen(sep);
        if (used + rl + sl + 1 >= sizeof(joined)) break;
        memcpy(joined + used, rows[i], rl);
        used += rl;
        memcpy(joined + used, sep, sl);
        used += sl;
        joined[used] = '\0';
    }
    memcpy(m->body, joined, used + 1);
    if (m->value >= count) m->value = count - 1;
    if (m->value < 0) m->value = 0;
    if (multi) table_relayout(vt, m);
    else {
        mark_dirty_for_line(vt, m->line_id);
        vt->dirty = true;
    }
    return true;
}

bool list_update(Vt* vt, VtMark* m, const char* items, int index, int height) {
    if (m == NULL || m->kind != EL_LIST) return false;
    size_t len = strlen(items);
    if (len >= sizeof(m->body)) len = sizeof(m->body) - 1;
    memcpy(m->body, items, len);
    m->body[len] = '\0';

    int count = list_item_count(m);
    int top = element_top_row(vt, m);
    if (m->max > 0 && top >= 0) {
        delete_lines(vt, top, m->max);
        m->max = 0;
        top = element_top_row(vt, m);
    }
    if (top < 0) return true;

    m->value = index;
    if (m->value < 0) m->value = 0;
    if (count > 0 && m->value >= count) m->value = count - 1;

    int visible = height;
    if (visible <= 0) visible = count < 5 ? count : 5;
    if (visible > count) visible = count;
    if (visible > VT_LIST_MAX_ROWS) visible = VT_LIST_MAX_ROWS;
    int room = vt->rows - 1 - top;
    if (visible > room) visible = room;
    if (visible <= 0) {
        m->pos = 0;
        mark_dirty_for_line(vt, m->line_id);
        vt->dirty = true;
        return true;
    }

    int inserted = insert_blank_lines(vt, top, visible);
    if (inserted <= 0) return false;
    m->max = inserted;
    m->pos = m->value - inserted + 1;
    if (m->pos < 0) m->pos = 0;
    int maxpos = count - inserted;
    if (maxpos < 0) maxpos = 0;
    if (m->pos > maxpos) m->pos = maxpos;
    list_paint(vt, m);
    // El cursor queda debajo del bloque: lo que el hijo imprima despues no
    // pisa la ultima fila de la lista.
    if (vt->cy <= top + inserted) {
        vt->cy = top + inserted + 1;
        if (vt->cy >= vt->rows) vt->cy = vt->rows - 1;
    }
    mark_dirty_for_line(vt, m->line_id);
    vt->dirty = true;
    return true;
}

/* Única fuente de verdad para la geometría de un elemento. Calcula la caja
 * reservada (filas/columnas de rejilla), la parte realmente visible tras
 * recortar por arriba/abajo/izquierda/derecha y, para imágenes, el rectángulo
 * fuente en píxeles mediante una regla proporcional que no presupone una
 * relación fija píxel/celda. */
VtGeom vt_element_geometry(Vt* vt, const VtMark* m) {
    VtGeom g;
    memset(&g, 0, sizeof(g));
    if (m == NULL || !m->active) {
        g.anchor = INT_MIN;
        g.top = g.left = -1;
        return g;
    }
    g.anchor = mark_visible_top(vt, m);
    if (g.anchor == INT_MIN) {
        g.top = g.left = -1;
        return g;
    }
    if (m->kind == EL_IMAGE) {
        g.full_cols = vt_image_cells_x(m);
        g.full_rows = vt_image_cells_y(m);
    } else if (m->kind == EL_HR) {
        g.full_cols = vt->cols;
        g.full_rows = 1;
    } else if (m->kind == EL_LIST || m->kind == EL_DETAILS ||
               m->kind == EL_TABLE) {
        g.full_cols = element_visual_width(vt, m);
        g.full_rows = 1 + (m->max > 0 ? m->max : 0);
    } else {
        g.full_cols = element_visual_width(vt, m);
        g.full_rows = 1;
    }
    if (g.full_cols < 1) g.full_cols = 1;
    if (g.full_rows < 1) g.full_rows = 1;

    int hidden_top = g.anchor < 0 ? -g.anchor : 0;
    int vis_top = g.anchor < 0 ? 0 : g.anchor;
    int hidden_left = m->x < 0 ? -m->x : 0;
    int vis_left = m->x < 0 ? 0 : m->x;

    g.clipped_top = hidden_top > 0;
    g.clipped_left = hidden_left > 0;
    g.clipped_bottom = g.anchor + g.full_rows > vt->rows;
    g.clipped_right = m->x + g.full_cols > vt->cols;

    g.rows = g.full_rows - hidden_top;
    if (vis_top >= vt->rows) g.rows = 0;
    if (vis_top + g.rows > vt->rows) g.rows = vt->rows - vis_top;
    g.cols = g.full_cols - hidden_left;
    if (vis_left >= vt->cols) g.cols = 0;
    if (vis_left + g.cols > vt->cols) g.cols = vt->cols - vis_left;

    g.top = vis_top;
    g.left = vis_left;
    if (g.rows <= 0 || g.cols <= 0 ||
        g.top < 0 || g.top >= vt->rows ||
        g.left < 0 || g.left >= vt->cols) {
        g.rows = g.cols = 0;
        g.visible = false;
        return g;
    }
    g.visible = true;

    bool clipped = g.clipped_top || g.clipped_bottom ||
                   g.clipped_left || g.clipped_right;
    if (m->kind == EL_IMAGE && m->image_pixels != NULL &&
        m->image_w > 0 && m->image_h > 0 && clipped) {
        /* Mapeo proporcional borde de celda -> píxel. Funciona igual con
         * medios bloques (1 columna por píxel) o vídeo (píxeles duplicados),
         * y también si la imagen no es múltiplo exacto de la rejilla. */
        int x0 = hidden_left * m->image_w / g.full_cols;
        int x1 = (hidden_left + g.cols) * m->image_w / g.full_cols;
        int y0 = hidden_top * m->image_h / g.full_rows;
        int y1 = (hidden_top + g.rows) * m->image_h / g.full_rows;
        if (x0 < 0) x0 = 0;
        if (x1 > m->image_w) x1 = m->image_w;
        if (y0 < 0) y0 = 0;
        if (y1 > m->image_h) y1 = m->image_h;
        if (x1 > x0 && y1 > y0) {
            g.src_x = x0;
            g.src_y = y0;
            g.src_w = x1 - x0;
            g.src_h = y1 - y0;
        }
    }
    return g;
}

static void image_dirty_rows(Vt* vt, const VtMark* m) {
    if (m->image_pixels == NULL || m->image_h <= 0) return;
    VtGeom g = vt_element_geometry(vt, m);
    if (!g.visible) return;
    for (int r = g.top; r < g.top + g.rows; r++) mark_dirty(vt, r);
}

void image_release(VtMark* m) {
    free(m->image_pixels);
    m->image_pixels = NULL;
    m->image_w = 0;
    m->image_h = 0;
    m->image_cols = 0;
    m->image_rows = 0;
}

void image_release_dirty(Vt* vt, VtMark* m) {
    image_dirty_rows(vt, m);
    image_release(m);
}

static bool ppm_token(FILE* f, char* out, size_t cap) {
    int ch = EOF;
    for (;;) {
        ch = fgetc(f);
        if (ch == EOF) return false;
        if (isspace(ch)) continue;
        if (ch == '#') {
            while ((ch = fgetc(f)) != EOF && ch != '\n') {}
            continue;
        }
        break;
    }
    size_t n = 0;
    while (ch != EOF && !isspace(ch)) {
        if (n + 1 < cap) out[n++] = (char)ch;
        ch = fgetc(f);
    }
    if (ch != EOF) ungetc(ch, f);
    out[n] = '\0';
    return n > 0;
}

static bool ppm_int(FILE* f, int* out) {
    char token[32];
    if (!ppm_token(f, token, sizeof(token))) return false;
    char* end = NULL;
    long value = strtol(token, &end, 10);
    if (end == token || *end != '\0' || value < 0 || value > INT_MAX) return false;
    *out = (int)value;
    return true;
}

static bool load_ppm(const char* path, uint8_t** pixels, int* width, int* height) {
    FILE* f = fopen(path, "rb");
    if (f == NULL) return false;
    char magic[8];
    bool ok = ppm_token(f, magic, sizeof(magic)) && strcmp(magic, "P6") == 0 &&
              ppm_int(f, width) && ppm_int(f, height);
    int maxval = 0;
    ok = ok && ppm_int(f, &maxval) && maxval == 255;
    if (!ok || *width <= 0 || *height <= 0 ||
        *width > VT_MAX_COLS || *height > VT_MAX_ROWS * 2) {
        fclose(f);
        return false;
    }
    size_t size = (size_t)*width * (size_t)*height * 3;
    if (size > VT_IMAGE_MAX_BYTES) { fclose(f); return false; }

    // El raster empieza tras un único separador. Conservar un \n extra de
    // CRLF sin comerse un byte de píxel que casualmente sea espacio.
    int sep = fgetc(f);
    if (sep == '\r') {
        int next = fgetc(f);
        if (next != '\n' && next != EOF) ungetc(next, f);
    } else if (sep == EOF || !isspace(sep)) {
        fclose(f);
        return false;
    }

    uint8_t* data = malloc(size);
    if (data == NULL) { fclose(f); return false; }
    if (fread(data, 1, size, f) != size) {
        free(data);
        fclose(f);
        return false;
    }
    fclose(f);
    *pixels = data;
    return true;
}

bool image_load(Vt* vt, VtMark* m, const char* path) {
    uint8_t* pixels = NULL;
    int width = 0, height = 0;
    if (!load_ppm(path, &pixels, &width, &height)) return false;
    image_release_dirty(vt, m);
    m->image_pixels = pixels;
    m->image_w = width;
    m->image_h = height;
    // Una imagen/carga normal mapea una columna por píxel y dos filas por
    // celda; solo VideoView separa píxeles de celdas.
    m->image_cols = 0;
    m->image_rows = 0;
    m->image_serial++;
    image_dirty_rows(vt, m);
    return true;
}

bool vt_has_active_marks(const Vt* vt) {
    for (int i = 0; i < vt->marks_cap; i++) {
        if (vt->marks[i].active) return true;
    }
    return false;
}

/* Solo despertamos el reloj si hay algo animado y visible: un panel oculto o
 * la pantalla alternativa con elementos en segundo plano no gastan CPU. */
bool vt_needs_tick(const Vt* vt) {
    if (vt->video_count > 0 && !vt->video_paused &&
        vt->video_index >= 0 && vt->video_index < vt->video_count) {
        const VtVideo* clip = &vt->videos[vt->video_index];
        if (clip->fps > 0 && !clip->failed && clip->decoder > 0) return true;
    }
    if (vt->toast_id > 0) {
        for (int i = 0; i < vt->marks_cap; i++) {
            if (vt->marks[i].active && vt->marks[i].kind == EL_TOAST &&
                vt->marks[i].id == vt->toast_id)
                return true;
        }
    }
    if (vt->in_alt) return false;
    for (int i = 0; i < vt->marks_cap; i++) {
        const VtMark* m = &vt->marks[i];
        if (!m->active || !group_visible(vt, m)) continue;
        if (m->kind == EL_SPINNER) return true;
        if (m->kind == EL_MARK) {
            int top = mark_visible_top((Vt*)vt, m);
            if (top != INT_MIN && top >= 0 && top < vt->rows) return true;
        }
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

static void copy_to_clipboard(Vt* vt, const char* text) {
    size_t n = strlen(text);
    if (n >= sizeof(vt->clipboard)) n = sizeof(vt->clipboard) - 1;
    memcpy(vt->clipboard, text, n);
    vt->clipboard[n] = '\0';
    (void)snprintf(vt->clipboard_sel, sizeof(vt->clipboard_sel), "c");
    vt->clipboard_dirty = true;
}

// Lee una serie "12,18,30" y conserva las últimas VT_SPARK_MAX muestras.
// Devuelve cuántas quedaron en out; los valores se recortan a [0, 1000000].
int sparkline_read(const char* text, int* out, int cap) {
    if (text == NULL || out == NULL || cap <= 0) return 0;
    int count = 0;
    const char* p = text;
    while (*p != '\0') {
        while (*p == ',' || isspace((unsigned char)*p)) p++;
        if (*p == '\0') break;
        char* end = NULL;
        long value = strtol(p, &end, 10);
        if (end == p) break;
        if (value < 0) value = 0;
        if (value > 1000000L) value = 1000000L;
        int sample = (int)value;
        if (count < cap) out[count++] = sample;
        else {
            memmove(out, out + 1, (size_t)(cap - 1) * sizeof(out[0]));
            out[cap - 1] = sample;
        }
        p = end;
        while (isspace((unsigned char)*p)) p++;
        if (*p == ',') p++;
        else if (*p != '\0') break;
    }
    return count;
}

int sparkline_level(int value, int max) {
    if (max <= 0) max = 100;
    if (value < 0) value = 0;
    if (value > max) value = max;
    int level = (value * 7 + max / 2) / max;
    if (level < 0) level = 0;
    if (level > 7) level = 7;
    return level;
}

static void sparkline_store(VtMark* m, const int* values, int count, int max) {
    if (max < 1) max = 100;
    size_t used = 0;
    int stored = 0;
    m->body[0] = '\0';
    for (int i = 0; i < count; i++) {
        int value = values[i];
        if (value < 0) value = 0;
        if (value > max) value = max;
        char digital[24];
        int n = snprintf(digital, sizeof(digital), "%d", value);
        if (n <= 0) continue;
        size_t extra = (stored > 0 ? 1u : 0u) + (size_t)n;
        if (used + extra >= sizeof(m->body)) break;
        if (stored > 0) m->body[used++] = ',';
        memcpy(m->body + used, digital, (size_t)n);
        used += (size_t)n;
        stored++;
    }
    m->body[used] = '\0';
    m->max = max;
    m->value = stored > 0 ? values[stored - 1] : 0;
    if (m->value < 0) m->value = 0;
    if (m->value > max) m->value = max;
}

void sparkline_set(VtMark* m, const char* values, int max) {
    int parsed[VT_SPARK_MAX];
    int count = sparkline_read(values, parsed, VT_SPARK_MAX);
    sparkline_store(m, parsed, count, max);
}

bool sparkline_push(VtMark* m, int value) {
    int values[VT_SPARK_MAX];
    int count = sparkline_read(m->body, values, VT_SPARK_MAX);
    int max = m->max > 0 ? m->max : 100;
    if (count >= VT_SPARK_MAX) {
        memmove(values, values + 1, (size_t)(VT_SPARK_MAX - 1) * sizeof(values[0]));
        count = VT_SPARK_MAX - 1;
    }
    values[count++] = value;
    sparkline_store(m, values, count, max);
    return true;
}

void sparkline_suffix(const VtMark* m, char* out, size_t cap) {
    if (out == NULL || cap == 0) return;
    if (m->unit[0] != '\0')
        snprintf(out, cap, "%d%s", m->value, m->unit);
    else
        snprintf(out, cap, "%d%%", pct_of(m->value, m->max));
}

// El <spinner> es una celda animada más una etiqueta opcional: no lanza
// ningún proceso, vt_tick avanza el frame dentro del propio elemento.
static const char* const spinner_braille[10] = {
    "\xe2\xa0\x8b", "\xe2\xa0\x99", "\xe2\xa0\xb9", "\xe2\xa0\xb8",
    "\xe2\xa0\xbc", "\xe2\xa0\xb4", "\xe2\xa0\xa6", "\xe2\xa0\xa7",
    "\xe2\xa0\x87", "\xe2\xa0\x8f",
};
static const char* const spinner_line[4] = { "|", "/", "-", "\\" };
static const char* const spinner_blocks[4] = {
    "\xe2\x96\x96", "\xe2\x96\x98", "\xe2\x96\x9d", "\xe2\x96\x97",
};
static const char* const spinner_pulse[4] = {
    "\xe2\x97\x90", "\xe2\x97\x93", "\xe2\x97\x91", "\xe2\x97\x92",
};

int spinner_style(const char* name) {
    if (name == NULL || name[0] == '\0') return VT_SPINNER_BRAILLE;
    if (strcmp(name, "line") == 0 || strcmp(name, "ascii") == 0)
        return VT_SPINNER_LINE;
    if (strcmp(name, "blocks") == 0) return VT_SPINNER_BLOCKS;
    if (strcmp(name, "pulse") == 0) return VT_SPINNER_PULSE;
    return VT_SPINNER_BRAILLE;
}

int spinner_frame_count(int style) {
    switch (style) {
        case VT_SPINNER_LINE:
        case VT_SPINNER_BLOCKS:
        case VT_SPINNER_PULSE:
            return 4;
        default:
            return 10;
    }
}

const char* spinner_frame(int style, int pos) {
    const char* const* frames = spinner_braille;
    switch (style) {
        case VT_SPINNER_LINE: frames = spinner_line; break;
        case VT_SPINNER_BLOCKS: frames = spinner_blocks; break;
        case VT_SPINNER_PULSE: frames = spinner_pulse; break;
        default: break;
    }
    int count = spinner_frame_count(style);
    pos %= count;
    if (pos < 0) pos += count;
    return frames[pos];
}

void show_event(Vt* vt, int line_id, const char* text, int start_col) {
    show_event_ex(vt, line_id, text, start_col, false);
}

void show_event_ex(Vt* vt, int line_id, const char* text,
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

void announce_link(Vt* vt, const char* url, const char* label) {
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

VtMark* place_inline_element(Vt* vt, int kind, int id) {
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
        for (int i = 0; i < vt->marks_cap; i++) {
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

static void badge_upsert(Vt* vt, int id, const char* text, const char* action) {
    VtMark* m = find_element(vt, id);
    if (m == NULL || m->kind != EL_BADGE) {
        /* create as inline element on its own line, stable */
                VtMark* mm = free_mark_slot(vt);
        if (mm != NULL) {
            image_release(mm);
            memset(mm, 0, sizeof(*mm));
            mm->row = vt->cy;
            mm->line_id = vt->line_ids[vt->cy];
            mm->x = vt->reg_x;
            mm->kind = EL_BADGE;
            mm->id = id;
            mm->group = vt->reg_group;
            inherit_style(mm, &vt->reg_style);
            mm->value = 1;
            mm->active = true;
            m = mm;
        }
        if (m == NULL) return;
    }
    set_element_text(m, text ? text : "");
    if (action != NULL) {
        size_t len = strlen(action);
        if (len >= sizeof(m->body)) len = sizeof(m->body) - 1;
        memcpy(m->body, action, len);
        m->body[len] = '\0';
    }
    mark_dirty_for_line(vt, m->line_id);
    vt->dirty = true;
}

// ---------------------------------------------------------------------------
// VideoView real: un clip es un archivo de vídeo (mp4, mkv, webm...). El motor
// arranca ffmpeg como decodificador, lee frames RGB24 de su tubería al ritmo
// del clip y los publica en el <image> del stage. El script que registra el
// clip termina: no queda ningún proceso escuchando ni hay que pulsar Ctrl-C.
// ---------------------------------------------------------------------------

static void video_set_text(Vt* vt, int id, const char* text) {
    if (id == 0) return;
    VtMark* m = find_element(vt, id);
    if (m == NULL || m->kind != EL_TEXT) return;
    set_element_text(m, text);
    mark_dirty_for_line(vt, m->line_id);
    vt->dirty = true;
}

static void video_time(char* out, size_t cap, int pos, int fps) {
    int tenths = fps > 0 ? pos * 10 / fps : 0;
    (void)snprintf(out, cap, "%02d:%02d.%01d", tenths / 600,
                   (tenths / 10) % 60, tenths % 10);
}

static void video_name(const char* path, char* out, size_t cap) {
    const char* base = path;
    for (const char* p = path; *p != '\0'; p++)
        if (*p == '/' || *p == '\\') base = p + 1;
    size_t n = 0;
    while (base[n] != '\0' && base[n] != '.' && n + 1 < cap) {
        out[n] = (char)toupper((unsigned char)base[n]);
        n++;
    }
    out[n] = '\0';
}

// Duración real del archivo -> total de frames del clip. Usa ffprobe (viene
// con ffmpeg); si no está, frames queda en 0 y la barra se muestra vacía.
static int video_probe_frames(const char* path, int fps) {
    int fds[2];
    if (pipe(fds) != 0) return 0;
    pid_t pid = fork();
    if (pid == 0) {
        int null_in = open("/dev/null", O_RDONLY);
        int null_err = open("/dev/null", O_WRONLY);
        if (null_in >= 0) { dup2(null_in, STDIN_FILENO); close(null_in); }
        if (null_err >= 0) { dup2(null_err, STDERR_FILENO); close(null_err); }
        dup2(fds[1], STDOUT_FILENO);
        close(fds[0]);
        close(fds[1]);
        execlp("ffprobe", "ffprobe", "-v", "error", "-show_entries",
               "format=duration", "-of", "default=nw=1:nk=1", path,
               (char*)NULL);
        _exit(127);
    }
    close(fds[1]);
    if (pid < 0) { close(fds[0]); return 0; }
    char buf[64];
    size_t n = 0;
    for (;;) {
        ssize_t got = read(fds[0], buf + n, sizeof(buf) - 1 - n);
        if (got > 0) {
            n += (size_t)got;
            if (n >= sizeof(buf) - 1) break;
            continue;
        }
        if (got < 0 && errno == EINTR) continue;
        break;
    }
    buf[n] = '\0';
    close(fds[0]);
    int status = 0;
    (void)waitpid(pid, &status, 0);
    if (n == 0) return 0;
    double seconds = strtod(buf, NULL);
    if (seconds <= 0.0) return 0;
    long frames = (long)(seconds * fps + 0.5);
    if (frames < 1) frames = 1;
    if (frames > 1000000L) frames = 1000000L;
    return (int)frames;
}

static void video_stop_decoder(VtVideo* clip) {
    if (clip == NULL) return;
    if (clip->fd >= 0) { close(clip->fd); clip->fd = -1; }
    if (clip->decoder > 0) {
        kill((pid_t)clip->decoder, SIGKILL);
        int status = 0;
        (void)waitpid((pid_t)clip->decoder, &status, 0);
        clip->decoder = 0;
    }
    clip->buf_len = 0;
}

static bool video_spawn_decoder(VtVideo* clip, int start_frame) {
    video_stop_decoder(clip);
    if (clip->width <= 0 || clip->height <= 0 || clip->fps <= 0 ||
        clip->path[0] == '\0' || clip->frame_buf == NULL)
        return false;

    int fds[2];
    if (pipe(fds) != 0) return false;
    pid_t pid = fork();
    if (pid == 0) {
        dup2(fds[1], STDOUT_FILENO);
        close(fds[0]);
        close(fds[1]);
        int null_in = open("/dev/null", O_RDONLY);
        int null_err = open("/dev/null", O_WRONLY);
        if (null_in >= 0) { dup2(null_in, STDIN_FILENO); close(null_in); }
        if (null_err >= 0) { dup2(null_err, STDERR_FILENO); close(null_err); }

        char fps[16];
        char scale[192];
        char seek[32];
        (void)snprintf(fps, sizeof(fps), "%d", clip->fps);
        (void)snprintf(scale, sizeof(scale),
                       "scale=%d:%d:force_original_aspect_ratio=decrease,"
                       "pad=%d:%d:(ow-iw)/2:(oh-ih)/2:color=black",
                       clip->width, clip->height, clip->width, clip->height);

        char* argv[24];
        int a = 0;
        argv[a++] = "ffmpeg";
        argv[a++] = "-loglevel"; argv[a++] = "error";
        argv[a++] = "-nostdin";
        if (start_frame > 0) {
            (void)snprintf(seek, sizeof(seek), "%.3f",
                           (double)start_frame / (double)clip->fps);
            argv[a++] = "-ss"; argv[a++] = seek;
        }
        argv[a++] = "-i"; argv[a++] = clip->path;
        argv[a++] = "-an";
        argv[a++] = "-vf"; argv[a++] = scale;
        argv[a++] = "-r"; argv[a++] = fps;
        argv[a++] = "-f"; argv[a++] = "rawvideo";
        argv[a++] = "-pix_fmt"; argv[a++] = "rgb24";
        argv[a++] = "pipe:1";
        argv[a] = NULL;
        execvp("ffmpeg", argv);
        _exit(127);
    }
    close(fds[1]);
    if (pid < 0) { close(fds[0]); return false; }
    int flags = fcntl(fds[0], F_GETFL, 0);
    if (flags >= 0) (void)fcntl(fds[0], F_SETFL, flags | O_NONBLOCK);
    clip->decoder = (int)pid;
    clip->fd = fds[0];
    clip->buf_len = 0;
    clip->failed = false;
    return true;
}

static VtMark* video_stage_element(Vt* vt) {
    if (vt->video_stage == 0) return NULL;
    VtMark* m = find_element(vt, vt->video_stage);
    if (m == NULL || m->kind != EL_IMAGE) return NULL;
    return m;
}

// Crea (o redimensiona) el <image> que muestra los frames del clip activo.
static VtMark* video_ensure_stage(Vt* vt) {
    if (vt->video_stage == 0) return NULL;
    if (vt->video_index < 0 || vt->video_index >= vt->video_count) return NULL;
    VtVideo* clip = &vt->videos[vt->video_index];
    if (clip->width <= 0 || clip->height <= 0) return NULL;

    VtMark* m = find_element(vt, vt->video_stage);
    if (m != NULL && m->kind != EL_IMAGE) {
        mark_dirty_for_line(vt, m->line_id);
        m->active = false;
        m = NULL;
    }
    if (m == NULL) {
        m = alloc_element(vt, EL_IMAGE, vt->video_stage);
        if (m == NULL) return NULL;
        set_element_text(m, "VideoView");
    }
    if (m->image_pixels == NULL || m->image_w != clip->width ||
        m->image_h != clip->height || m->image_cols != clip->cols ||
        m->image_rows != clip->rows) {
        uint8_t* pixels = calloc((size_t)clip->width * (size_t)clip->height * 3, 1);
        if (pixels == NULL) return NULL;
        image_release_dirty(vt, m);
        m->image_pixels = pixels;
        m->image_w = clip->width;
        m->image_h = clip->height;
        m->image_cols = clip->cols;
        m->image_rows = clip->rows;
        m->image_serial++;
        mark_dirty_for_line(vt, m->line_id);
        vt->dirty = true;
    }
    return m;
}

static void video_start(Vt* vt) {
    if (vt->video_count <= 0) return;
    if (vt->video_index < 0 || vt->video_index >= vt->video_count) return;
    VtVideo* clip = &vt->videos[vt->video_index];
    for (int i = 0; i < vt->video_count; i++) {
        if (i != vt->video_index) video_stop_decoder(&vt->videos[i]);
    }
    if (video_ensure_stage(vt) == NULL) return;
    if (clip->decoder > 0 || clip->fd >= 0) return;
    clip->failed = false;  // un start explícito reintenta tras un fallo
    if (!video_spawn_decoder(clip, clip->pos)) clip->failed = true;
}

void video_refresh(Vt* vt) {
    if (vt->video_count <= 0) return;
    if (vt->video_index < 0 || vt->video_index >= vt->video_count) return;
    VtVideo* clip = &vt->videos[vt->video_index];

    if (vt->video_bar != 0) {
        // La barra se mide en celdas, no en los píxeles del frame.
        int cells = clip->cols > 0 ? clip->cols : 24;
        if (cells > 96) cells = 96;
        int last = clip->frames > 1 ? clip->frames - 1 : 1;
        int filled = clip->frames > 0 ? clip->pos * cells / last : 0;
        if (filled < 0) filled = 0;
        if (filled > cells) filled = cells;
        char bar[96 * 3 + 1];
        size_t n = 0;
        for (int i = 0; i < cells; i++) {
            const char* glyph = i < filled ? "\xe2\x96\x88"   // █
                                           : "\xe2\x96\x91";  // ░
            memcpy(bar + n, glyph, 3);
            n += 3;
        }
        bar[n] = '\0';
        video_set_text(vt, vt->video_bar, bar);
    }

    if (vt->video_status != 0) {
        char now[24], total[24];
        video_time(now, sizeof(now), clip->pos, clip->fps);
        video_time(total, sizeof(total), clip->frames, clip->fps);
        char status[VT_MARK_TEXT];
        if (clip->failed) {
            (void)snprintf(status, sizeof(status),
                           "%s  ffmpeg no pudo abrir el vídeo", clip->name);
        } else {
            (void)snprintf(status, sizeof(status),
                           "%s  %s / %s  %d fps  %s%s", clip->name, now,
                           clip->frames > 0 ? total : "--:--.-", clip->fps,
                           vt->graphics_mode == VT_GRAPHICS_KITTY ? "kitty"
                                                                  : "unicode",
                           vt->video_paused ? "  PAUSA" : "");
        }
        video_set_text(vt, vt->video_status, status);
    }
}

// Lee de la tubería hasta completar un frame. Devuelve true cuando publicó uno.
static bool video_read_frame(Vt* vt) {
    VtVideo* clip = &vt->videos[vt->video_index];
    VtMark* stage = video_stage_element(vt);
    if (stage == NULL || stage->image_pixels == NULL || clip->fd < 0) return false;
    size_t need = (size_t)clip->width * (size_t)clip->height * 3;

    while (clip->buf_len < need) {
        ssize_t n = read(clip->fd, clip->frame_buf + clip->buf_len,
                         need - clip->buf_len);
        if (n > 0) {
            clip->buf_len += (size_t)n;
            continue;
        }
        if (n == 0) {
            video_stop_decoder(clip);
            if (!clip->decoded_any) {
                // ffmpeg terminó sin entregar ni un frame: archivo inválido o
                // decodificador ausente. No reintentar en cada tick.
                clip->failed = true;
                return false;
            }
            // Fin del archivo: repetir el clip desde el principio.
            clip->pos = 0;
            if (!video_spawn_decoder(clip, 0)) clip->failed = true;
            return false;
        }
        if (errno == EINTR) continue;
        if (errno == EAGAIN || errno == EWOULDBLOCK) return false;
        video_stop_decoder(clip);
        clip->failed = true;
        return false;
    }

    memcpy(stage->image_pixels, clip->frame_buf, need);
    stage->image_serial++;
    clip->decoded_any = true;
    image_dirty_rows(vt, stage);
    vt->dirty = true;
    clip->buf_len = 0;
    if (clip->frames > 0) clip->pos = (clip->pos + 1) % clip->frames;
    else clip->pos++;
    video_refresh(vt);
    return true;
}

void video_tick(Vt* vt) {
    if (vt->video_count <= 0 || vt->video_paused) return;
    if (vt->video_index < 0 || vt->video_index >= vt->video_count) return;
    VtVideo* clip = &vt->videos[vt->video_index];
    if (clip->fps <= 0 || clip->width <= 0 || clip->height <= 0) return;
    if (video_stage_element(vt) == NULL) {
        video_stop_decoder(clip);
        return;
    }
    if (clip->failed) return;
    if (clip->decoder <= 0 && clip->fd < 0) {
        if (!video_spawn_decoder(clip, clip->pos)) clip->failed = true;
    }
    // 40 ticks por segundo: acumular fps mantiene el ritmo real aunque el
    // render tarde. Si ffmpeg aún no entregó el frame, se reintenta al
    // siguiente tick sin perder la fase.
    vt->video_accum += clip->fps;
    // Hasta 4 frames por tick: a 40 Hz eso cubre clips de 60 fps y permite
    // ponerse al día tras un render lento sin reproducir a cámara lenta.
    for (int guard = 0; guard < 4 && vt->video_accum >= 40; guard++) {
        if (!video_read_frame(vt)) {
            if (vt->video_accum > 39 + clip->fps) vt->video_accum = 39;
            return;
        }
        vt->video_accum -= 40;
    }
    if (vt->video_accum < 0) vt->video_accum = 0;
}

void video_shutdown(Vt* vt) {
    for (int i = 0; i < VT_MAX_VIDEOS; i++) {
        video_stop_decoder(&vt->videos[i]);
        free(vt->videos[i].frame_buf);
        vt->videos[i].frame_buf = NULL;
    }
    vt->video_count = 0;
}

void run_single_action(Vt* vt, VtMark* action_mark, char* action) {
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

    char* f[7];
    int n = split_fields(action, '|', f, 7);
    if (strcmp(f[0], "theme") == 0 && n > 1) {
        int t = strcmp(f[1], "sel") == 0 ? vt->modal_sel : atoi(f[1]);
        if (t < 0) t = 0;
        if (t > 2) t = 2;
        if (vt->theme != t) {
            vt->theme = t;
            for (int r = 0; r < vt->rows; r++) mark_dirty(vt, r);
            vt->dirty = true;
        }
    } else if (strcmp(f[0], "style") == 0 && n > 4) {
        VtMark* m = find_element(vt, atoi(f[1]));
        VtStyle next;
        char* fields[3] = {f[2], f[3], f[4]};
        if (m != NULL && parse_style_fields(fields, &next)) {
            merge_style(&m->style, &next);
            mark_dirty_for_line(vt, m->line_id);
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
    } else if (strcmp(f[0], "sparkpush") == 0 && n > 2) {
        VtMark* m = find_element(vt, atoi(f[1]));
        if (m != NULL && m->kind == EL_SPARKLINE) {
            sparkline_push(m, atoi(f[2]));
            mark_dirty_for_line(vt, m->line_id);
            vt->dirty = true;
        }
    } else if (strcmp(f[0], "sparkset") == 0 && n > 2) {
        VtMark* m = find_element(vt, atoi(f[1]));
        if (m != NULL && m->kind == EL_SPARKLINE) {
            sparkline_set(m, f[2], m->max);
            mark_dirty_for_line(vt, m->line_id);
            vt->dirty = true;
        }
    } else if (strcmp(f[0], "imageload") == 0 && n > 2) {
        // Recarga una imagen ya visible; permite selectores y VideoView sin
        // crear elementos nuevos ni mover el cursor.
        VtMark* m = find_element(vt, atoi(f[1]));
        if (m != NULL && m->kind == EL_IMAGE && image_load(vt, m, f[2])) {
            mark_dirty_for_line(vt, m->line_id);
            vt->dirty = true;
        }
    } else if (strcmp(f[0], "badge") == 0 && n > 2) {
        badge_upsert(vt, n > 1 ? atoi(f[1]) : 0, f[2], n > 3 ? f[3] : NULL);
    } else if (strcmp(f[0], "group") == 0 && n > 1) {
        int g = atoi(f[1]);
        if (g < 0) g = 0;
        if (g > 100) g = 100;
        vt->active_group = g;
        repaint_group_rows(vt);
        for (int r = 0; r < vt->rows; r++) mark_dirty(vt, r);
        vt->dirty = true;
    } else if (strcmp(f[0], "progress") == 0 && n > 2) {
        // id 0 = la barra más cercana encima del botón que ejecuta la acción.
        // Así cada toolbar mueve su propia barra sin conocer el id asignado.
        int id = atoi(f[1]);
        VtMark* bar = NULL;
        if (id == 0) {
            int best = INT_MIN;
            for (int i = 0; i < vt->marks_cap; i++) {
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
        place_inline_element(vt, EL_HR, n > 1 ? atoi(f[1]) : 0);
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
            if (m->value < 0) m->value = 0;
            vt->active_group = m->group_base > 0 ? m->group_base + m->value : m->value + 1;
            repaint_group_rows(vt);
            for (int r = 0; r < vt->rows; r++) mark_dirty(vt, r);
            mark_dirty_for_line(vt, m->line_id);
            vt->dirty = true;
        }
    } else if (strcmp(f[0], "menu") == 0 && n > 2) {
        VtMark* m = find_element(vt, atoi(f[1]));
        if (m != NULL && m->kind == EL_MENU) {
            int idx = atoi(f[2]);
            if (idx < 0) idx = 0;
            if (menu_count(m) > 0 && idx >= menu_count(m)) idx = menu_count(m) - 1;
            m->value = idx;
            mark_dirty_for_line(vt, m->line_id);
            vt->dirty = true;
        }
    } else if (strcmp(f[0], "list") == 0 && n > 2) {
        VtMark* m = find_element(vt, atoi(f[1]));
        if (m != NULL && m->kind == EL_LIST) list_select(vt, m, atoi(f[2]));
    } else if (strcmp(f[0], "listscroll") == 0 && n > 2) {
        VtMark* m = find_element(vt, atoi(f[1]));
        if (m != NULL && m->kind == EL_LIST) list_scroll(vt, m, atoi(f[2]));
    } else if (strcmp(f[0], "row") == 0 && n > 2) {
        VtMark* m = find_element(vt, atoi(f[1]));
        if (m != NULL && m->kind == EL_TABLE) {
            m->value = atoi(f[2]);
            if (m->value < 0) m->value = 0;
            if (m->value >= table_row_count(m)) m->value = table_row_count(m) - 1;
            if (m->max > 0) table_paint(vt, m);
            else mark_dirty_for_line(vt, m->line_id);
            vt->dirty = true;
        }
    } else if (strcmp(f[0], "tablesort") == 0 && n > 2) {
        VtMark* m = find_element(vt, atoi(f[1]));
        if (m != NULL && m->kind == EL_TABLE) table_sort(vt, m, atoi(f[2]));
    } else if (strcmp(f[0], "tablerow") == 0 && n > 2) {
        VtMark* m = find_element(vt, atoi(f[1]));
        if (m != NULL && m->kind == EL_TABLE) {
            m->value = atoi(f[2]);
            if (m->value < 0) m->value = 0;
            if (m->value >= table_row_count(m)) m->value = table_row_count(m) - 1;
            if (m->max > 0) table_paint(vt, m);
            else mark_dirty_for_line(vt, m->line_id);
            vt->dirty = true;
        }
    } else if (strcmp(f[0], "body") == 0 && n > 2) {
        VtMark* m = find_element(vt, atoi(f[1]));
        if (m != NULL) {
            size_t len = strlen(f[2]);
            if (len >= sizeof(m->body)) len = sizeof(m->body) - 1;
            memcpy(m->body, f[2], len);
            m->body[len] = '\0';
            if (m->kind == EL_DETAILS) details_refresh(vt, m);
            else { mark_dirty_for_line(vt, m->line_id); vt->dirty = true; }
        }
    } else if (strcmp(f[0], "details") == 0 && n > 2) {
        VtMark* m = find_element(vt, atoi(f[1]));
        if (m != NULL && m->kind == EL_DETAILS) {
            int want = atoi(f[2]) ? 1 : 0;
            if (want && !m->value) details_expand(vt, m);
            else if (!want && m->value) details_collapse(vt, m);
        }
    } else if (strcmp(f[0], "append") == 0 && n > 2) {
        VtMark* m = find_element(vt, atoi(f[1]));
        if (m != NULL && (m->kind == EL_DETAILS || m->kind == EL_MARK || m->kind == EL_EDIT || m->kind == EL_TABLE)) {
            size_t cur = strlen(m->body);
            size_t add = strlen(f[2]);
            if (cur + add + 2 < sizeof(m->body)) {
                if (cur > 0) { m->body[cur++] = '~'; }
                memcpy(m->body + cur, f[2], add);
                m->body[cur + add] = '\0';
                if (m->kind == EL_DETAILS) m->max++;
                mark_dirty_for_line(vt, m->line_id);
                vt->dirty = true;
            }
        }
    } else if (strcmp(f[0], "text") == 0 && n > 2) {
        VtMark* m = find_element(vt, atoi(f[1]));
        if (m != NULL && (m->kind == EL_EDIT || m->kind == EL_BADGE || m->kind == EL_MARK)) {
            set_element_text(m, f[2]);
            mark_dirty_for_line(vt, m->line_id);
            vt->dirty = true;
        }
    } else if (strcmp(f[0], "spawn") == 0 && n > 1) {
        /* spawn|<shell command> - runs detached. %v = element text, %i = element id */
        char cmd[512];
        const char* src = f[1];
        size_t j = 0;
        for (size_t i = 0; src[i] && j + 1 < sizeof(cmd); i++) {
        if (src[i] == '%' && src[i+1] == 'v') {
            if (src[i+2] >= '0' && src[i+2] <= '9') {
                int eid = 0; size_t k = i+2;
                while (src[k] >= '0' && src[k] <= '9') { eid = eid*10 + (src[k]-'0'); k++; }
                VtMark* em = find_element(vt, eid);
                const char* val = "";
                if (em) {
                    if (em->kind == EL_EDIT) val = em->body;
                    else if (em->text[0]) val = em->text;
                    else val = em->body;
                }
                size_t vl = strlen(val);
                if (j + vl < sizeof(cmd)) { memcpy(cmd+j, val, vl); j += vl; }
                i = k - 1;
            } else {
                const char* val = (action_mark && action_mark->text[0]) ? action_mark->text : "";
                size_t vl = strlen(val);
                if (j + vl < sizeof(cmd)) { memcpy(cmd+j, val, vl); j += vl; }
                i++;
            }
            } else if (src[i] == '%' && src[i+1] == 'i') {
                char ibuf[16]; int il = snprintf(ibuf, sizeof(ibuf), "%d", action_mark ? action_mark->id : 0);
                if (il > 0 && j + (size_t)il < sizeof(cmd)) { memcpy(cmd+j, ibuf, (size_t)il); j += (size_t)il; }
                i++;
            } else {
                cmd[j++] = src[i];
            }
        }
        cmd[j] = '\0';
        int pfd[2];
        if (pipe(pfd) == 0) {
            pid_t pid = fork();
            if (pid == 0) {
                close(pfd[0]);
                dup2(pfd[1], STDOUT_FILENO);
                dup2(pfd[1], STDERR_FILENO);
                if (pfd[1] > 2) close(pfd[1]);
                setsid();
                /* stdin heredado también fuera: el hijo no debe compartir
                   el terminal del anfitrión (es el PTY del harness en los
                   tests); al terminar no debe poder tocar su sesión/EOF. */
                {
                    int devnull = open("/dev/null", O_RDONLY);
                    if (devnull >= 0) {
                        dup2(devnull, STDIN_FILENO);
                        if (devnull > STDERR_FILENO) close(devnull);
                    }
                }
                /* El padre (markterm) tiene abiertos el master del PTY, el
                   slave reabierto y el stdin/stdout del anfitrión. Sin
                   cerrarlos, este hijo hereda copias: en Darwin, al leer su
                   salida por el pipe, el EOF/HUP del master heredado puede
                   confundirse con el cierre del hijo principal y el bucle
                   principal sale con 0 (visto en Studio/macOS tras el spawn
                   de métricas). Cerrar todo salvo 0/1/2 es la higiene
                   estándar de un spawn desacoplado. */
                for (int fd = 3; fd < 1024; fd++) close(fd);
                execl("/bin/sh", "sh", "-c", cmd, (char*)NULL);
                _exit(127);
            }
            close(pfd[1]);
            if (pid > 0) {
                int flags = fcntl(pfd[0], F_GETFL, 0);
                if (flags >= 0) fcntl(pfd[0], F_SETFL, flags | O_NONBLOCK);
                if (vt->spawn_count < VT_MAX_SPAWN_FDS) vt->spawn_fds[vt->spawn_count++] = pfd[0];
                else close(pfd[0]);
            } else {
                close(pfd[0]);
            }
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
            image_release_dirty(vt, m);
            m->active = false;
        }
        if (vt->modal_active && vt->modal_id == id) {
            // A closed modal must stop capturing the keyboard.
            vt->modal_active = false;
            vt->modal_value[0] = '\0';
            vt->modal_len = 0;
            dirty_modal_rows(vt);
        }
    } else if (strcmp(f[0], "graphtoggle") == 0 && n == 1) {
        // Alterna entre kitty graphics y el modo unicode (bloques).
        if (vt->graphics_mode_set != NULL) {
            vt->graphics_mode_set(vt,
                vt->graphics_mode == VT_GRAPHICS_KITTY ? VT_GRAPHICS_OFF
                                                        : VT_GRAPHICS_KITTY);
        }
        video_refresh(vt);
    } else if (strcmp(f[0], "videoset") == 0 && n > 5) {
        // videoset|<indice>|<archivo>|<fps>|<columnas>|<filas>[|<nombre>]
        // El archivo es un vídeo real (mp4, mkv, webm...); ffmpeg lo decodifica.
        int vi = atoi(f[1]);
        if (vi >= 0 && vi < VT_MAX_VIDEOS && f[2][0] != '\0') {
            VtVideo* clip = &vt->videos[vi];
            video_stop_decoder(clip);
            free(clip->frame_buf);
            memset(clip, 0, sizeof(*clip));
            clip->fd = -1;
            (void)snprintf(clip->path, sizeof(clip->path), "%s", f[2]);
            if (n > 6 && f[6][0] != '\0')
                (void)snprintf(clip->name, sizeof(clip->name), "%s", f[6]);
            else
                video_name(f[2], clip->name, sizeof(clip->name));
            clip->fps = atoi(f[3]);
            if (clip->fps < 1) clip->fps = 1;
            if (clip->fps > 60) clip->fps = 60;
            int cols = atoi(f[4]);
            int rows = atoi(f[5]);
            if (cols < 1) cols = 1;
            if (cols > VT_MAX_COLS / 2) cols = VT_MAX_COLS / 2;
            if (rows < 1) rows = 1;
            if (rows > VT_MAX_ROWS / 2) rows = VT_MAX_ROWS / 2;
            clip->cols = cols;
            clip->rows = rows;
            // Doble de resolución por eje respecto a los medios bloques: el
            // modo unicode muestrea hacia abajo y el modo kitty gana detalle
            // sin que haya que redecodificar al cambiar de modo.
            clip->width = cols * 2;
            clip->height = rows * 4;
            clip->frame_buf = malloc((size_t)clip->width *
                                     (size_t)clip->height * 3);
            if (clip->frame_buf == NULL) {
                clip->failed = true;
            } else {
                clip->frames = video_probe_frames(clip->path, clip->fps);
            }
            if (vi + 1 > vt->video_count) vt->video_count = vi + 1;
        }
    } else if (strcmp(f[0], "videostage") == 0 && n > 3) {
        // videostage|<id del image>|<id de la barra>|<id del estado>
        vt->video_stage = atoi(f[1]);
        vt->video_bar = atoi(f[2]);
        vt->video_status = atoi(f[3]);
        // Montar un stage nuevo (relanzar el demo) arranca en reproducción:
        // la pausa de la sesión anterior no debe quedarse pegada.
        vt->video_paused = false;
        // Montar el stage en la fila actual: si se relanza el demo sin
        // cerrar el anterior, la imagen no debe quedarse anclada arriba.
        VtMark* stage = find_element(vt, vt->video_stage);
        if (stage != NULL && stage->kind == EL_IMAGE &&
            (stage->line_id != vt->line_ids[vt->cy] || stage->x != vt->reg_x)) {
            mark_dirty_for_line(vt, stage->line_id);
            stage->line_id = vt->line_ids[vt->cy];
            stage->x = vt->reg_x;
            mark_dirty(vt, vt->cy);
            vt->dirty = true;
        }
        video_start(vt);
        video_refresh(vt);
    } else if ((strcmp(f[0], "video") == 0 || strcmp(f[0], "videoshow") == 0) && n > 1) {
        // video|<indice>: fija el clip activo y empieza a decodificarlo.
        int vi = atoi(f[1]);
        if (vi >= 0 && vi < vt->video_count) {
            if (vi != vt->video_index) {
                video_stop_decoder(&vt->videos[vt->video_index]);
                vt->video_index = vi;
                vt->video_accum = 0;
            }
            video_start(vt);
            video_refresh(vt);
        }
    } else if (strcmp(f[0], "videopause") == 0) {
        // Alterna la pausa del clip activo.
        vt->video_paused = !vt->video_paused;
        video_refresh(vt);
    } else if ((strcmp(f[0], "videonext") == 0 || strcmp(f[0], "videoprev") == 0) && n == 1) {
        // Retroceder/Adelantar: cambian de clip y reinician el decodificador.
        if (vt->video_count > 0) {
            video_stop_decoder(&vt->videos[vt->video_index]);
            if (strcmp(f[0], "videonext") == 0)
                vt->video_index = (vt->video_index + 1) % vt->video_count;
            else
                vt->video_index = (vt->video_index + vt->video_count - 1) % vt->video_count;
            vt->video_accum = 0;
            video_start(vt);
            video_refresh(vt);
        }
    } else if (strcmp(f[0], "videoseek") == 0 && n > 1) {
        // videoseek|<frames>: salta dentro del clip activo (con vuelta).
        if (vt->video_count > 0) {
            VtVideo* clip = &vt->videos[vt->video_index];
            int delta = atoi(f[1]);
            int pos = clip->pos + delta;
            if (clip->frames > 0) {
                pos %= clip->frames;
                if (pos < 0) pos += clip->frames;
            } else if (pos < 0) {
                pos = 0;
            }
            clip->pos = pos;
            vt->video_accum = 0;
            if (clip->fd >= 0 || clip->decoder > 0) {
                video_stop_decoder(clip);
            }
            if (!video_spawn_decoder(clip, pos)) clip->failed = true;
            video_refresh(vt);
        }
    }
}

void run_action(Vt* vt, VtMark* m, const char* action);
void run_single_action(Vt* vt, VtMark* action_mark, char* action);

void run_action(Vt* vt, VtMark* m, const char* action) {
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

    // Una acción encadenada puede crear elementos y hacer crecer la tabla
    // de marks: se conserva el índice, no el puntero, y se reobtiene antes
    // de cada eslabón.
    int mark_index = -1;
    if (m != NULL && vt->marks != NULL && m >= vt->marks &&
        m < vt->marks + vt->marks_cap)
        mark_index = (int)(m - vt->marks);
    char* current = buffer;
    while (current != NULL) {
        char* next = strchr(current, '+');
        if (next != NULL) *next++ = '\0';
        for (char* p = current; *p != '\0'; p++) {
            if (*p == '\x01') *p = '+';
        }
        VtMark* am = NULL;
        if (mark_index >= 0 && mark_index < vt->marks_cap)
            am = &vt->marks[mark_index];
        run_single_action(vt, am, current);
        current = next;
    }
}

static int line_physical_row(Vt* vt, int line_id) {
    for (int r = 0; r < vt->rows; r++) {
        if (vt->line_ids[r] == line_id) return r;
    }
    return -1;
}

static int history_chrono_index(Vt* vt, int line_id) {
    for (int i = 0; i < vt->hist_count; i++) {
        int actual = (vt->hist_head - vt->hist_count + i + VT_SCROLLBACK)
                     % VT_SCROLLBACK;
        if (vt->history_line_ids[actual] == line_id) return i;
    }
    return -1;
}

static int history_chrono_actual(Vt* vt, int horo) {
    return (vt->hist_head - vt->hist_count + horo + VT_SCROLLBACK)
           % VT_SCROLLBACK;
}

static void fill_text_cells(Vt* vt, VtCell* row, const char* text,
                            uint16_t attr) {
    uint32_t cps[VT_MAX_COLS];
    int count = decode_utf8(text, cps, VT_MAX_COLS);
    for (int c = 0; c < vt->cols; c++) {
        blank_cell(vt, &row[c]);
        row[c].cp = c < count ? cps[c] : ' ';
        row[c].attr = attr;
    }
}

/* Inserta las líneas de un <details> directamente en el historial, justo
 * después de su ancla. Así un details visible al hacer scrollback se puede
 * desplegar sin saltar al final de la pantalla. */
static bool details_expand_history(Vt* vt, VtMark* m, int old_vis) {
    int hidx = history_chrono_index(vt, m->line_id);
    if (hidx < 0) return false;
    int count = 1;
    for (const char* p = m->body; *p != '\0'; p++) if (*p == '~') count++;
    int old_count = vt->hist_count;
    int drop = old_count + count - VT_SCROLLBACK;
    if (drop < 0) drop = 0;
    if (hidx < drop) return false;  // el ancla se perdería al hacer sitio
    int new_count = old_count - drop + count;
    if (new_count <= 0) return false;
    VtCell* tmp = malloc((size_t)new_count * (size_t)vt->cols * sizeof(VtCell));
    int* ids = malloc((size_t)new_count * sizeof(int));
    if (tmp == NULL || ids == NULL) {
        free(tmp);
        free(ids);
        return false;
    }
    int out = 0;
    for (int k = drop; k <= hidx; k++) {
        int actual = history_chrono_actual(vt, k);
        memcpy(tmp + (size_t)out * (size_t)vt->cols,
               vt->history[actual],
               (size_t)vt->cols * sizeof(VtCell));
        ids[out++] = vt->history_line_ids[actual];
    }
    const char* part = m->body;
    for (int i = 0; i < count; i++) {
        const char* end = strchr(part, '~');
        size_t len = end != NULL ? (size_t)(end - part) : strlen(part);
        char text[VT_MARK_TEXT];
        if (len >= sizeof(text)) len = sizeof(text) - 1;
        memcpy(text, part, len);
        text[len] = '\0';
        VtCell* row = tmp + (size_t)out * (size_t)vt->cols;
        fill_text_cells(vt, row, text,
                        VT_ATTR_DEF_FG | VT_ATTR_DEF_BG | VT_ATTR_BOLD);
        ids[out++] = vt->next_line_id++;
        part = end != NULL ? end + 1 : NULL;
        if (part == NULL && i + 1 < count) part = "";
    }
    for (int k = hidx + 1; k < old_count; k++) {
        int actual = history_chrono_actual(vt, k);
        memcpy(tmp + (size_t)out * (size_t)vt->cols,
               vt->history[actual],
               (size_t)vt->cols * sizeof(VtCell));
        ids[out++] = vt->history_line_ids[actual];
    }
    for (int k = 0; k < out; k++) {
        memcpy(vt->history[k], tmp + (size_t)k * (size_t)vt->cols,
               (size_t)vt->cols * sizeof(VtCell));
        vt->history_line_ids[k] = ids[k];
    }
    vt->hist_head = out % VT_SCROLLBACK;
    vt->hist_count = out;
    free(tmp);
    free(ids);
    int anchor_chrono = hidx - drop;
    int view = out + old_vis - anchor_chrono;
    if (view < 0) view = 0;
    if (view > vt->hist_count) view = vt->hist_count;
    vt->view = view;
    m->max = count;
    m->value = 1;
    for (int r = 0; r < vt->rows; r++) mark_dirty(vt, r);
    mark_dirty_for_line(vt, m->line_id);
    vt->dirty = true;
    return true;
}

static void details_collapse_history(Vt* vt, VtMark* m, int old_vis) {
    int hidx = history_chrono_index(vt, m->line_id);
    if (hidx < 0) { m->max = 0; m->value = 0; return; }
    int count = m->max;
    if (count > vt->hist_count - hidx - 1) count = vt->hist_count - hidx - 1;
    if (count < 0) count = 0;
    int old_count = vt->hist_count;
    int new_count = old_count - count;
    VtCell* tmp = malloc((size_t)(new_count > 0 ? new_count : 1) *
                         (size_t)vt->cols * sizeof(VtCell));
    int* ids = malloc((size_t)(new_count > 0 ? new_count : 1) * sizeof(int));
    if (tmp == NULL || ids == NULL) {
        free(tmp);
        free(ids);
        return;
    }
    int out = 0;
    for (int k = 0; k < old_count; k++) {
        if (k > hidx && k <= hidx + count) continue;
        int actual = history_chrono_actual(vt, k);
        memcpy(tmp + (size_t)out * (size_t)vt->cols,
               vt->history[actual],
               (size_t)vt->cols * sizeof(VtCell));
        ids[out++] = vt->history_line_ids[actual];
    }
    for (int k = 0; k < out; k++) {
        memcpy(vt->history[k], tmp + (size_t)k * (size_t)vt->cols,
               (size_t)vt->cols * sizeof(VtCell));
        vt->history_line_ids[k] = ids[k];
    }
    vt->hist_head = out % VT_SCROLLBACK;
    vt->hist_count = out;
    free(tmp);
    free(ids);
    for (int i = 0; i < vt->marks_cap; i++) {
        VtMark* child = &vt->marks[i];
        if (child != m && child->active && child->parent_id == m->id) {
            image_release(child);
            child->max = 0;
            child->value = 0;
            child->active = false;
        }
    }
    int view = out + old_vis - hidx;
    if (view < 0) view = 0;
    if (view > vt->hist_count) view = vt->hist_count;
    vt->view = view;
    m->max = 0;
    m->value = 0;
    for (int r = 0; r < vt->rows; r++) mark_dirty(vt, r);
    mark_dirty_for_line(vt, m->line_id);
    vt->dirty = true;
}

static bool details_expand(Vt* vt, VtMark* m) {
    int old_view = vt->view;
    int old_vis = mark_visible_top(vt, m);
    int row = line_physical_row(vt, m->line_id);
    if (row < 0) return details_expand_history(vt, m, old_vis);
    int count = 1;
    for (const char* p = m->body; *p != '\0'; p++) if (*p == '~') count++;
    int room = vt->rows - 1 - row;
    if (count > room) {
        int need = count - room;
        scroll_region(vt, need, true);
        row = line_physical_row(vt, m->line_id);
        if (row < 0) row = 0;
    }
    int inserted = insert_blank_lines(vt, row, count);
    if (inserted <= 0) return false;
    int mark_index = (int)(m - vt->marks);
    const char* part = m->body;
    for (int i = 0; part != NULL && i < inserted; i++) {
        const char* end = strchr(part, '~');
        size_t len = end != NULL ? (size_t)(end - part) : strlen(part);
        char text[VT_MARK_TEXT];
        if (len >= sizeof(text)) len = sizeof(text) - 1;
        memcpy(text, part, len);
        text[len] = '\0';
        write_text_row(vt, row + 1 + i, text, VT_ATTR_DEF_FG | VT_ATTR_DEF_BG | VT_ATTR_BOLD);
        if (text[0] == '+' && text[1] == ' ') {
            // Línea hija: "+ <summary>|<lineas con ^>" crea un <details>
            // anidado anclado a la línea insertada; se pliega con el padre.
            const char* sum = text + 2;
            const char* bar = strchr(sum, '|');
            char summary[VT_MARK_TEXT];
            char child_body[VT_MARK_TEXT];
            size_t sl = bar != NULL ? (size_t)(bar - sum) : strlen(sum);
            if (sl >= sizeof(summary)) sl = sizeof(summary) - 1;
            memcpy(summary, sum, sl);
            summary[sl] = '\0';
            child_body[0] = '\0';
            if (bar != NULL) {
                size_t bl = strlen(bar + 1);
                if (bl >= sizeof(child_body)) bl = sizeof(child_body) - 1;
                memcpy(child_body, bar + 1, bl);
                child_body[bl] = '\0';
                for (char* q = child_body; *q != '\0'; q++)
                    if (*q == '^') *q = '~';
            }
            VtMark* parent = &vt->marks[mark_index];
            VtMark* child = alloc_element(vt, EL_DETAILS, next_free_id(vt));
            if (child != NULL) {
                child->line_id = vt->line_ids[row + 1 + i];
                child->row = row + 1 + i;
                child->group = parent->group;
                child->parent_id = parent->id;
                set_element_text(child, summary);
                memcpy(child->body, child_body, strlen(child_body) + 1);
                child->value = 0;
                child->max = 0;
                child->active = true;
            }
            m = &vt->marks[mark_index];
        }
        part = end != NULL ? end + 1 : NULL;
    }
    m->max = inserted;
    m->value = 1;
    vt->view = old_view;
    if (vt->view > vt->hist_count) vt->view = vt->hist_count;
    for (int r = 0; r < vt->rows; r++) mark_dirty(vt, r);
    mark_dirty_for_line(vt, m->line_id);
    vt->dirty = true;
    return true;
}

static void details_collapse(Vt* vt, VtMark* m) {
    if (!m->value) return;
    int old_view = vt->view;
    int old_vis = mark_visible_top(vt, m);
    int row = line_physical_row(vt, m->line_id);
    if (row < 0) { details_collapse_history(vt, m, old_vis); return; }
    // Los <details> hijos viven dentro de las líneas del padre: al plegar
    // se desactivan para no dejar componentes huérfanos.
    for (int i = 0; i < vt->marks_cap; i++) {
        VtMark* child = &vt->marks[i];
        if (child != m && child->active && child->parent_id == m->id) {
            image_release(child);
            child->max = 0;
            child->value = 0;
            child->active = false;
        }
    }
    delete_lines(vt, row, m->max);
    m->max = 0;
    m->value = 0;
    vt->view = old_view;
    if (vt->view > vt->hist_count) vt->view = vt->hist_count;
    for (int r = 0; r < vt->rows; r++) mark_dirty(vt, r);
    mark_dirty_for_line(vt, m->line_id);
    vt->dirty = true;
}

static void details_refresh(Vt* vt, VtMark* m) {
    if (m == NULL || m->kind != EL_DETAILS) return;
    bool was_open = m->value != 0;
    bool has_content = m->body[0] != '\0' && strcmp(m->body, "(sin peticiones)") != 0;
    if (was_open) details_collapse(vt, m);
    if (was_open || has_content) details_expand(vt, m);
    else { mark_dirty_for_line(vt, m->line_id); vt->dirty = true; }
}
bool vt_element_click(Vt* vt, int row, int col, int button) {
    if (button != 0) return false;
    if (overlay_click(vt, row, col)) return true;
    vt->action_row = row;
    int idx = vt_element_at(vt, row, col);
    if (idx < 0) return false;
    VtMark* m = &vt->marks[idx];

    // Los estáticos consumen el clic sin reenviar nada al hijo.
    if (m->kind == EL_TEXT || m->kind == EL_IMAGE || m->kind == EL_SPINNER)
        return true;
    if (m->kind == EL_LIST) {
        int top = element_top_row(vt, m);
        if (top < 0) return true;
        if (row == top) return true;  // la cabecera solo consume el clic
        if (m->max <= 0) return false;
        int index = m->pos + (row - top - 1);
        if (index < 0 || index >= list_item_count(m)) return false;
        list_select(vt, m, index);
        char item[VT_MARK_TEXT];
        char out[VT_MARK_TEXT + 32];
        list_part(m, index, item, sizeof(item));
        snprintf(out, sizeof(out), "LISTA %d: %s", m->id, item);
        // La seleccion es el valor visible del componente (como la
        // sparkline): se muestra aunque MARKTERM_EVENTS este apagado.
        show_event_ex(vt, m->line_id, out, element_visual_width(vt, m) + 2, true);
        run_action(vt, m, m->action);
        return true;
    }
    if (m->kind == EL_MENU) {
        int count = menu_count(m);
        int selected = m->value;
        if (selected < 0 || selected >= count) selected = 0;
        vt->modal_sel = selected;
        vt->modal_active = true;
        vt->modal_id = m->id;
        vt->modal_kind = EL_MENU;
        snprintf(vt->modal_prompt, sizeof(vt->modal_prompt), "%s", m->text);
        vt->modal_value[0] = '\0';
        vt->modal_len = 0;
        dirty_modal_rows(vt);
        return true;
    }
    if (m->kind == EL_LINK) {
        copy_to_clipboard(vt, m->url);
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
        run_action(vt, m, m->action[0] ? m->action : m->body);
        m = &vt->marks[idx];
        snprintf(out, sizeof(out), "BOTON %d: %s", m->id,
                 m->body[0] ? m->body : "click");
        show_event(vt, m->line_id, out, (int)strlen(m->text) + 6);
        return true;
    }
    if (m->kind == EL_DETAILS) {
        if (!m->value) details_expand(vt, m);
        else details_collapse(vt, m);
        char out[128];
        snprintf(out, sizeof(out), "DETALLES %d: %s", m->id, m->value ? "expandido" : "plegado");
        show_event(vt, m->line_id, out, (int)strlen(m->text) + 4);
        return true;
    }
    if (m->kind == EL_CHECKBOX) {
        m->value = m->value ? 0 : 1;
        run_action(vt, m, m->action[0] ? m->action : m->body);
        m = &vt->marks[idx];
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
        int local = col - m->x;
        if (local >= 0 && local < width) {
            int value = local * m->max / (width > 1 ? width - 1 : 1);
            if (value < 0) value = 0;
            if (value > m->max) value = m->max;
            m->value = value;
        }
        vt->drag_id = m->id;
        vt->drag_changed = false;
        run_action(vt, m, m->action[0] ? m->action : m->body);
        m = &vt->marks[idx];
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
        int local = col - m->x;
        for (int i = 0; pipe_field(m->text, i, field, sizeof(field)); i++) {
            int len = (int)strlen(field) + 2;
            if (local >= start && local < start + len) {
                m->value = i;
                // Cada widget de pestañas puede tener su propia base de
                // grupos (group_base); por defecto 0 -> panel i+1.
                vt->active_group = m->group_base > 0 ? m->group_base + i : i + 1;
                repaint_group_rows(vt);
                for (int r = 0; r < vt->rows; r++) mark_dirty(vt, r);
                vt->dirty = true;
                run_action(vt, m, m->action);
                m = &vt->marks[idx];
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
        int local = col - m->x;
        char field[VT_MARK_TEXT];
        for (int i = 0; pipe_field(m->body, i, field, sizeof(field)); i++) {
            // Mismo ancho en celdas que usa el render: "( ) " + label + "  ".
            int len = 4 + decode_utf8(field, NULL, 0) + 2;
            if (local >= pos && local < pos + len) {
                m->value = i;
                char out[128];
                size_t n = (size_t)snprintf(out, sizeof(out), "RADIO %d: ", m->id);
                size_t room = sizeof(out) - n - 1;
                size_t len2 = strlen(field);
                if (len2 > room) len2 = room;
                memcpy(out + n, field, len2);
                out[n + len2] = '\0';
                show_event(vt, m->line_id, out, pos + len);
                run_action(vt, m, m->action);
                m = &vt->marks[idx];
                mark_dirty_for_line(vt, m->line_id);
                vt->dirty = true;
                return true;
            }
            pos += len;
        }
        return false;
    }
    if (m->kind == EL_BADGE) {
        run_action(vt, m, m->body);
        m = &vt->marks[idx];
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
        run_action(vt, m, m->action);
        return true;
    }
    if (m->kind == EL_SPARKLINE) {
        char suffix[32];
        sparkline_suffix(m, suffix, sizeof(suffix));
        char out[128];
        snprintf(out, sizeof(out), "SPARKLINE %d: %s", m->id, suffix);
        // El valor es la acción visible del elemento, como en <a>: no es un
        // log de eventos y debe verse aunque MARKTERM_EVENTS esté apagado.
        show_event_ex(vt, m->line_id, out, (int)strlen(m->text) + 4, true);
        run_action(vt, m, m->action);
        return true;
    }
    if (m->kind == EL_TABLE) {
        int rows = table_row_count(m);
        if (m->max > 0) {
            int top = element_top_row(vt, m);
            if (top < 0) return true;
            if (row == top) return true;
            int index = m->pos + (row - top - 1);
            if (index < 0 || index >= rows) return false;
            m->value = index;
            table_paint(vt, m);
        } else if (rows > 0) {
            // Selección directa por columna dentro de la línea compacta.
            int local = col - m->x;
            int begin = decode_utf8(m->text, NULL, 0) + 2;
            int picked = -1;
            char rowtext[VT_MARK_TEXT];
            for (int t = 0; t < rows; t++) {
                table_row_text(m, t, rowtext, sizeof(rowtext));
                int width = 2 + decode_utf8(rowtext, NULL, 0) + 2;
                if (local >= begin && local < begin + width) { picked = t; break; }
                begin += width;
            }
            if (picked < 0) picked = (m->value + 1) % rows;
            m->value = picked;
        }
        char out[128];
        snprintf(out, sizeof(out), "FILA %d: %d", m->id, m->value);
        show_event(vt, m->line_id, out, (int)strlen(m->text) + 4);
        run_action(vt, m, m->action);
        m = &vt->marks[idx];
        if (m->max > 0) table_paint(vt, m);
        else mark_dirty_for_line(vt, m->line_id);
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

bool vt_element_drag(Vt* vt, int row, int col) {
    (void)row;
    if (vt->drag_id == 0) return false;
    VtMark* m = find_element(vt, vt->drag_id);
    if (m == NULL || !m->active || m->kind != EL_SLIDER) {
        vt->drag_id = 0;
        return false;
    }
    int width = vt->cols > 24 ? 16 : 8;
    int local = col - m->x;
    if (local < 0) local = 0;
    if (local > width - 1) local = width - 1;
    int value = local * m->max / (width > 1 ? width - 1 : 1);
    if (value < 0) value = 0;
    if (value > m->max) value = m->max;
    if (value != m->value) {
        m->value = value;
        vt->drag_changed = true;
        mark_dirty_for_line(vt, m->line_id);
        vt->dirty = true;
    }
    return true;
}

void vt_element_mouse_release(Vt* vt) {
    int id = vt->drag_id;
    vt->drag_id = 0;
    if (id == 0 || !vt->drag_changed) return;
    vt->drag_changed = false;
    VtMark* m = find_element(vt, id);
    if (m != NULL && m->active && m->kind == EL_SLIDER)
        run_action(vt, m, m->action[0] ? m->action : m->body);
}

bool vt_element_scroll_at(Vt* vt, int row, int col, int delta) {
    int idx = vt_element_at(vt, row, col);
    if (idx < 0 || idx >= vt->marks_cap) return false;
    VtMark* m = &vt->marks[idx];
    // delta positivo = rueda hacia arriba (elementos anteriores).
    if (m->kind == EL_LIST) {
        list_scroll(vt, m, -delta);
        return true;
    }
    if (m->kind == EL_TABLE && m->max > 0) {
        int maxpos = table_row_count(m) - m->max;
        if (maxpos < 0) maxpos = 0;
        m->pos += -delta;
        if (m->pos < 0) m->pos = 0;
        if (m->pos > maxpos) m->pos = maxpos;
        table_paint(vt, m);
        return true;
    }
    return false;
}

static int focus_row(const Vt* vt, const VtMark* m) {
    for (int r = 0; r < vt->rows; r++) {
        if (line_id_at((Vt*)vt, r) == m->line_id) return r;
    }
    return -1;
}

static bool focus_eligible(const Vt* vt, const VtMark* m) {
    if (!m->active || !group_visible(vt, m)) return false;
    switch (m->kind) {
        case EL_LINK:
        case EL_BUTTON:
        case EL_DETAILS:
        case EL_CHECKBOX:
        case EL_TABS:
        case EL_TABLE:
        case EL_SLIDER:
        case EL_RADIO:
        case EL_BADGE:
        case EL_METER:
        case EL_EDIT:
        case EL_SELECT:
        case EL_MENU:
        case EL_SPARKLINE:
            break;
        default:
            return false;
    }
    if (m->kind == EL_BUTTON && !m->value) return false;
    return focus_row(vt, m) >= 0;
}

// Orden visual: fila, columna y, por estabilidad, índice de registro.
static int focus_collect(Vt* vt, int* out, int cap) {
    int n = 0;
    for (int i = 0; i < vt->marks_cap && n < cap; i++) {
        if (focus_eligible(vt, &vt->marks[i])) out[n++] = i;
    }
    for (int i = 1; i < n; i++) {
        int key = out[i];
        int key_row = focus_row(vt, &vt->marks[key]);
        int j = i - 1;
        while (j >= 0) {
            int prev_row = focus_row(vt, &vt->marks[out[j]]);
            if (prev_row < key_row ||
                (prev_row == key_row && vt->marks[out[j]].x <= vt->marks[key].x))
                break;
            out[j + 1] = out[j];
            j--;
        }
        out[j + 1] = key;
    }
    return n;
}

static void focus_repaint(Vt* vt, int old_index, int new_index) {
    if (old_index >= 0 && old_index < vt->marks_cap)
        mark_dirty_for_line(vt, vt->marks[old_index].line_id);
    if (new_index >= 0 && new_index < vt->marks_cap)
        mark_dirty_for_line(vt, vt->marks[new_index].line_id);
    vt->dirty = true;
}

bool vt_focus_active(const Vt* vt) { return vt->focus_mode; }

void vt_focus_clear(Vt* vt) {
    if (!vt->focus_mode && vt->focus_index < 0) return;
    int old = vt->focus_index;
    vt->focus_mode = false;
    vt->focus_index = -1;
    focus_repaint(vt, old, -1);
}

void vt_focus_toggle(Vt* vt) {
    if (vt->focus_mode) {
        vt_focus_clear(vt);
        return;
    }
    int cap = vt->marks_cap > 0 ? vt->marks_cap : 1;
    int* list = malloc((size_t)cap * sizeof(int));
    if (list == NULL) return;
    int n = focus_collect(vt, list, cap);
    if (n <= 0) { free(list); return; }
    int old = vt->focus_index;
    vt->focus_mode = true;
    vt->focus_index = list[0];
    focus_repaint(vt, old, vt->focus_index);
    free(list);
}

bool vt_focus_step(Vt* vt, int delta) {
    int cap = vt->marks_cap > 0 ? vt->marks_cap : 1;
    int* list = malloc((size_t)cap * sizeof(int));
    if (list == NULL) return false;
    int n = focus_collect(vt, list, cap);
    if (n <= 0) {
        free(list);
        vt_focus_clear(vt);
        return false;
    }
    int old = vt->focus_index;
    int pos = -1;
    for (int i = 0; i < n; i++) {
        if (list[i] == old) { pos = i; break; }
    }
    int next;
    if (!vt->focus_mode) {
        // F6 ya activa el primero; esto cubre llamadas directas al API.
        next = delta < 0 ? list[n - 1] : list[0];
        vt->focus_mode = true;
    } else if (pos < 0) {
        next = delta < 0 ? list[n - 1] : list[0];
    } else {
        int step = delta < 0 ? -1 : 1;
        next = list[(pos + step + n) % n];
    }
    vt->focus_index = next;
    focus_repaint(vt, old, next);
    free(list);
    return true;
}

bool vt_focus_activate(Vt* vt) {
    int idx = vt->focus_index;
    if (!vt->focus_mode || idx < 0 || idx >= vt->marks_cap) return false;
    VtMark* m = &vt->marks[idx];
    if (!focus_eligible(vt, m)) {
        vt_focus_clear(vt);
        return false;
    }
    int row = focus_row(vt, m);
    if (row < 0) {
        vt_focus_clear(vt);
        return false;
    }
    bool activated = vt_element_click(vt, row, m->x, 0);
    // La acción pudo crear elementos y mover la tabla de marks.
    m = idx < vt->marks_cap ? &vt->marks[idx] : NULL;
    // Editar o abrir un modal cede el teclado al componente; un panel que
    // oculta el elemento también invalida el foco.
    if (vt->edit_id != 0 || vt->modal_active || m == NULL ||
        !m->active || !group_visible(vt, m))
        vt_focus_clear(vt);
    return activated;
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
        run_action(vt, m, m->action);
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
    if (!vt->modal_active ||
        (vt->modal_kind != EL_SELECT && vt->modal_kind != EL_MENU))
        return;
    VtMark* m = find_element(vt, vt->modal_id);
    if (m == NULL) return;
    int count = 0;
    if (vt->modal_kind == EL_MENU) {
        count = menu_count(m);
    } else {
        char field[VT_MARK_TEXT];
        while (pipe_field(m->body, count, field, sizeof(field))) count++;
    }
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

    if ((vt->modal_kind == EL_SELECT || vt->modal_kind == EL_MENU) &&
        m != NULL) {
        if (c == '\r' || c == '\n') {
            char field[VT_MARK_TEXT];
            char act[VT_MARK_TEXT];
            field[0] = '\0';
            act[0] = '\0';
            char out[VT_MARK_TEXT + 64];
            if (vt->modal_kind == EL_MENU) {
                menu_item(m, vt->modal_sel, field, sizeof(field),
                          act, sizeof(act));
                snprintf(out, sizeof(out), "MENU %d: %s", m->id, field);
            } else {
                if (!pipe_field(m->body, vt->modal_sel, field, sizeof(field)))
                    field[0] = '\0';
                snprintf(out, sizeof(out), "SELECT %d: %s", m->id, field);
            }
            show_event(vt, m->line_id, out, (int)strlen(m->text) + 8);
            m->value = vt->modal_sel;
            run_action(vt, m, act[0] != '\0' ? act : m->action);
            vt->modal_active = false;
            mark_dirty_for_line(vt, m->line_id);
            vt->dirty = true;
            return;
        }
        if (c == 27) { vt->modal_active = false; return; }
        if (c >= '1' && c <= '9') {
            int idx = c - '1';
            char field[VT_MARK_TEXT];
            if (vt->modal_kind == EL_MENU) {
                if (idx < menu_count(m)) vt->modal_sel = idx;
            } else if (pipe_field(m->body, idx, field, sizeof(field))) {
                vt->modal_sel = idx;
            }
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
        // Igual que el edittext: borra el codepoint UTF-8 completo, no un byte.
        while (vt->modal_len > 0 &&
               ((unsigned char)vt->modal_value[vt->modal_len - 1] & 0xc0) == 0x80)
            vt->modal_len--;
        if (vt->modal_len > 0) vt->modal_len--;
        vt->modal_value[vt->modal_len] = '\0';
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

static int digits10(int value) {
    if (value < 0) value = -value;
    int digits = 1;
    while (value >= 10) {
        value /= 10;
        digits++;
    }
    return digits;
}

static int sparkline_width(const VtMark* m) {
    int values[VT_SPARK_MAX];
    int count = sparkline_read(m->body, values, VT_SPARK_MAX);
    int width = decode_utf8(m->text, NULL, 0);
    if (count <= 0) return width;
    if (width > 0) width += 1;  // espacio tras la etiqueta
    width += count;
    char suffix[32];
    sparkline_suffix(m, suffix, sizeof(suffix));
    width += 1 + (int)strlen(suffix);  // espacio + último valor/unidad
    return width;
}

// El hit-test debe cubrir exactamente lo que se dibuja, no la fila entera:
// un clic en el vacío no debe consumir el evento ni activar otro elemento.
static int element_visual_width(const Vt* vt, const VtMark* m) {
    switch (m->kind) {
        case EL_LINK:
        case EL_TEXT:
            return m->len;
        case EL_BUTTON:
        case EL_CHECKBOX:
            return decode_utf8(m->text, NULL, 0) + 4;
        case EL_DETAILS:
            return decode_utf8(m->text, NULL, 0) + 2;
        case EL_BADGE:
            return decode_utf8(m->text, NULL, 0) + 4;
        case EL_SLIDER: {
            int track = vt->cols > 24 ? 16 : 8;
            int pct = pct_of(m->value, m->max);
            return track + 5 + digits10(pct) + decode_utf8(m->text, NULL, 0);
        }
        case EL_TABS: {
            int width = 0;
            char field[VT_MARK_TEXT];
            for (int i = 0; pipe_field(m->text, i, field, sizeof(field)); i++) {
                if (i > 0) width += 3;  // " | "
                width += decode_utf8(field, NULL, 0) + 2;  // "[x]" o " x "
            }
            return width;
        }
        case EL_TABLE: {
            int width = decode_utf8(m->text, NULL, 0) + 2;
            const char* part = m->body;
            while (part != NULL && *part != '\0') {
                const char* end = strchr(part, ';');
                size_t len = end != NULL ? (size_t)(end - part) : strlen(part);
                width += 2 + (int)len + 2;  // selector + fila + separador
                part = end != NULL ? end + 1 : NULL;
            }
            return width;
        }
        case EL_SELECT: {
            char selected[VT_MARK_TEXT];
            int width = decode_utf8(m->text, NULL, 0) + 8;
            if (pipe_field(m->body, m->value, selected, sizeof(selected)))
                width += decode_utf8(selected, NULL, 0);
            return width;
        }
        case EL_RADIO: {
            int width = 0;
            char field[VT_MARK_TEXT];
            for (int i = 0; pipe_field(m->body, i, field, sizeof(field)); i++)
                width += 6 + decode_utf8(field, NULL, 0);  // "( ) " + label + "  "
            return width;
        }
        case EL_METER: {
            int bar = vt->cols > 30 ? 12 : 6;
            int pct = pct_of(m->value, m->max);
            return decode_utf8(m->text, NULL, 0) + bar + digits10(pct) + 4;
        }
        case EL_EDIT:
            return decode_utf8(m->text, NULL, 0) +
                   decode_utf8(m->body, NULL, 0) + 5;
        case EL_SPARKLINE:
            return sparkline_width(m);
        case EL_MENU: {
            int width = decode_utf8(m->text, NULL, 0) + 8;
            char item[VT_MARK_TEXT];
            char act[VT_MARK_TEXT];
            if (menu_item(m, m->value, item, sizeof(item), act, sizeof(act)))
                width += decode_utf8(item, NULL, 0);
            return width;
        }
        case EL_LIST: {
            int width = decode_utf8(m->text, NULL, 0) + 2;
            char item[VT_MARK_TEXT];
            if (list_item_count(m) > 0) {
                list_part(m, m->value, item, sizeof(item));
                width += 2 + decode_utf8(item, NULL, 0);
            }
            return width;
        }
        case EL_SPINNER:
            // Un frame, separador y etiqueta opcional.
            return 1 + (m->text[0] != '\0'
                            ? 1 + decode_utf8(m->text, NULL, 0)
                            : 0);
        case EL_IMAGE:
            return vt_image_cells_x(m);
        default:
            return 0;
    }
}

int vt_element_at(const Vt* vt, int row, int col) {
    if (row < 0 || row >= vt->rows || col < 0 || col >= vt->cols) return -1;
    int line_id = line_id_at((Vt*)vt, row);
    // The renderer lets later elements win when they overlap; clicks must
    // resolve in the same order.
    for (int i = vt->marks_cap - 1; i >= 0; i--) {
        const VtMark* m = &vt->marks[i];
        if (!m->active || !group_visible(vt, m)) continue;
        if (m->kind == EL_IMAGE) {
            VtGeom g = vt_element_geometry((Vt*)vt, m);
            if (!g.visible) continue;
            if (row < g.top || row >= g.top + g.rows) continue;
            if (col >= g.left && col < g.left + g.cols) return i;
            continue;
        }
        if (m->kind == EL_LIST) {
            // Cabecera + filas insertadas debajo; el bloque se ancla al
            // line_id de la cabecera, como <details>.
            int top = element_top_row(vt, m);
            if (top < 0 || col < m->x) continue;
            if (row == top) {
                if (col - m->x < element_visual_width(vt, m)) return i;
            } else if (m->max > 0 && row > top && row <= top + m->max &&
                       col < vt->cols) {
                return i;
            }
            continue;
        }
        if (m->kind == EL_TABLE && m->max > 0) {
            int top = element_top_row(vt, m);
            if (top < 0 || col < m->x) continue;
            if (row == top) {
                if (col - m->x < element_visual_width(vt, m)) return i;
            } else if (row > top && row <= top + m->max && col < vt->cols) {
                return i;
            }
            continue;
        }
        if (m->line_id != line_id) continue;
        if (col < m->x) continue;
        if (col - m->x < element_visual_width(vt, m)) return i;
    }
    return -1;
}

void vt_collect_spawn_fds(Vt* vt, int* fds, int* count, int max) {
    *count = 0;
    for (int i = 0; i < vt->spawn_count && *count < max; i++) {
        if (vt->spawn_fds[i] >= 0) fds[(*count)++] = vt->spawn_fds[i];
    }
}

void vt_drain_spawn_fds(Vt* vt) {
    char buf[4096];
    for (int i = 0; i < vt->spawn_count; ) {
        int fd = vt->spawn_fds[i];
        if (fd < 0) { vt->spawn_fds[i] = vt->spawn_fds[--vt->spawn_count]; continue; }
        for (;;) {
            ssize_t n = read(fd, buf, sizeof(buf));
            if (n > 0) {
                vt_feed(vt, buf, (size_t)n);
                continue;
            }
            if (n == 0 || (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
                close(fd);
                vt->spawn_fds[i] = vt->spawn_fds[--vt->spawn_count];
                goto next;
            }
            break;
        }
        i++;
    next:;
    }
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

int line_id_at(Vt* vt, int r) {
    if (vt->view == 0) return vt->line_ids[r];
    if (r < vt->view) {
        int actual = history_index(vt, r);
        return actual >= 0 ? vt->history_line_ids[actual] : -1;
    }
    int screen_row = r - vt->view;
    return screen_row >= 0 && screen_row < vt->rows ? vt->line_ids[screen_row] : -1;
}

void dirty_modal_rows(Vt* vt) {
    for (int r = 0; r < vt->rows; r++) mark_dirty(vt, r);
    vt->dirty = true;
}