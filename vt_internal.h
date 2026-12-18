#ifndef MARKTERM_VT_INTERNAL_H
#define MARKTERM_VT_INTERNAL_H

#include "vt.h"

bool parse_color(const char* text, uint8_t rgb[3]);
uint16_t parse_attr_tokens(const char* text);
bool parse_style_fields(char** fields, VtStyle* out);
void inherit_style(VtMark* mark, const VtStyle* pending);
void merge_style(VtStyle* dst, const VtStyle* src);

void append(char** buf, size_t* len, size_t* cap, const char* text, size_t n);
void append_cp(char** buf, size_t* len, size_t* cap, uint32_t cp);
int pct_of(int value, int max);
bool group_visible(const Vt* vt, const VtMark* mark);
int line_id_at(Vt* vt, int row);
/* Fila visible del ancla de un mark; puede ser negativa si el ancla quedó en
 * el historial por encima de la ventana (recorte superior). INT_MIN si el
 * mark no está en ninguna fila visible ni en el historial. */
int mark_visible_top(Vt* vt, const VtMark* mark);
void vt_sweep_expelled(Vt* vt);
bool vt_line_id_alive(Vt* vt, int line_id);
int decode_utf8(const char* text, uint32_t* out, int max);
VtMark* find_element(Vt* vt, int id);
bool in_modal(Vt* vt, int row, int col);
bool in_toast(Vt* vt, int row, int col);
bool overlay_click(Vt* vt, int row, int col);
bool pipe_field(const char* text, int index, char* out, size_t cap);
void buf_add(char* dst, size_t* n, size_t cap, const char* text);
void buf_ch(char* dst, size_t* n, size_t cap, char ch);
void buf_num(char* dst, size_t* n, size_t cap, int value);
void clear_cell(VtCell* cell);

int history_index(Vt* vt, int row);
VtCell* row_at(Vt* vt, int row);

void palette256(int idx, uint8_t out[3]);
/* Convierte un índice ANSI/256 al RGB de instantánea (sin índice en la celda). */
void palette_index_rgb(int idx, uint8_t out[3]);
void mark_dirty(Vt* vt, int row);
void mark_dirty_for_line(Vt* vt, int line_id);
int split_fields(char* s, char sep, char** out, int max);
int toast_expiry(Vt* vt, int ticks);
void scroll_region(Vt* vt, int count, bool up);
void reply(Vt* vt, const char* data, size_t len);
int mode_status(Vt* vt, int mode);
void set_private(Vt* vt, int mode, bool on);
void clear_tab(Vt* vt, int mode);
void handle_csi(Vt* vt);
void handle_osc(Vt* vt);
void finish_osc(Vt* vt);
void mode_status_reply(Vt* vt, int mode, bool private_mode, int status);
void set_mark(Vt* vt, const char* text);
VtMark* alloc_element(Vt* vt, int kind, int id);
void set_element_text(VtMark* m, const char* text);
int sparkline_read(const char* text, int* out, int cap);
int sparkline_level(int value, int max);
void sparkline_set(VtMark* m, const char* values, int max);
bool sparkline_push(VtMark* m, int value);
void sparkline_suffix(const VtMark* m, char* out, size_t cap);
int menu_count(const VtMark* m);
bool menu_item(const VtMark* m, int index, char* label, size_t label_cap,
               char* action, size_t action_cap);
int list_item_count(const VtMark* m);
void list_part(const VtMark* m, int index, char* out, size_t cap);
bool list_update(Vt* vt, VtMark* m, const char* items, int index, int height);
int table_row_count(const VtMark* m);
void table_relayout(Vt* vt, VtMark* m);
bool table_sort(Vt* vt, VtMark* m, int column);
void list_select(Vt* vt, VtMark* m, int index);
void list_scroll(Vt* vt, VtMark* m, int delta);
int spinner_style(const char* name);
int spinner_frame_count(int style);
const char* spinner_frame(int style, int pos);
void set_separator(Vt* vt, int id);
bool image_load(Vt* vt, VtMark* m, const char* path);
void image_release(VtMark* m);
void image_release_dirty(Vt* vt, VtMark* m);
void clear_marks(Vt* vt);
void clear_marks_on_row(Vt* vt, int row);
void show_event(Vt* vt, int line_id, const char* text, int start_col);
void announce_link(Vt* vt, const char* url, const char* label);
VtMark* place_inline_element(Vt* vt, int kind, int id);
void run_single_action(Vt* vt, VtMark* action_mark, char* action);
void run_action(Vt* vt, VtMark* m, const char* action);
void video_tick(Vt* vt);
void video_refresh(Vt* vt);
void video_shutdown(Vt* vt);

void blank_cell(Vt* vt, VtCell* cell);
void reset_attributes(Vt* vt);
void reset_lines(Vt* vt);
void reset_state(Vt* vt);
VtCell* current(Vt* vt);
void erase(Vt* vt, int r1, int r2, int c1, int c2);
int insert_blank_lines(Vt* vt, int at, int count);
int delete_lines(Vt* vt, int at, int count);
void write_text_row(Vt* vt, int r, const char* text, uint16_t attr);
void index_down(Vt* vt);
void reverse_index(Vt* vt);
bool is_wide(uint32_t cp);
bool is_combining(uint32_t cp);
void put_cp(Vt* vt, uint32_t cp);
void sgr(Vt* vt, const int* p, int count);
void set_scroll_region(Vt* vt, int top, int bottom);
#endif