#include "vt_internal.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Emite un solo canal de color. Los colores indexados conservan su índice y
 * se emiten como SGR 30-37/90-97/38;5;n para que el anfitrión aplique su
 * propia paleta; el color por defecto usa 39/49 salvo que un tema 9930
 * (claro=1 u oscuro=2) pida los colores explícitos del tema. */
static void emit_channel(char** buf, size_t* len, size_t* cap, int is_bg,
                         uint32_t color, const uint8_t rgb[3], int theme) {
    static const uint8_t light_fg[3] = {30, 30, 35};
    static const uint8_t light_bg[3] = {245, 245, 245};
    static const uint8_t dark_fg[3] = {220, 220, 225};
    static const uint8_t dark_bg[3] = {18, 18, 24};
    char tmp[48];
    if (color == VT_COLOR_DEFAULT) {
        if (theme == 1 || theme == 2) {
            const uint8_t* c = is_bg ? (theme == 1 ? light_bg : dark_bg)
                                     : (theme == 1 ? light_fg : dark_fg);
            int n = snprintf(tmp, sizeof(tmp),
                             is_bg ? "\x1b[48;2;%d;%d;%dm"
                                   : "\x1b[38;2;%d;%d;%dm",
                             c[0], c[1], c[2]);
            if (n > 0) append(buf, len, cap, tmp, (size_t)n);
        } else {
            append(buf, len, cap, is_bg ? "\x1b[49m" : "\x1b[39m", 5);
        }
        return;
    }
    if (VT_COLOR_IS_INDEX(color)) {
        int idx = VT_COLOR_INDEX_OF(color);
        int n;
        if (idx < 8)
            n = snprintf(tmp, sizeof(tmp), "\x1b[%dm", (is_bg ? 40 : 30) + idx);
        else if (idx < 16)
            n = snprintf(tmp, sizeof(tmp), "\x1b[%dm", (is_bg ? 100 : 90) + idx - 8);
        else
            n = snprintf(tmp, sizeof(tmp),
                         is_bg ? "\x1b[48;5;%dm" : "\x1b[38;5;%dm", idx);
        if (n > 0) append(buf, len, cap, tmp, (size_t)n);
        return;
    }
    int n = snprintf(tmp, sizeof(tmp),
                     is_bg ? "\x1b[48;2;%d;%d;%dm" : "\x1b[38;2;%d;%d;%dm",
                     rgb[0], rgb[1], rgb[2]);
    if (n > 0) append(buf, len, cap, tmp, (size_t)n);
}

static void emit_sgr(char** buf, size_t* len, size_t* cap,
                     uint16_t attr, uint32_t fg_color, const uint8_t fg[3],
                     uint32_t bg_color, const uint8_t bg[3], int theme) {
    append(buf, len, cap, "\x1b[0m", 4);
    if (attr & VT_ATTR_BOLD) append(buf, len, cap, "\x1b[1m", 4);
    if (attr & VT_ATTR_FAINT) append(buf, len, cap, "\x1b[2m", 4);
    if (attr & VT_ATTR_ITALIC) append(buf, len, cap, "\x1b[3m", 4);
    if (attr & VT_ATTR_UNDER) append(buf, len, cap, "\x1b[4m", 4);
    if (attr & VT_ATTR_BLINK) append(buf, len, cap, "\x1b[5m", 4);
    if (attr & VT_ATTR_REVERSE) append(buf, len, cap, "\x1b[7m", 4);
    if (attr & VT_ATTR_HIDDEN) append(buf, len, cap, "\x1b[8m", 4);
    if (attr & VT_ATTR_STRIKE) append(buf, len, cap, "\x1b[9m", 4);
    emit_channel(buf, len, cap, false, fg_color, fg, theme);
    emit_channel(buf, len, cap, true, bg_color, bg, theme);
}

// Applies an element's chosen colors/attributes on top of its native look.
// Unset channels keep the theme-aware defaults used by the terminal.
static void style_cell(const VtStyle* style, VtCell* cell, uint16_t base) {
    const uint16_t decorations = VT_ATTR_BOLD | VT_ATTR_FAINT | VT_ATTR_ITALIC |
                                 VT_ATTR_UNDER | VT_ATTR_BLINK |
                                 VT_ATTR_REVERSE | VT_ATTR_HIDDEN | VT_ATTR_STRIKE;
    uint16_t attr = base;
    if (style->mask & VT_STYLE_ATTR)
        attr = (uint16_t)((attr & (uint16_t)~decorations) |
                          (style->attr & decorations));
    if (style->mask & VT_STYLE_FG) {
        attr &= (uint16_t)~VT_ATTR_DEF_FG;
        memcpy(cell->fg, style->fg, 3);
        cell->fg_color = VT_COLOR_SET_RGB;
    }
    if (style->mask & VT_STYLE_BG) {
        attr &= (uint16_t)~VT_ATTR_DEF_BG;
        memcpy(cell->bg, style->bg, 3);
        cell->bg_color = VT_COLOR_SET_RGB;
    }
    cell->attr = attr;
}

