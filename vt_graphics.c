// Protocolo de imágenes de kitty: RGB crudo en base64, transmitido por id y
// colocado en celdas. El host dibuja la imagen encima de los medios bloques,
// que quedan como respaldo para terminales sin soporte.
#include "vt.h"
#include "vt_internal.h"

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

// Transmite la imagen completa. Cada trozo debe empezar en un límite de 4
// caracteres del MISMO flujo base64 (kitty concatena lo decodificado), por eso
// se codifica entero antes de trocear.
static void send_image(const VtMark* m, unsigned int id,
                       VtGraphicsSink sink, void* ctx) {
    size_t total = (size_t)m->image_w * (size_t)m->image_h * 3;
    size_t cap = (total + 2) / 3 * 4;
    char* enc = malloc(cap);
    if (enc == NULL) return;
    size_t enc_len = b64_encode(m->image_pixels, total, enc);

    size_t off = 0;
    bool first = true;
    while (off < enc_len) {
        size_t n = enc_len - off;
        if (n > GRAPHICS_CHUNK) n = (size_t)GRAPHICS_CHUNK;
        bool more = off + n < enc_len;

        if (first) {
            char head[96];
            int h = snprintf(head, sizeof(head),
                             "\x1b_Ga=t,f=24,s=%d,v=%d,i=%u,q=2",
                             m->image_w, m->image_h, id);
            if (h > 0) sink(head, (size_t)h, ctx);
            // Sin trozos posteriores no hace falta la clave m.
            if (more) sink(",m=1", 4, ctx);
        } else {
            sink(more ? "m=1" : "m=0", 3, ctx);
        }
        sink(";", 1, ctx);
        sink(enc + off, n, ctx);
        sink("\x1b\\", 2, ctx);

        first = false;
        off += n;
    }
    free(enc);
}

// Coloca (o recoloca) la imagen ya transmitida. Reenviar el mismo par i,p
// reemplaza la colocación sin parpadeo.
static void send_placement(unsigned int id, unsigned int pid, int row, int col,
                           int cols, int rows, VtGraphicsSink sink, void* ctx) {
    char cmd[160];
    int n = snprintf(cmd, sizeof(cmd),
                     "\0337\033[%d;%dH\x1b_Ga=p,i=%u,p=%u,c=%d,r=%d,z=1,q=2\x1b\\"
                     "\0338",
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
        int top = -1;
        if (present) {
            for (int r = 0; r < vt->rows; r++) {
                if (line_id_at(vt, r) == m->line_id) { top = r; break; }
            }
            if (top < 0 || m->x < 0 || m->x >= vt->cols) present = false;
        }

        if (!present) {
            if (s->image_id != 0) {
                send_delete_image(s->image_id, sink, ctx);
                memset(s, 0, sizeof(*s));
            }
            continue;
        }

        int cols = m->image_w;
        int rows = (m->image_h + 1) / 2;

        if (m->image_serial != s->serial) {
            if (s->image_id != 0) {
                send_delete_image(s->image_id, sink, ctx);
                memset(s, 0, sizeof(*s));
            }
            unsigned int id = vt->graphics_next_id++;
            if (id == 0) id = vt->graphics_next_id++;
            s->image_id = id;
            s->placement_id = id;
            s->serial = m->image_serial;
            send_image(m, id, sink, ctx);
        }

        if (!s->placed || s->row != top || s->col != m->x ||
            s->cols != cols || s->rows != rows) {
            send_placement(s->image_id, s->placement_id, top, m->x, cols, rows,
                           sink, ctx);
            s->row = top;
            s->col = m->x;
            s->cols = cols;
            s->rows = rows;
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
