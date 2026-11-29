#ifndef MARKTERM_VT_H
#define MARKTERM_VT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define VT_MAX_COLS 400
#define VT_MAX_ROWS 200
#define VT_SCROLLBACK 500
#define VT_MARK_TEXT 512
#define VT_MAX_MARKS 16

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

typedef struct {
    uint32_t cp;
    uint32_t combining; /* optional combining codepoint drawn on this cell */
    uint8_t fg[3];
    uint8_t bg[3];
    uint16_t attr;
} VtCell;

typedef struct {
    int row;      /* last screen row, informational */
    int line_id;  /* stable line identity, survives scrolling */
    int pos;
    int cps;      /* cells per second */
    int accum;    /* tick accumulator, 40 ticks per second */
    int len;
    char text[VT_MARK_TEXT];
    uint32_t codepoints[VT_MARK_TEXT]; /* decoded UTF-8 codepoints */
    bool active;
    bool separator; /* full-width white line (<hr>) */
} VtMark;

typedef struct {
    VtCell cells[VT_MAX_ROWS][VT_MAX_COLS];
    VtCell alt[VT_MAX_ROWS][VT_MAX_COLS];
    VtCell history[VT_SCROLLBACK][VT_MAX_COLS];
    int line_ids[VT_MAX_ROWS];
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
    uint16_t attr;
    char title[256];
    int default_cps;
    VtMark marks[VT_MAX_MARKS];
    void (*reply)(const char* data, size_t len, void* ctx);
    void* reply_ctx;

    /* Differential renderer state */
    VtCell shadow[VT_MAX_ROWS][VT_MAX_COLS];
    bool shadow_valid;
    bool force_redraw;
    bool cursor_visible_last;
    int cursor_shown_x, cursor_shown_y;
    bool dirty;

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
void vt_resize(Vt* vt, int rows, int cols);
void vt_feed(Vt* vt, const char* data, size_t len);
void vt_tick(Vt* vt);
char* vt_render(Vt* vt); /* malloc'd ANSI string; caller frees */
void vt_scroll(Vt* vt, int delta);
void vt_snap_to_bottom(Vt* vt); /* typing returns from scrollback to live screen */

/* Test/debug accessors */
bool vt_take_title(Vt* vt); /* consumes a pending host-title update */
unsigned int vt_mouse_modes(const Vt* vt);
bool vt_has_active_marks(const Vt* vt);
bool vt_take_clipboard(Vt* vt, char* out, size_t cap);
uint32_t vt_cell(const Vt* vt, int row, int col);
uint16_t vt_cell_attr(const Vt* vt, int row, int col);
int vt_cursor_x(const Vt* vt);
int vt_cursor_y(const Vt* vt);
bool vt_mark_active(const Vt* vt, int index);
int vt_mark_row(const Vt* vt, int index);
const char* vt_title(const Vt* vt);
bool vt_bracketed_paste(const Vt* vt);

#endif
