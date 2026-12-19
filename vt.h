#ifndef MARKTERM_VT_H
#define MARKTERM_VT_H

/* El sizeof(Vt) es enorme (~12 MB): los harnesses deben usarlo por valor
 * con cuidado o reservarlo en heap. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define VT_MAX_COLS 400
#define VT_MAX_ROWS 200
#define VT_SCROLLBACK 500
#define VT_MARK_TEXT 512
#define VT_SPARK_MAX 32
#define VT_LIST_MAX_ROWS 12
#define VT_MAX_MARKS 64  /* capacidad inicial (crece con vt_reserve_marks) */
#define VT_MAX_SPAWN_FDS 8
#define VT_PATH_MAX 512
#define VT_MAX_VIDEOS 4
#define VT_VIDEO_PREFIX_MAX 32
#define VT_IMAGE_MAX_BYTES (VT_MAX_COLS * VT_MAX_ROWS * 2 * 3)

#define VT_ATTR_BOLD    (1u << 0)
#define VT_ATTR_FAINT   (1u << 1)
#define VT_ATTR_ITALIC  (1u << 2)
#define VT_ATTR_UNDER   (1u << 3)
#define VT_ATTR_BLINK   (1u << 4)
#define VT_ATTR_REVERSE (1u << 5)
#define VT_ATTR_HIDDEN  (1u << 6)
#define VT_ATTR_STRIKE  (1u << 7)
#define VT_ATTR_WIDE    (1u << 8)
#define VT_ATTR_DEF_FG  (1u << 9)
#define VT_ATTR_DEF_BG  (1u << 10)

#define VT_MOUSE_1000 (1u << 0)
#define VT_MOUSE_1002 (1u << 1)
#define VT_MOUSE_1003 (1u << 2)
#define VT_MOUSE_1006 (1u << 3)

/* Style channels explicitly set on an element (or pending registration). */
#define VT_STYLE_FG   (1u << 0)
#define VT_STYLE_BG   (1u << 1)
#define VT_STYLE_ATTR (1u << 2)

#define VT_COLOR_DEFAULT ((uint16_t)0)
#define VT_COLOR_SET_RGB ((uint16_t)1)
/* Un color indexado conserva su índice (no se fija un RGB de paleta). El
 * renderer lo emite como SGR 30-37/90-97 o 38;5;n para que sea el anfitrión
 * quien aplique su propia paleta. El RGB guardado en la celda es solo una
 * instantánea para comparación/depuración. */
#define VT_COLOR_INDEX_FLAG 0x100u
#define VT_COLOR_MAKE_INDEX(i) ((uint16_t)(0x100u | ((uint32_t)((i) & 0xff))))
#define VT_COLOR_IS_INDEX(c) (((c) & VT_COLOR_INDEX_FLAG) != 0)
#define VT_COLOR_INDEX_OF(c) ((int)((c) & 0xffu))

typedef struct {
    uint8_t fg[3];
    uint8_t bg[3];
    uint32_t fg_color;
    uint32_t bg_color;
    uint16_t attr;
    uint8_t mask; /* VT_STYLE_FG / VT_STYLE_BG / VT_STYLE_ATTR */
} VtStyle;

/* Host graphics protocol used for <image>; 0 keeps the half-block fallback. */
#define VT_GRAPHICS_OFF   0
#define VT_GRAPHICS_KITTY 1

/* Estilos de <spinner>: el frame lo avanza vt_tick, no un proceso hijo. */
#define VT_SPINNER_BRAILLE 0
#define VT_SPINNER_LINE    1
#define VT_SPINNER_BLOCKS  2
#define VT_SPINNER_PULSE   3

typedef void (*VtGraphicsSink)(const char* data, size_t len, void* ctx);

typedef struct {
    unsigned int image_id;      /* id transmitido al host (0 = ninguno) */
    unsigned int placement_id;  /* id de colocación emparejado con image_id */
    unsigned int serial;        /* image_serial de la imagen transmitida */
    int row, col, cols, rows;   /* última colocación conocida */
    int src_x, src_y, src_w, src_h; /* recorte fuente de la última colocación */
    bool placed;
} VtImageSlot;

/* Un clip de VideoView: un archivo de vídeo que el motor decodifica con
 * ffmpeg y avanza desde vt_tick. frame_buf guarda el frame en curso. */
