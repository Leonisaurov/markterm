// Protocolo de imágenes de kitty: RGB crudo en base64, transmitido por id y
// colocado en celdas. El host dibuja la imagen encima de los medios bloques,
// que quedan como respaldo para terminales sin soporte.
#include "vt.h"
#include "vt_internal.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GRAPHICS_CHUNK 4096  /* máximo de base64 por secuencia APC */

static const char b64_table[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static size_t b64_encode(const unsigned char* src, size_t len, char* out) {
    size_t i = 0;
    size_t o = 0;
    while (i + 3 <= len) {
        uint32_t v = ((uint32_t)src[i] << 16) |
                     ((uint32_t)src[i + 1] << 8) | (uint32_t)src[i + 2];
        out[o++] = b64_table[(size_t)((v >> 18) & 63u)];
        out[o++] = b64_table[(size_t)((v >> 12) & 63u)];
        out[o++] = b64_table[(size_t)((v >> 6) & 63u)];
        out[o++] = b64_table[(size_t)(v & 63u)];
        i += 3;
    }
    if (i < len) {
        uint32_t v = (uint32_t)src[i] << 16;
        if (i + 1 < len) v |= (uint32_t)src[i + 1] << 8;
        out[o++] = b64_table[(size_t)((v >> 18) & 63u)];
        out[o++] = b64_table[(size_t)((v >> 12) & 63u)];
        out[o++] = i + 1 < len ? b64_table[(size_t)((v >> 6) & 63u)] : '=';
        out[o++] = '=';
    }
    return o;
}

static void send_delete_image(unsigned int id, VtGraphicsSink sink, void* ctx) {
    char cmd[96];
    int n = snprintf(cmd, sizeof(cmd), "\x1b_Ga=d,d=i,i=%u,q=2\x1b\\", id);
    if (n > 0) sink(cmd, (size_t)n, ctx);
}

// Reserva el buffer de salida del protocolo. Un frame de vídeo son decenas
// de APC; reunirlas evita cientos de write() por frame. El buffer se reutiliza
// entre frames: uno nuevo de ~350 KB por frame provoca page faults y cuesta
// más que las propias escrituras.
static bool graphics_reserve(Vt* vt, size_t need) {
    if (vt->graphics_buf != NULL && vt->graphics_cap >= need) return true;
    size_t cap = need < 4096 ? 4096 : need;
    char* buf = realloc(vt->graphics_buf, cap);
    if (buf == NULL) return false;
    vt->graphics_buf = buf;
    vt->graphics_cap = cap;
    return true;
}

// Transmite la imagen completa. Cada trozo debe empezar en un límite de 4
// caracteres del MISMO flujo base64 (kitty concatena lo decodificado). Como
// GRAPHICS_CHUNK es múltiplo de 4, cada trozo equivale a 3/4 de su tamaño en
// bytes: se codifica directamente en su hueco, sin buffer intermedio.
static void send_image(Vt* vt, const VtMark* m, unsigned int id,
                       VtGraphicsSink sink, void* ctx) {
    size_t total = (size_t)m->image_w * (size_t)m->image_h * 3;
    if (total == 0) return;
    size_t enc_len = (total + 2) / 3 * 4;
    size_t chunks = (enc_len + GRAPHICS_CHUNK - 1) / (size_t)GRAPHICS_CHUNK;
    size_t need = enc_len + (chunks + 1) * 128 + 2;
    if (!graphics_reserve(vt, need)) return;
    char* out = vt->graphics_buf;

    size_t o = 0;
    size_t off_chars = 0, off_bytes = 0;
    bool first = true;
    while (off_chars < enc_len) {
        size_t chars = enc_len - off_chars;
        if (chars > GRAPHICS_CHUNK) chars = (size_t)GRAPHICS_CHUNK;
        size_t bytes = chars / 4 * 3;
        if (bytes > total - off_bytes) bytes = total - off_bytes;
        bool more = off_chars + chars < enc_len;

        if (first) {
            // Sin trozos posteriores no hace falta la clave m.
            int h = snprintf(out + o, need - o,
                             "\x1b_Ga=t,f=24,s=%d,v=%d,i=%u,q=2%s;",
                             m->image_w, m->image_h, id, more ? ",m=1" : "");
            if (h <= 0 || (size_t)h >= need - o) return;
            o += (size_t)h;
        } else {
            // Cada trozo es una secuencia APC independiente: sin el prefijo
            // ESC _ G el base64 se escribiría como texto en la pantalla, justo
            // donde está el cursor. Los frames de vídeo pasan de un trozo, así
            // que este caso es el habitual en VideoView.
            memcpy(out + o, "\x1b_G", 3);
            o += 3;
            memcpy(out + o, more ? "m=1;" : "m=0;", 4);
            o += 4;
        }
        o += b64_encode(m->image_pixels + off_bytes, bytes, out + o);
        memcpy(out + o, "\x1b\\", 2);
        o += 2;

        first = false;
        off_chars += chars;
        off_bytes += bytes;
    }
    sink(out, o, ctx);
}

// Coloca (o recoloca) la imagen ya transmitida. Reenviar el mismo par i,p
// reemplaza la colocación sin parpadeo. C=1 evita que kitty mueva el cursor
// tras colocar: si lo moviera fuera de la pantalla haría scroll del host y
// markterm perdería la correspondencia entre sus filas y las del terminal.
// Cuando la imagen no cabe entera se recorta con el rectángulo fuente x/y/w/h
// en vez de dejar que el terminal la desplace.
static void send_placement(unsigned int id, unsigned int pid, int row, int col,
                           int cols, int rows, int src_x, int src_y,
                           int src_w, int src_h,
                           VtGraphicsSink sink, void* ctx) {
    char cmd[256];
    int n;
    if (src_w > 0 && src_h > 0)
        n = snprintf(cmd, sizeof(cmd),
                     "\0337\033[%d;%dH\x1b_Ga=p,i=%u,p=%u,c=%d,r=%d,z=1,q=2,"
                     "C=1,x=%d,y=%d,w=%d,h=%d\x1b\\\0338",
                     row + 1, col + 1, id, pid, cols, rows,
                     src_x, src_y, src_w, src_h);
    else
        n = snprintf(cmd, sizeof(cmd),
                     "\0337\033[%d;%dH\x1b_Ga=p,i=%u,p=%u,c=%d,r=%d,z=1,q=2,"
                     "C=1\x1b\\\0338",
                     row + 1, col + 1, id, pid, cols, rows);
    if (n > 0) sink(cmd, (size_t)n, ctx);
}

void vt_graphics_clear(Vt* vt, VtGraphicsSink sink, void* ctx) {
    if (sink != NULL && vt->graphics_mode == VT_GRAPHICS_KITTY) {
        for (int i = 0; i < VT_MAX_MARKS; i++) {
            if (vt->image_slots[i].image_id != 0)
                send_delete_image(vt->image_slots[i].image_id, sink, ctx);
        }
    }
    memset(vt->image_slots, 0, sizeof(vt->image_slots));
}

void vt_graphics_emit(Vt* vt, VtGraphicsSink sink, void* ctx) {
    if (sink == NULL || vt->graphics_mode != VT_GRAPHICS_KITTY) return;
    if (vt->graphics_reset) {
        // CSI 2J también borra las imágenes del host: hay que retransmitirlas.
        memset(vt->image_slots, 0, sizeof(vt->image_slots));
        vt->graphics_reset = false;
    }

    for (int i = 0; i < VT_MAX_MARKS; i++) {
        VtMark* m = &vt->marks[i];
        VtImageSlot* s = &vt->image_slots[i];

        bool present = m->active && m->image_pixels != NULL &&
                       m->image_w > 0 && m->image_h > 0 &&
                       group_visible(vt, m);
        int top = INT_MIN;
        if (present) {
            top = mark_visible_top(vt, m);
            if (top == INT_MIN || m->x < 0 || m->x >= vt->cols)
                present = false;
        }

        if (!present) {
            if (s->image_id != 0) {
                send_delete_image(s->image_id, sink, ctx);
                memset(s, 0, sizeof(*s));
            }
            continue;
        }

        int full_cols = vt_image_cells_x(m);
        int full_rows = vt_image_cells_y(m);
        // Recorte vertical: si el ancla ya salió por arriba (quedó en el
        // historial) se muestra solo la parte inferior que sigue en pantalla.
        int hidden_top = top < 0 ? -top : 0;
        int vis_top = top < 0 ? 0 : top;
        int rows = full_rows - hidden_top;
        if (vis_top >= vt->rows) rows = 0;
        if (vis_top + rows > vt->rows) rows = vt->rows - vis_top;
        int cols = full_cols;
        if (m->x + cols > vt->cols) cols = vt->cols - m->x;
        if (rows <= 0 || cols <= 0) {
            if (s->image_id != 0) {
                send_delete_image(s->image_id, sink, ctx);
                memset(s, 0, sizeof(*s));
            }
            continue;
        }
        int src_x = 0, src_y = 0, src_w = 0, src_h = 0;
        if (cols != full_cols || rows != full_rows || hidden_top != 0) {
            // Píxeles que corresponden a cada celda, para recortar la fuente
            // sin deformar la parte visible de la imagen.
            int sx = m->image_cols > 0 ? m->image_w / m->image_cols : 1;
            int sy = m->image_rows > 0 ? m->image_h / m->image_rows : 2;
            if (sx < 1) sx = 1;
            if (sy < 1) sy = 1;
            src_y = hidden_top * sy;
            if (src_y > m->image_h) src_y = m->image_h;
            src_w = cols * sx;
            src_h = rows * sy;
            if (src_w > m->image_w) src_w = m->image_w;
            if (src_h > m->image_h - src_y) src_h = m->image_h - src_y;
        }

        if (m->image_serial != s->serial) {
            // Reutilizar el id de este slot: retransmitir con el mismo id
            // reemplaza la imagen y sus colocaciones de forma atómica, sin
            // el hueco de un borrado y un id nuevo en cada frame.
            unsigned int id = s->image_id;
            if (id == 0) {
                id = vt->graphics_next_id++;
                if (id == 0) id = vt->graphics_next_id++;
                s->image_id = id;
                s->placement_id = id;
            }
            s->serial = m->image_serial;
            send_image(vt, m, id, sink, ctx);
            s->placed = false;  // la retransmisión descarta la colocación
        }

        if (!s->placed || s->row != vis_top || s->col != m->x ||
            s->cols != cols || s->rows != rows ||
            s->src_x != src_x || s->src_y != src_y) {
            send_placement(s->image_id, s->placement_id, vis_top, m->x,
                           cols, rows, src_x, src_y, src_w, src_h, sink, ctx);
            s->row = vis_top;
            s->col = m->x;
            s->cols = cols;
            s->rows = rows;
            s->src_x = src_x;
            s->src_y = src_y;
            s->placed = true;
        }
    }
}

int vt_graphics_detect(void) {
    const char* mode = getenv("MARKTERM_GRAPHICS");
    if (mode != NULL) {
        if (strcmp(mode, "off") == 0 || strcmp(mode, "0") == 0 ||
            strcmp(mode, "none") == 0)
            return VT_GRAPHICS_OFF;
        if (strcmp(mode, "kitty") == 0) return VT_GRAPHICS_KITTY;
        // "auto" (o cualquier otro valor) sigue con la detección normal.
    }

    // tmux/screen necesitan passthrough explícito; sin él las APC se pierden.
    const char* tmux = getenv("TMUX");
    if (tmux != NULL && tmux[0] != '\0') return VT_GRAPHICS_OFF;

    const char* term = getenv("TERM");
    if (term != NULL) {
        if (strstr(term, "kitty") != NULL) return VT_GRAPHICS_KITTY;
        if (strncmp(term, "screen", 6) == 0) return VT_GRAPHICS_OFF;
    }
    if (getenv("KITTY_WINDOW_ID") != NULL) return VT_GRAPHICS_KITTY;

    // WezTerm habla el protocolo pero perfora la imagen al reescribir celdas;
    // solo se activa ahí con MARKTERM_GRAPHICS=kitty.
    const char* prog = getenv("TERM_PROGRAM");
    if (prog != NULL && strcmp(prog, "ghostty") == 0) return VT_GRAPHICS_KITTY;
    return VT_GRAPHICS_OFF;
}