// El foco se dibuja subrayado y en negrita: reverse no se ve cuando el
// elemento usa los colores por defecto del tema.
static void focus_style(const Vt* vt, const VtMark* m, VtCell* cell) {
    if (vt->focus_mode && vt->focus_index >= 0 && vt->focus_index < vt->marks_cap &&
        m == &vt->marks[vt->focus_index]) {
        cell->attr |= VT_ATTR_UNDER | VT_ATTR_BOLD;
    }
}

static void modal_geometry(Vt* vt, int* top, int* left, int* w, int* h) {
    int width = vt->cols - 10;
    if (width > 60) width = 60;
    if (width < 12) width = vt->cols;
    if (width < 4 || width > VT_MAX_COLS) { *h = 0; return; }
    int height = vt->modal_kind == EL_DIALOG ? 5 : 3;
    if (vt->modal_kind == EL_SELECT || vt->modal_kind == EL_MENU) {
        VtMark* sel = find_element(vt, vt->modal_id);
        int opts = 0;
        char fld[VT_MARK_TEXT];
        if (sel != NULL) {
            if (vt->modal_kind == EL_MENU) {
                opts = menu_count(sel);
            } else {
                while (pipe_field(sel->body, opts, fld, sizeof(fld))) opts++;
            }
        }
        // Titulo + una fila por opcion + bordes. Sin esto la ultima
        // opcion se quedaba fuera de la caja.
        height = 3 + opts;
        if (height < 3) height = 3;
        if (height > 9) height = 9;
        int t = (vt->rows - height) / 2;
        if (t < 0) t = 0;
        *top = t;
        *left = (vt->cols - width) / 2;
        *w = width;
        *h = height;
        return;
    }
    if (height > 6) height = 6;
    int t = (vt->rows - height) / 2;
    if (t < 0) t = 0;
    *top = t;
    *left = (vt->cols - width) / 2;
    *w = width;
    *h = height;
}

bool in_modal(Vt* vt, int r, int c) {
    if (!vt->modal_active) return false;
    int top, left, w, h;
    modal_geometry(vt, &top, &left, &w, &h);
    return h > 0 && r >= top && r < top + h && c >= left && c < left + w;
}