typedef struct {
    char path[VT_PATH_MAX];
    char name[VT_VIDEO_PREFIX_MAX];
    int fps;
    int cols, rows;         /* celdas que ocupa el stage en la rejilla */
    int width, height;      /* píxeles RGB decodificados para el stage */
    int frames;             /* total de frames; 0 = desconocido */
    int pos;                /* frame que se está mostrando */
    int decoder;            /* pid de ffmpeg (0 = ninguno) */
    int fd;                 /* pipe de frames RGB (-1 = ninguno) */
    size_t buf_len;         /* bytes recibidos del frame en curso */
    uint8_t* frame_buf;     /* owned; width * height * 3 */
    bool failed;            /* ffmpeg no arrancó o el archivo no se pudo leer */
    bool decoded_any;       /* ya se publicó al menos un frame */
} VtVideo;

typedef struct {
    uint32_t cp;
    uint32_t combining; /* optional combining codepoint drawn on this cell */
    uint16_t attr;
    uint16_t fg_color;
    uint16_t bg_color;
    uint8_t fg[3];
    uint8_t bg[3];
} VtCell;

typedef enum {
    EL_NONE = 0,
    EL_MARK,
    EL_HR,
    EL_LINK,
    EL_PROGRESS,
    EL_BUTTON,
    EL_DETAILS,
    EL_INPUT,
    EL_DIALOG,
    EL_CHECKBOX,
    EL_SELECT,
    EL_TABS,
    EL_TOAST,
    EL_TABLE,
    EL_SLIDER,
    EL_RADIO,
    EL_BADGE,
    EL_METER,
    EL_EDIT,
    EL_SPARKLINE,
    EL_TEXT,
    EL_IMAGE,
    EL_SPINNER,
    EL_MENU,
    EL_LIST,
} VtElementKind;

typedef struct {
    int row;      /* last screen row, informational */
    int line_id;  /* stable line identity, survives scrolling */
    int x;        /* column offset inside the line */
    int kind;     /* VtElementKind */
    int id;
    int value;    /* progress %, enabled, expanded, active tab, slider */
    int max;      /* slider maximum */
    int expiry;   /* toast: tick at which it disappears */
    int pos;
    int cps;      /* cells per second */
    int accum;    /* tick accumulator, 40 ticks per second */
    int len;
    int group;    /* panel al que pertenece (0 = siempre visible) */
    char text[VT_MARK_TEXT];
    char url[VT_MARK_TEXT];
    char body[VT_MARK_TEXT];
    char unit[16];              /* unidad opcional del sparkline (p. ej. ms) */
    char action[VT_MARK_TEXT];  /* acción genérica (OSC 9929) */
    uint32_t codepoints[VT_MARK_TEXT]; /* decoded UTF-8 codepoints */
    bool active;
    int image_w, image_h;       /* píxeles RGB de la imagen */
    /* Celdas que ocupa la imagen. 0 = deducirlas de image_w/image_h (una
     * columna por píxel y dos filas por celda, el respaldo en medios bloques).
     * VideoView las fija para decodificar con más resolución que la rejilla. */
    int image_cols, image_rows;
    uint8_t* image_pixels;      /* owned; VT_IMAGE_MAX_BYTES como máximo */
    unsigned int image_serial;  /* sube en cada carga válida (gráficos nativos) */
    int group_base;             /* primer grupo de un <tabs> (0 -> i+1) */
    int parent_id;              /* <details> anidado: id del padre (0 = ninguno) */
    bool expelled;              /* expulsado del scrollback: recursos liberados */
    VtStyle style;   /* colors/attributes chosen by the host (OSC 9932/9933) */
} VtMark;

static inline int vt_image_cells_x(const VtMark* m) {
    return m->image_cols > 0 ? m->image_cols : m->image_w;
}

static inline int vt_image_cells_y(const VtMark* m) {
    return m->image_rows > 0 ? m->image_rows : (m->image_h + 1) / 2;
}

/* Geometría efectiva y única de un elemento sobre la rejilla. La calcula
 * vt_element_geometry() y la comparten render unicode, kitty, clipping,
 * interacción, scrollback, redimensionado y vt_dump_json(). */
typedef struct {
    bool visible;       /* queda al menos una celda visible */
    int anchor;         /* fila del ancla relativa al viewport (puede ser <0) */
    int top, left;      /* esquina visible clampada a la pantalla */
    int rows, cols;     /* celdas visibles reales */
    int full_rows, full_cols; /* caja reservada completa */
    int src_x, src_y, src_w, src_h; /* rectángulo fuente en píxeles (imágenes) */
    bool clipped_top, clipped_left, clipped_right, clipped_bottom;
} VtGeom;

