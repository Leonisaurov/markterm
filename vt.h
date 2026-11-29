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

typedef struct {
    unsigned char ch;
    uint16_t attr; /* low 3 bits fg, bits 3-5 bg, bit 6 bold, bit 7 underline */
} VtCell;

typedef struct {
    int row;
    int pos;   /* current horizontal offset (may be negative) */
    int speed; /* cells per tick */
    int len;
    char text[VT_MARK_TEXT];
    bool active;
} VtMark;

typedef struct {
    VtCell cells[VT_MAX_ROWS][VT_MAX_COLS];
    VtCell history[VT_SCROLLBACK][VT_MAX_COLS];
    int rows, cols;
    int cx, cy;
    int hist_count, hist_head;
    int view;      /* lines scrolled back */
    uint16_t attr;
    VtMark marks[VT_MAX_MARKS];
} Vt;

void vt_init(Vt* vt, int rows, int cols);
void vt_resize(Vt* vt, int rows, int cols);
void vt_feed(Vt* vt, const char* data, size_t len);
void vt_tick(Vt* vt);
char* vt_render(Vt* vt); /* malloc'd ANSI string; caller frees */
void vt_scroll(Vt* vt, int delta);

#endif