bool in_toast(Vt* vt, int r, int c) {
    // Sin toast activo toast_id es 0; find_element(0) devolvería un elemento
    // normal con id 0 (un <mark>), no la notificación.
    if (vt->toast_id <= 0) return false;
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
bool overlay_click(Vt* vt, int row, int col) {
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
    } else if (vt->modal_kind == EL_SELECT || vt->modal_kind == EL_MENU) {
        char title[VT_MARK_TEXT];
        size_t tn = 0;
        buf_add(title, &tn, sizeof(title),
                vt->modal_kind == EL_MENU ? " Menu: " : " Selecciona: ");
        buf_add(title, &tn, sizeof(title), vt->modal_prompt);
        modal_text(vt, 1, title, border_attr);
        VtMark* sel = find_element(vt, vt->modal_id);
        for (int rr = 2; rr < h - 1; rr++) {
            int idx = rr - 2;
            char fld[VT_MARK_TEXT];
            fld[0] = '\0';
            if (sel != NULL) {
                if (vt->modal_kind == EL_MENU) {
                    char act[VT_MARK_TEXT];
                    menu_item(sel, idx, fld, sizeof(fld), act, sizeof(act));
                } else {
                    pipe_field(sel->body, idx, fld, sizeof(fld));
                }
            }
            if (fld[0] == '\0') continue;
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
    // Los toast llevan id automático (> 0); el 0 es "no hay toast" y no debe
    // resolver al <mark> con id 0, o se pinta una caja fantasma.
    if (vt->toast_id <= 0) return;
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

static VtCell rendered_cell(Vt* vt, int r, int c,
                            const uint64_t* mark_words,
                            const uint64_t* image_words, int words) {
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
        VtMark* overlay = find_element(vt, vt->modal_id);
        if (overlay != NULL) style_cell(&overlay->style, &cell, cell.attr);
        if (cell.attr & VT_ATTR_REVERSE) {
            // Campo de entrada: texto oscuro sobre fondo claro (o los colores
            // elegidos para el elemento modal).
            uint8_t field_fg[3] = {0, 0, 0};
            uint8_t field_bg[3] = {255, 255, 255};
            if (overlay != NULL && (overlay->style.mask & VT_STYLE_FG))
                memcpy(field_fg, overlay->style.fg, 3);
            if (overlay != NULL && (overlay->style.mask & VT_STYLE_BG))
                memcpy(field_bg, overlay->style.bg, 3);
            cell.attr &= (uint16_t)~(VT_ATTR_REVERSE | VT_ATTR_DEF_FG | VT_ATTR_DEF_BG);
            memcpy(cell.fg, field_fg, 3);
            memcpy(cell.bg, field_bg, 3);
            cell.fg_color = VT_COLOR_SET_RGB;
            cell.bg_color = VT_COLOR_SET_RGB;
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
        VtMark* note = find_element(vt, vt->toast_id);
        if (note != NULL) style_cell(&note->style, &cell, cell.attr);
        return cell;
    }

    // Non-VT elements follow their line_id, including into the scrollback.
    bool has_mark = false, has_image = false;
    for (int w = 0; w < words; w++) {
        if (mark_words[w] != 0) has_mark = true;
        if (image_words[w] != 0) has_image = true;
    }
    if (!has_mark && !has_image) return cell;
    if (has_mark) {
    for (int w = 0; w < words; w++) {
    uint64_t mask = mark_words[w];
    while (mask != 0) {
        int bit = __builtin_ctzll(mask);
        mask &= mask - 1;
        int i = w * 64 + bit;
        if (i >= vt->marks_cap) continue;
        VtMark* m = &vt->marks[i];
        if (!group_visible(vt, m)) continue;

        if (m->kind == EL_HR) {
            cell.cp = ' ';
            // Línea blanca a todo lo ancho con texto negro explícito: es la
            // apariencia documentada de <hr>. 9932/9933 puede sobreescribir
            // canales concretos.
            cell.attr = VT_ATTR_BOLD;
            cell.fg[0] = cell.fg[1] = cell.fg[2] = 0;
            cell.bg[0] = cell.bg[1] = cell.bg[2] = 255;
            cell.fg_color = VT_COLOR_SET_RGB;
            cell.bg_color = VT_COLOR_SET_RGB;
            style_cell(&m->style, &cell, cell.attr);
            continue;
        }
        int ec = c - m->x;
        if (ec < 0) continue;
        if (m->kind == EL_PROGRESS) {
            char bar[VT_MARK_TEXT];
            int pct = m->value < 0 ? 0 : m->value > 100 ? 100 : m->value;
            int width = vt->cols > 20 ? 20 : vt->cols;
            int n = snprintf(bar, sizeof(bar), "[");
            for (int k = 0; k < width && n < (int)sizeof(bar) - 1; k++) {
                bar[n++] = k < width * pct / 100 ? '#' : '-';
            }
            n += snprintf(bar + n, sizeof(bar) - (size_t)n, "] %d%%", pct);
            if (ec >= n) continue;
            cell.cp = (uint32_t)(unsigned char)bar[ec];
            style_cell(&m->style, &cell, VT_ATTR_BOLD | VT_ATTR_DEF_FG | VT_ATTR_DEF_BG);
            if ((m->style.mask & VT_STYLE_FG) && ec > 0 && ec <= width &&
                bar[ec] == '-') {
                // Empty track is dimmed so the filled part pops.
                cell.fg[0] = (uint8_t)(cell.fg[0] / 2 + 24);
                cell.fg[1] = (uint8_t)(cell.fg[1] / 2 + 30);
                cell.fg[2] = (uint8_t)(cell.fg[2] / 2 + 38);
                cell.attr |= VT_ATTR_FAINT;
            }
            continue;
        }

        uint16_t style = VT_ATTR_DEF_FG | VT_ATTR_DEF_BG;
        int focus_from = 0, focus_to = -1;
        VtStyle local_style = m->style;
        const VtStyle* effective = &m->style;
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
            if (ec >= count) continue;
            cell.cp = glyphs[ec];
            style |= VT_ATTR_BOLD;
            style_cell(&m->style, &cell, style);
            focus_style(vt, m, &cell);
            continue;
        }
        if (m->kind == EL_RADIO || m->kind == EL_BADGE || m->kind == EL_METER) {
            char line[VT_MARK_TEXT];
            size_t n = 0;
            if (m->kind == EL_RADIO) {
                char field[VT_MARK_TEXT];
                for (int pi = 0; pipe_field(m->body, pi, field, sizeof(field)); pi++) {
                    buf_add(line, &n, sizeof(line), pi == m->value ? "(•) " : "( ) ");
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
            if (ec >= count) continue;
            cell.cp = glyphs[ec];
            style |= m->kind == EL_BADGE ? VT_ATTR_BOLD | VT_ATTR_REVERSE
                                         : VT_ATTR_BOLD;
            style_cell(&m->style, &cell, style);
            focus_style(vt, m, &cell);
            continue;
        }
        if (m->kind == EL_SPINNER) {
            char line[VT_MARK_TEXT];
            size_t n = 0;
            buf_add(line, &n, sizeof(line), spinner_frame(m->value, m->pos));
            if (m->text[0] != '\0') {
                buf_ch(line, &n, sizeof(line), ' ');
                buf_add(line, &n, sizeof(line), m->text);
            }
            int count = decode_utf8(line, glyphs, VT_MARK_TEXT);
            if (ec >= count) continue;
            cell.cp = glyphs[ec];
            style |= VT_ATTR_BOLD;
            style_cell(&m->style, &cell, style);
            focus_style(vt, m, &cell);
            continue;
        }
        switch (m->kind) {
            case EL_MARK: {
                int idx = ec - m->pos;
                if (idx >= 0 && idx < m->len) cell.cp = m->codepoints[idx];
                else if (ec >= m->pos && ec < m->pos + m->len) cell.cp = ' ';
                else continue;
                style |= VT_ATTR_BOLD | VT_ATTR_UNDER;
                break;
            }
            case EL_LINK:
                if (ec >= m->len) continue;
                cell.cp = m->codepoints[ec];
                style |= VT_ATTR_UNDER;
                break;
            case EL_BUTTON: {
                char box[VT_MARK_TEXT + 8];
                snprintf(box, sizeof(box), "[ %s ]", m->text);
                int count = decode_utf8(box, glyphs, VT_MARK_TEXT);
                if (ec >= count) continue;
                cell.cp = glyphs[ec];
                style |= m->value ? VT_ATTR_BOLD : VT_ATTR_HIDDEN;
                break;
            }
            case EL_DETAILS: {
                char line[VT_MARK_TEXT + 8];
                snprintf(line, sizeof(line), "%c %s",
                         m->value ? 'v' : '>', m->text);
                int count = decode_utf8(line, glyphs, VT_MARK_TEXT);
                if (ec >= count) continue;
                cell.cp = glyphs[ec];
                style |= VT_ATTR_BOLD;
                break;
            }
            case EL_CHECKBOX: {
                char line[VT_MARK_TEXT];
                size_t n = 0;
                line[0] = '\0';
                local_style.mask &= (uint8_t)~VT_STYLE_BG;
                effective = &local_style;
                buf_add(line, &n, sizeof(line), m->value ? "[x] " : "[ ] ");
                buf_add(line, &n, sizeof(line), m->text);
                int count = decode_utf8(line, glyphs, VT_MARK_TEXT);
                if (ec >= count) continue;
                cell.cp = glyphs[ec];
                style |= VT_ATTR_BOLD;
                if (m->value && ec < 4) { focus_from = 0; focus_to = 4; }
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
                if (ec >= count) continue;
                cell.cp = glyphs[ec];
                style |= VT_ATTR_BOLD;
                break;
            }
            case EL_TABS: {
                char line[VT_MARK_TEXT];
                size_t n = 0;
                line[0] = '\0';
                char field[VT_MARK_TEXT];
                for (int pi = 0; pipe_field(m->text, pi, field, sizeof(field)); pi++) {
                    if (pi > 0) {
                        buf_ch(line, &n, sizeof(line), ' ');
                        buf_ch(line, &n, sizeof(line), '|');
                        buf_ch(line, &n, sizeof(line), ' ');
                    }
                    int begin = decode_utf8(line, NULL, 0);
                    buf_add(line, &n, sizeof(line), pi == m->value ? "[" : " ");
                    buf_add(line, &n, sizeof(line), field);
                    buf_add(line, &n, sizeof(line), pi == m->value ? "]" : " ");
                    if (pi == m->value) {
                        focus_from = begin;
                        focus_to = decode_utf8(line, NULL, 0);
                    }
                }
                buf_ch(line, &n, sizeof(line), ' ');
                if (pipe_field(m->body, m->value, field, sizeof(field)))
                    buf_add(line, &n, sizeof(line), field);
                local_style.mask &= (uint8_t)~VT_STYLE_BG;
                effective = &local_style;
                int count = decode_utf8(line, glyphs, VT_MARK_TEXT);
                if (ec >= count) continue;
                cell.cp = glyphs[ec];
                style |= VT_ATTR_BOLD;
                break;
            }
            case EL_TABLE: {
                char line[VT_MARK_TEXT];
                size_t n = 0;
                buf_add(line, &n, sizeof(line), m->text);
                if (m->max > 0 || strchr(m->body, '~') != NULL) {
                    // Tabla multilínea: las filas son texto VT bajo la cabecera.
                    buf_add(line, &n, sizeof(line), "  v");
                } else {
                    buf_add(line, &n, sizeof(line), "  ");
                    const char* part = m->body;
                    for (int trow = 0; part != NULL && *part != '\0'; trow++) {
                        const char* semi = strchr(part, ';');
                        const char* tilde = strchr(part, '~');
                        const char* end = semi == NULL ? tilde
                            : (tilde == NULL || semi < tilde ? semi : tilde);
                        size_t len = end != NULL ? (size_t)(end - part) : strlen(part);
                        int begin = decode_utf8(line, NULL, 0);
                        buf_add(line, &n, sizeof(line), trow == m->value ? "> " : "  ");
                        for (size_t k = 0; k < len; k++)
                            buf_ch(line, &n, sizeof(line), part[k]);
                        buf_add(line, &n, sizeof(line), "  ");
                        if (trow == m->value) {
                            focus_from = begin;
                            focus_to = decode_utf8(line, NULL, 0);
                        }
                        part = end != NULL ? end + 1 : NULL;
                    }
                }
                local_style.mask &= (uint8_t)~VT_STYLE_BG;
                effective = &local_style;
                int count = decode_utf8(line, glyphs, VT_MARK_TEXT);
                if (ec >= count) continue;
                cell.cp = glyphs[ec];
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
                if (ec >= count) continue;
                cell.cp = glyphs[ec];
                style |= VT_ATTR_BOLD;
                break;
            }
            case EL_SPARKLINE: {
                static const char* levels[8] = {
                    "\xe2\x96\x81", "\xe2\x96\x82", "\xe2\x96\x83", "\xe2\x96\x84",
                    "\xe2\x96\x85", "\xe2\x96\x86", "\xe2\x96\x87", "\xe2\x96\x88",
                };
                int values[VT_SPARK_MAX];
                int count = sparkline_read(m->body, values, VT_SPARK_MAX);
                char line[VT_MARK_TEXT];
                size_t n = 0;
                if (m->text[0]) {
                    buf_add(line, &n, sizeof(line), m->text);
                    if (count > 0) buf_ch(line, &n, sizeof(line), ' ');
                }
                for (int k = 0; k < count; k++)
                    buf_add(line, &n, sizeof(line),
                            levels[sparkline_level(values[k], m->max)]);
                if (count > 0) {
                    buf_ch(line, &n, sizeof(line), ' ');
                    char suffix[32];
                    sparkline_suffix(m, suffix, sizeof(suffix));
                    buf_add(line, &n, sizeof(line), suffix);
                }
                int count_glyphs = decode_utf8(line, glyphs, VT_MARK_TEXT);
                if (ec >= count_glyphs) continue;
                cell.cp = glyphs[ec];
                style |= VT_ATTR_BOLD;
                break;
            }
            case EL_MENU: {
                char line[VT_MARK_TEXT];
                size_t n = 0;
                char item[VT_MARK_TEXT];
                char act[VT_MARK_TEXT];
                buf_add(line, &n, sizeof(line), "[ ");
                buf_add(line, &n, sizeof(line), m->text);
                if (menu_item(m, m->value, item, sizeof(item), act, sizeof(act)) &&
                    item[0] != '\0') {
                    buf_add(line, &n, sizeof(line), ": ");
                    buf_add(line, &n, sizeof(line), item);
                }
                buf_add(line, &n, sizeof(line), " \xe2\x96\xbe ]");
                int count = decode_utf8(line, glyphs, VT_MARK_TEXT);
                if (ec >= count) continue;
                cell.cp = glyphs[ec];
                style |= VT_ATTR_BOLD;
                break;
            }
            case EL_LIST: {
                // Solo la cabecera: las filas son texto VT insertado debajo.
                char line[VT_MARK_TEXT];
                size_t n = 0;
                char item[VT_MARK_TEXT];
                buf_add(line, &n, sizeof(line), "\xe2\x96\xa4 ");
                buf_add(line, &n, sizeof(line), m->text);
                if (list_item_count(m) > 0) {
                    list_part(m, m->value, item, sizeof(item));
                    buf_add(line, &n, sizeof(line), ": ");
                    buf_add(line, &n, sizeof(line), item);
                }
                int count = decode_utf8(line, glyphs, VT_MARK_TEXT);
                if (ec >= count) continue;
                cell.cp = glyphs[ec];
                style |= VT_ATTR_BOLD;
                break;
            }
            case EL_TEXT:
                if (ec >= m->len) continue;
                cell.cp = m->codepoints[ec];
                break;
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
        style_cell(effective, &cell, style);
        if (focus_to > focus_from && ec >= focus_from && ec < focus_to &&
            (m->style.mask & VT_STYLE_BG)) {
            // Highlight the active tab / selected row / checked marker.
            memcpy(cell.bg, m->style.bg, 3);
            cell.bg_color = VT_COLOR_SET_RGB;
            if (m->style.mask & VT_STYLE_FG) memcpy(cell.fg, m->style.fg, 3);
            else { cell.fg[0] = cell.fg[1] = cell.fg[2] = 15; }
            cell.fg_color = VT_COLOR_SET_RGB;
            cell.attr &= (uint16_t)~(VT_ATTR_DEF_FG | VT_ATTR_DEF_BG);
        }
        focus_style(vt, m, &cell);
    }
    }
    }
    if (has_image) {
        for (int w = words - 1; w >= 0; w--) {
        uint64_t mask = image_words[w];
        while (mask != 0) {
            int bit = 63 - __builtin_clzll(mask);
            mask &= ~((uint64_t)1 << bit);
            int i = w * 64 + bit;
            if (i >= vt->marks_cap) continue;
            VtMark* m = &vt->marks[i];
            int gx = vt_image_cells_x(m), gy = vt_image_cells_y(m);
            int lr = r - m->row;
            int lc = c - m->x;
            if (gx <= 0 || gy <= 0 || lr < 0 || lr >= gy || lc < 0 || lc >= gx)
                continue;
            int px = lc;
            int py = lr * 2, py_bottom = py + 1;
            if (m->image_cols > 0 || m->image_rows > 0) {
                // VideoView decodifica con más píxeles que celdas: el
                // respaldo unicode muestrea hacia abajo.
                px = lc * m->image_w / gx;
                py = (lr * 2) * m->image_h / (gy * 2);
                py_bottom = (lr * 2 + 1) * m->image_h / (gy * 2);
            }
            if (px >= m->image_w) px = m->image_w - 1;
            if (py >= m->image_h) py = m->image_h - 1;
            const uint8_t* top = m->image_pixels +
                                 ((size_t)py * (size_t)m->image_w + (size_t)px) * 3;
            cell.cp = 0x2580;  // ▀: píxel superior en fg, inferior en bg
            cell.combining = 0;
            cell.attr = 0;
            memcpy(cell.fg, top, 3);
            if (py_bottom < m->image_h) {
                const uint8_t* bottom = m->image_pixels +
                    ((size_t)py_bottom * (size_t)m->image_w + (size_t)px) * 3;
                memcpy(cell.bg, bottom, 3);
            } else {
                memcpy(cell.bg, top, 3);
            }
            cell.fg_color = VT_COLOR_SET_RGB;
            cell.bg_color = VT_COLOR_SET_RGB;
            return cell;
        }
        }
    }
    if (vt->modal_h > 0) cell.attr |= VT_ATTR_FAINT;  // backdrop atenuado
    return cell;
}

static bool cell_equal(const VtCell* a, const VtCell* b) {
    return a->cp == b->cp && a->combining == b->combining && a->attr == b->attr &&
           a->fg_color == b->fg_color && a->bg_color == b->bg_color &&
           memcmp(a->fg, b->fg, 3) == 0 && memcmp(a->bg, b->bg, 3) == 0;
}

static void append_cursor(char** buf, size_t* len, size_t* cap, int row, int col) {
    char tmp[32];
    int n = snprintf(tmp, sizeof(tmp), "\x1b[%d;%dH", row + 1, col + 1);
    if (n > 0) append(buf, len, cap, tmp, (size_t)n);
}

// Emits only cells that changed since the previous frame. This keeps a moving
// <mark> to a handful of bytes per tick instead of redrawing the whole screen.
const char* vt_render(Vt* vt) {
    char* buf = vt->render_buf;
    size_t len = 0, cap = vt->render_cap;
    bool full = !vt->shadow_valid || vt->force_redraw;
    build_modal(vt);
    build_toast(vt);

    if (full) {
        append(&buf, &len, &cap, "\x1b[2J", 4);
        vt->force_redraw = false;
        // El host borra también sus imágenes al limpiar la pantalla.
        vt->graphics_reset = true;
    }

    // Precompute rows that can be overlaid, so the hot per-cell loop never
    // scans the mark table when no mark is on that row. Las imágenes ocupan
    // varias filas y se dibujan después de los elementos de una línea.
    int words = vt->marks_cap > 0 ? (vt->marks_cap + 63) / 64 : 1;
    size_t mask_cells = (size_t)vt->rows * (size_t)words;
    uint64_t* mark_mask = calloc(mask_cells, sizeof(uint64_t));
    uint64_t* image_mask = calloc(mask_cells, sizeof(uint64_t));
    if (mark_mask == NULL || image_mask == NULL) {
        free(mark_mask);
        free(image_mask);
        vt->dirty = false;
        return "";
    }
    for (int i = 0; i < vt->marks_cap; i++) {
        VtMark* m = &vt->marks[i];
        if (!m->active || !group_visible(vt, m)) continue;
        int top = mark_visible_top(vt, m);
        m->row = top;
        int w = i / 64, bit = i % 64;
        if (m->kind == EL_IMAGE) {
            VtGeom g = vt_element_geometry(vt, m);
            if (!g.visible) continue;
            int end = g.top + g.rows;
            if (end > vt->rows) end = vt->rows;
            for (int r = g.top; r < end; r++)
                image_mask[(size_t)r * (size_t)words + (size_t)w] |=
                    (uint64_t)1 << bit;
            continue;
        }
        if (top < 0 || top >= vt->rows) continue;
        mark_mask[(size_t)top * (size_t)words + (size_t)w] |= (uint64_t)1 << bit;
    }

    bool wrote_cells = false;
    bool in_run = false;
    int run_row = 0, prev_col = -1;
    bool style_set = false;
    uint16_t last_attr = 0;
    uint32_t last_fg_color = VT_COLOR_DEFAULT, last_bg_color = VT_COLOR_DEFAULT;
    uint8_t last_fg[3] = {0}, last_bg[3] = {0};

    for (int r = 0; r < vt->rows; r++) {
        if (!full && !vt->dirty_rows[r]) continue;
        vt->dirty_rows[r] = false;
        for (int c = 0; c < vt->cols; c++) {
            VtCell cell = rendered_cell(vt, r, c,
                                        &mark_mask[(size_t)r * (size_t)words],
                                        &image_mask[(size_t)r * (size_t)words],
                                        words);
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
                cell.fg_color != last_fg_color || cell.bg_color != last_bg_color ||
                memcmp(cell.fg, last_fg, 3) != 0 || memcmp(cell.bg, last_bg, 3) != 0) {
                emit_sgr(&buf, &len, &cap, cell.attr,
                         cell.fg_color, cell.fg, cell.bg_color, cell.bg,
                         vt->theme);
                style_set = true;
                last_attr = cell.attr;
                last_fg_color = cell.fg_color;
                last_bg_color = cell.bg_color;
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

    free(mark_mask);
    free(image_mask);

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
        if (buf == NULL) return "";
        cap = 1;
    }
    buf[len] = '\0';
    vt->render_buf = buf;
    vt->render_len = len;
    vt->render_cap = cap;
    return buf;
}

static void json_str(char** buf, size_t* len, size_t* cap, const char* s) {
    append(buf, len, cap, "\"", 1);
    for (const unsigned char* p = (const unsigned char*)s; *p != '\0'; p++) {
        if (*p == '"' || *p == '\\') {
            char esc[2] = {'\\', (char)*p};
            append(buf, len, cap, esc, 2);
        } else if (*p == '\n') append(buf, len, cap, "\\n", 2);
        else if (*p == '\r') append(buf, len, cap, "\\r", 2);
        else if (*p == '\t') append(buf, len, cap, "\\t", 2);
        else if (*p < 0x20) {
            char tmp[7];
            int n = snprintf(tmp, sizeof(tmp), "\\u%04x", (unsigned)*p);
            if (n > 0) append(buf, len, cap, tmp, (size_t)n);
        } else {
            append(buf, len, cap, (const char*)p, 1);
        }
    }
    append(buf, len, cap, "\"", 1);
}

static const char* kind_name(int kind) {
    switch (kind) {
        case EL_MARK: return "mark";
        case EL_HR: return "hr";
        case EL_LINK: return "link";
        case EL_PROGRESS: return "progress";
        case EL_BUTTON: return "button";
        case EL_DETAILS: return "details";
        case EL_INPUT: return "input";
        case EL_DIALOG: return "dialog";
        case EL_CHECKBOX: return "checkbox";
        case EL_SELECT: return "select";
        case EL_TABS: return "tabs";
        case EL_TOAST: return "toast";
        case EL_TABLE: return "table";
        case EL_SLIDER: return "slider";
        case EL_RADIO: return "radio";
        case EL_BADGE: return "badge";
        case EL_METER: return "meter";
        case EL_EDIT: return "edit";
        case EL_SPARKLINE: return "sparkline";
        case EL_TEXT: return "text";
        case EL_IMAGE: return "image";
        case EL_SPINNER: return "spinner";
        case EL_MENU: return "menu";
        case EL_LIST: return "list";
        default: return "none";
    }
}

char* vt_dump_json(Vt* vt) {
    char* buf = NULL;
    size_t len = 0, cap = 0;
    build_modal(vt);
    build_toast(vt);
    append(&buf, &len, &cap, "{", 1);
    char tmp[512];
    int n = snprintf(tmp, sizeof(tmp),
                     "\"rows\":%d,\"cols\":%d,\"cursor\":{\"x\":%d,\"y\":%d,\"visible\":%s},"
                     "\"view\":%d,\"active_group\":%d,\"theme\":%d,\"modal_active\":%s,\"edit_id\":%d,",
                     vt->rows, vt->cols, vt->cx, vt->cy, vt->cursor_visible ? "true" : "false",
                     vt->view, vt->active_group, vt->theme, vt->modal_active ? "true" : "false", vt->edit_id);
    if (n > 0) append(&buf, &len, &cap, tmp, (size_t)n);

    int vpos = 0, vframes = 0;
    if (vt->video_count > 0 &&
        vt->video_index >= 0 && vt->video_index < vt->video_count) {
        vpos = vt->videos[vt->video_index].pos;
        vframes = vt->videos[vt->video_index].frames;
    }
    n = snprintf(tmp, sizeof(tmp),
                 "\"video\":{\"count\":%d,\"index\":%d,\"paused\":%s,"
                 "\"pos\":%d,\"frames\":%d,\"stage\":%d,\"bar\":%d,"
                 "\"status\":%d},",
                 vt->video_count, vt->video_index,
                 vt->video_paused ? "true" : "false", vpos, vframes,
                 vt->video_stage, vt->video_bar, vt->video_status);
    if (n > 0) append(&buf, &len, &cap, tmp, (size_t)n);

    append(&buf, &len, &cap, "\"elements\":[", 12);
    bool first = true;
    for (int i = 0; i < vt->marks_cap; i++) {
        VtMark* m = &vt->marks[i];
        if (!m->active) continue;
        if (!first) append(&buf, &len, &cap, ",", 1);
        first = false;
        int row = -1;
        for (int r = 0; r < vt->rows; r++) {
            if (line_id_at(vt, r) == m->line_id) { row = r; break; }
        }
        n = snprintf(tmp, sizeof(tmp),
                     "{\"index\":%d,\"kind\":\"%s\",\"id\":%d,\"row\":%d,"
                     "\"line_id\":%d,\"x\":%d,\"value\":%d,\"max\":%d,\"group\":%d,"
                     "\"image_w\":%d,\"image_h\":%d,",
                     i, kind_name(m->kind), m->id, row, m->line_id, m->x,
                     m->value, m->max, m->group, m->image_w, m->image_h);
        if (n > 0) append(&buf, &len, &cap, tmp, (size_t)n);
        append(&buf, &len, &cap, "\"text\":", 7); json_str(&buf, &len, &cap, m->text);
        append(&buf, &len, &cap, ",\"body\":", 8); json_str(&buf, &len, &cap, m->body);
        append(&buf, &len, &cap, ",\"action\":", 10); json_str(&buf, &len, &cap, m->action);
        if (vt->diag_geometry) {
            VtGeom g = vt_element_geometry(vt, m);
            n = snprintf(tmp, sizeof(tmp),
                         ",\"geometry\":{\"visible\":%s,\"anchor\":%d,"
                         "\"top\":%d,\"left\":%d,\"cols\":%d,\"rows\":%d,"
                         "\"full_cols\":%d,\"full_rows\":%d,"
                         "\"actual_height\":%d,\"src_x\":%d,\"src_y\":%d,"
                         "\"src_w\":%d,\"src_h\":%d,"
                         "\"clipped_top\":%s,\"clipped_left\":%s,"
                         "\"clipped_right\":%s,\"clipped_bottom\":%s,"
                         "\"cursor_x\":%d,\"cursor_y\":%d}",
                         g.visible ? "true" : "false",
                         g.anchor == INT_MIN ? -9999 : g.anchor,
                         g.top, g.left, g.cols, g.rows,
                         g.full_cols, g.full_rows, g.rows,
                         g.src_x, g.src_y, g.src_w, g.src_h,
                         g.clipped_top ? "true" : "false",
                         g.clipped_left ? "true" : "false",
                         g.clipped_right ? "true" : "false",
                         g.clipped_bottom ? "true" : "false",
                         vt->cx, vt->cy);
            if (n > 0) append(&buf, &len, &cap, tmp, (size_t)n);
        }
        append(&buf, &len, &cap, "}", 1);
    }
    append(&buf, &len, &cap, "],\"rows_data\":[", 15);

    int words = vt->marks_cap > 0 ? (vt->marks_cap + 63) / 64 : 1;
    size_t mask_cells = (size_t)vt->rows * (size_t)words;
    uint64_t* mark_mask = calloc(mask_cells, sizeof(uint64_t));
    uint64_t* image_mask = calloc(mask_cells, sizeof(uint64_t));
    if (mark_mask == NULL || image_mask == NULL) {
        free(mark_mask);
        free(image_mask);
        free(buf);
        return NULL;
    }
    for (int i = 0; i < vt->marks_cap; i++) {
        VtMark* m = &vt->marks[i];
        if (!m->active || !group_visible(vt, m)) continue;
        int top = mark_visible_top(vt, m);
        m->row = top;
        int w = i / 64, bit = i % 64;
        if (m->kind == EL_IMAGE) {
            VtGeom g = vt_element_geometry(vt, m);
            if (!g.visible) continue;
            int end = g.top + g.rows;
            if (end > vt->rows) end = vt->rows;
            for (int r = g.top; r < end; r++)
                image_mask[(size_t)r * (size_t)words + (size_t)w] |=
                    (uint64_t)1 << bit;
            continue;
        }
        if (top < 0 || top >= vt->rows) continue;
        mark_mask[(size_t)top * (size_t)words + (size_t)w] |= (uint64_t)1 << bit;
    }
    for (int r = 0; r < vt->rows; r++) {
        if (r > 0) append(&buf, &len, &cap, ",", 1);
        append(&buf, &len, &cap, "{\"text\":", 8);
        char line[VT_MAX_COLS * 4 + 1];
        size_t p = 0;
        VtCell rcells[VT_MAX_COLS];
        for (int c = 0; c < vt->cols; c++) {
            VtCell cell = rendered_cell(vt, r, c,
                                        &mark_mask[(size_t)r * (size_t)words],
                                        &image_mask[(size_t)r * (size_t)words],
                                        words);
            rcells[c] = cell;
            uint32_t cp = cell.cp ? cell.cp : ' ';
            if (cp < 0x80) line[p++] = (char)cp;
            else if (cp < 0x800) { line[p++] = (char)(0xC0 | (cp >> 6)); line[p++] = (char)(0x80 | (cp & 0x3F)); }
            else if (cp < 0x10000) { line[p++] = (char)(0xE0 | (cp >> 12)); line[p++] = (char)(0x80 | ((cp >> 6) & 0x3F)); line[p++] = (char)(0x80 | (cp & 0x3F)); }
            else { line[p++] = (char)(0xF0 | (cp >> 18)); line[p++] = (char)(0x80 | ((cp >> 12) & 0x3F)); line[p++] = (char)(0x80 | ((cp >> 6) & 0x3F)); line[p++] = (char)(0x80 | (cp & 0x3F)); }
        }
        while (p > 0 && line[p - 1] == ' ') p--;
        line[p] = '\0';
        json_str(&buf, &len, &cap, line);
        append(&buf, &len, &cap, ",\"cells\":[", 10);
        for (int c = 0; c < vt->cols; c++) {
            if (c > 0) append(&buf, &len, &cap, ",", 1);
            VtCell *cell = &rcells[c];
            n = snprintf(tmp, sizeof(tmp),
                         "{\"cp\":%u,\"fg\":[%u,%u,%u],\"bg\":[%u,%u,%u],\"attr\":%u}",
                         (unsigned)cell->cp,
                         (unsigned)cell->fg[0], (unsigned)cell->fg[1], (unsigned)cell->fg[2],
                         (unsigned)cell->bg[0], (unsigned)cell->bg[1], (unsigned)cell->bg[2],
                         (unsigned)cell->attr);
            if (n > 0) append(&buf, &len, &cap, tmp, (size_t)n);
        }
        append(&buf, &len, &cap, "]}", 2);
    }
    append(&buf, &len, &cap, "]}", 2);
    free(mark_mask);
    free(image_mask);
    if (buf == NULL) {
        char* empty = malloc(3);
        if (empty == NULL) return NULL;
        memcpy(empty, "{}", 3);
        return empty;
    }
    buf[len] = '\0';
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
    return index >= 0 && index < vt->marks_cap && vt->marks[index].active;
}
int vt_mark_row(const Vt* vt, int index) {
    return index >= 0 && index < vt->marks_cap ? vt->marks[index].row : -1;
}
const char* vt_title(const Vt* vt) { return vt->title; }
bool vt_bracketed_paste(const Vt* vt) { return vt->bracketed_paste; }