typedef struct Vt {
    VtCell cells[VT_MAX_ROWS][VT_MAX_COLS];
    VtCell alt[VT_MAX_ROWS][VT_MAX_COLS];
    VtCell history[VT_SCROLLBACK][VT_MAX_COLS];
    int line_ids[VT_MAX_ROWS];
    int alt_saved_ids[VT_MAX_ROWS];  /* anclas de la pantalla principal */
    int history_line_ids[VT_SCROLLBACK];
    int next_line_id;
    int rows, cols;
    int cx, cy;
    int top, bottom;
    int tabs[VT_MAX_COLS];
    int hist_count, hist_head;
    int view;
    bool in_alt;
    bool cursor_visible;
    bool bracketed_paste;
    bool autowrap;
    bool origin;
    bool title_dirty;
    bool dirty_rows[VT_MAX_ROWS];
    bool diag_geometry; /* MARKTERM_DIAG_GEOMETRY=1: geometría en el volcado */
    int event_start[VT_MAX_ROWS];
    int event_line[VT_MAX_ROWS];
    unsigned int mouse_modes;
    int modify_other_keys;
    bool focused;
    char clipboard[256];
    char clipboard_sel[8];
    bool clipboard_dirty;
    char hyperlink[256];
    uint32_t last_cp;
    VtCell saved_cell;
    int saved_x, saved_y;
    bool saved_origin;
    int alt_x, alt_y;
    uint8_t fg[3], bg[3];
    uint16_t fg_color, bg_color;
    uint16_t attr;
    char title[256];
    int default_cps;
    /* Componentes en heap: crecen bajo demanda sin tope fijo de 64. */
    VtMark* marks;
    int marks_cap;
    int drag_id;        /* slider siendo arrastrado (0 = ninguno) */
    bool drag_changed;  /* el arrastre movió el valor: ejecutar acción al soltar */

    /* Modal input elements (<input>/<dialog>) */
    bool modal_active;
    int modal_id;
    int modal_kind;
    char modal_prompt[VT_MARK_TEXT];
    char modal_value[VT_MARK_TEXT];
    size_t modal_len;
    int modal_sel;   /* select: índice de opción elegida */

    /* Floating modal overlay (drawn above the normal screen). */
    int modal_top, modal_left, modal_w, modal_h;
    int modal_painted_top, modal_painted_h;
    uint32_t modal_cps[6][VT_MAX_COLS];
    uint16_t modal_attrs[6][VT_MAX_COLS];

    /* Floating toast overlay and the global tick counter. */
    int ticks;
    int next_auto_id;   /* ids únicos para elementos creados por markterm */
    int last_progress_id;  /* barra creada más recientemente (id 0 en acciones) */
    int active_group;   /* panel visible: 0 = todos */
    int reg_group;      /* grupo asignado a los elementos que se registren */
    int reg_x;          /* columna de los elementos que se registren */
    VtStyle reg_style;  /* estilo pendiente para los elementos que se registren */
    int theme;          /* 0 auto, 1 claro, 2 oscuro */
    int edit_id;        /* EditText con el foco (0 = ninguno) */
    int focus_index;    /* índice de mark enfocado por teclado (-1 = ninguno) */
    bool focus_mode;    /* F6 activo: flechas/Tab/Enter controlan elementos */
    int action_row;     /* fila del elemento que originó la acción */
    int toast_id;
    int toast_top, toast_left, toast_w, toast_h;
    uint32_t toast_cps[3][VT_MAX_COLS];
    uint16_t toast_attrs[3][VT_MAX_COLS];

    /* Element events are rendered only when explicitly enabled. */
    bool events_enabled;

    /* Host-side hyperlink announcement (OSC 8) */
    char link_host[VT_MARK_TEXT];
    bool link_host_dirty;
    void (*reply)(const char* data, size_t len, void* ctx);
    void* reply_ctx;
    int spawn_fds[VT_MAX_SPAWN_FDS];
    int spawn_count;

    /* Native image protocol (kitty graphics) state. */
    int graphics_mode;              /* VT_GRAPHICS_* */
    unsigned int graphics_next_id;  /* ids 1..2^32-1 para el host */
    VtImageSlot* image_slots;       /* paralelo a marks (marks_cap entradas) */
    bool graphics_reset;            /* el último frame emitió CSI 2J */
    char* graphics_buf;             /* salida APC reutilizada entre frames */
    size_t graphics_cap;
    // Hook para cambiar el modo gráfico desde una acción (main.c).
    void (*graphics_mode_set)(struct Vt* vt, int mode);

    /* Reproductor de video: clips, clip activo, pausa y elementos ligados. */
    VtVideo videos[VT_MAX_VIDEOS];
    int video_count;
    int video_index;
    bool video_paused;
    int video_accum;    /* ticks acumulados a 40 por segundo */
    int video_stage;    /* id del <image> que muestra el frame (0 = ninguno) */
    int video_bar;      /* id del <text> con la barra de progreso */
    int video_status;   /* id del <text> con el tiempo y el fps */

    /* Differential renderer state */
    VtCell shadow[VT_MAX_ROWS][VT_MAX_COLS];
    bool shadow_valid;
    bool force_redraw;
    bool cursor_visible_last;
    int cursor_shown_x, cursor_shown_y;
    bool dirty;

    /* Reusable render output buffer (owned by Vt). */
    char* render_buf;
    size_t render_len;
    size_t render_cap;

    /* Persistent parser state (sequences may be split across feed calls). */
    int state;
    bool csi_saw_dollar;
    char pending_final;
    char dollar_pending;
    char params[128];
    size_t plen;
    char osc[VT_MARK_TEXT + 32];
    size_t olen;
    uint32_t utf8_cp;
    int utf8_need;
} Vt;

void vt_init(Vt* vt, int rows, int cols);
void vt_deinit(Vt* vt);
void vt_resize(Vt* vt, int rows, int cols);
void vt_feed(Vt* vt, const char* data, size_t len);
void vt_tick(Vt* vt);
const char* vt_render(Vt* vt); /* owned by Vt; valid until next render/deinit */
void vt_scroll(Vt* vt, int delta);
void vt_snap_to_bottom(Vt* vt); /* typing returns from scrollback to live screen */

/* Test/debug accessors */
bool vt_take_title(Vt* vt); /* consumes a pending host-title update */
void vt_collect_spawn_fds(Vt* vt, int* fds, int* count, int max);
void vt_drain_spawn_fds(Vt* vt);
unsigned int vt_mouse_modes(const Vt* vt);
bool vt_has_active_marks(const Vt* vt);
bool vt_needs_tick(const Vt* vt);
bool vt_element_drag(Vt* vt, int row, int col);
void vt_element_mouse_release(Vt* vt);
bool vt_element_scroll_at(Vt* vt, int row, int col, int delta);
bool vt_take_clipboard(Vt* vt, char* out, size_t cap);

/* Native image protocol: detecta el host y emite/borra las imágenes. */
int vt_graphics_detect(void);
void vt_graphics_emit(Vt* vt, VtGraphicsSink sink, void* ctx);
void vt_graphics_clear(Vt* vt, VtGraphicsSink sink, void* ctx);
bool vt_take_link_host(Vt* vt, char* out, size_t cap);
bool vt_modal_active(const Vt* vt);
void vt_modal_feed(Vt* vt, unsigned char c);
void vt_modal_move(Vt* vt, int delta);  /* select: mueve la selección */
bool vt_edit_active(const Vt* vt);
void vt_edit_feed(Vt* vt, unsigned char c);
bool vt_focus_active(const Vt* vt);
void vt_focus_toggle(Vt* vt);
bool vt_focus_step(Vt* vt, int delta);
bool vt_focus_activate(Vt* vt);
void vt_focus_clear(Vt* vt);
VtGeom vt_element_geometry(Vt* vt, const VtMark* m);
int vt_element_at(const Vt* vt, int row, int col);
bool vt_element_is_edit(const Vt* vt, int row, int col);
bool vt_element_click(Vt* vt, int row, int col, int button);
uint32_t vt_cell(const Vt* vt, int row, int col);
uint16_t vt_cell_attr(const Vt* vt, int row, int col);
int vt_cursor_x(const Vt* vt);
int vt_cursor_y(const Vt* vt);
bool vt_mark_active(const Vt* vt, int index);
int vt_mark_row(const Vt* vt, int index);
const char* vt_title(const Vt* vt);
bool vt_bracketed_paste(const Vt* vt);

/* Debug snapshot (malloc'd JSON; caller frees). */
char* vt_dump_json(Vt* vt);

#endif
