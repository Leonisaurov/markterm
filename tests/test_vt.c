#include "../vt.h"

VtMark* find_element(Vt* vt, int id);  /* internal helper */
int menu_count(const VtMark* m);  /* internal helper */
int menu_item(const VtMark* m, int index, char* label, size_t label_cap,
              char* action, size_t action_cap);  /* internal helper */
void run_action(Vt* vt, VtMark* m, const char* action);  /* internal helper */
int line_id_at(Vt* vt, int row);  /* internal helper */

#define _GNU_SOURCE
#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static char reply_buffer[128];

static void capture_reply(const char* data, size_t len, void* ctx) {
    (void)ctx;
    size_t n = strlen(reply_buffer);
    if (n + len < sizeof(reply_buffer)) {
        memcpy(reply_buffer + n, data, len);
        reply_buffer[n + len] = '\0';
    }
}

static Vt* make_vt(int rows, int cols) {
    static Vt vt; /* several MB: must not live on the stack */
    vt_init(&vt, rows, cols);
    vt.events_enabled = true; /* los tests de eventos usan la vía opt-in */
    reply_buffer[0] = '\0';
    vt.reply = capture_reply;
    return &vt;
}

static void test_plain_text(void) {
    Vt* vt = make_vt(24, 80);
    vt_feed(vt, "hello", 5);
    const char* frame = vt_render(vt);
    assert(strstr(frame, "hello") != NULL);
    puts("plain text OK");
}

static void test_sgr_colors_and_attributes(void) {
    Vt* vt = make_vt(3, 20);
    vt_feed(vt, "\x1b[1;4;31mR", 10);
    assert(vt_cell_attr(vt, 0, 0) & VT_ATTR_BOLD);
    assert(vt_cell_attr(vt, 0, 0) & VT_ATTR_UNDER);
    assert(!(vt_cell_attr(vt, 0, 0) & VT_ATTR_DEF_FG));
    const char* frame = vt_render(vt);
    // ANSI indexado: se conserva el índice (31) y lo resuelve el anfitrión.
    assert(strstr(frame, "\x1b[31m") != NULL);

    vt_feed(vt, "\x1b[38;2;1;2;3mX", 14);
    frame = vt_render(vt);
    assert(strstr(frame, "\x1b[38;2;1;2;3m") != NULL);

    vt_feed(vt, "\x1b[7mY", 5);
    assert(vt_cell_attr(vt, 0, 2) & VT_ATTR_REVERSE);
    vt_feed(vt, "\x1b[0mZ", 5);
    assert(vt_cell_attr(vt, 0, 3) & VT_ATTR_DEF_FG);
    puts("SGR OK");
}

static void test_utf8_and_wide(void) {
    Vt* vt = make_vt(3, 20);
    vt_feed(vt, "\xc3\xa9", 2);
    assert(vt_cell(vt, 0, 0) == 0xe9);
    vt_feed(vt, "\xe7\x95\x8cZ", 4);
    assert(vt_cell(vt, 0, 1) == 0x754c);
    assert(vt_cell(vt, 0, 2) == 0);
    assert(vt_cell(vt, 0, 3) == 'Z');
    const char* frame = vt_render(vt);
    assert(strstr(frame, "\xc3\xa9") != NULL);
    assert(strstr(frame, "\xe7\x95\x8c") != NULL);
    puts("UTF-8/wide OK");
}

static void test_cursor_and_edit_ops(void) {
    Vt* vt = make_vt(5, 20);
    vt_feed(vt, "abcdef\x1b[1;3H", 12);
    assert(vt_cursor_x(vt) == 2 && vt_cursor_y(vt) == 0);
    vt_feed(vt, "\x1b[@X", 4);
    assert(vt_cell(vt, 0, 2) == 'X');
    vt_feed(vt, "\x1b[P", 3);
    assert(vt_cell(vt, 0, 3) == 'd');
    vt_feed(vt, "abc\x1b[s\x1b[3;1H\x1b[uZ", 16);
    assert(vt_cursor_x(vt) == 7 && vt_cursor_y(vt) == 0);
    assert(vt_cell(vt, 0, 6) == 'Z');
    puts("cursor/edit OK");
}

static void test_alt_screen_and_modes(void) {
    Vt* vt = make_vt(5, 20);
    vt_feed(vt, "normal", 6);
    vt_feed(vt, "\x1b[?1049h\x1b[2JALT", 15);
    assert(vt_cell(vt, 0, 0) == 'A');
    assert(vt_cell_attr(vt, 0, 0) & VT_ATTR_DEF_FG);
    vt_feed(vt, "\x1b[?1049l", 8);
    assert(vt_cell(vt, 0, 0) == 'n');
    // Un ciclo de pantalla alternativa (vim, o la sonda de arranque de fish)
    // oculta los elementos pero no los destruye: al volver reaparecen.
    Vt* alt = make_vt(5, 20);
    vt_feed(alt, "\x1b]9901;SURVIVE\x07", 15);
    alt->force_redraw = true;
    const char* alt_frame = vt_render(alt);
    assert(strstr(alt_frame, "SURVIVE") != NULL);
    vt_feed(alt, "\x1b[?1049h\x1b[2JAPP", 15);
    alt->force_redraw = true;
    alt_frame = vt_render(alt);
    assert(strstr(alt_frame, "SURVIVE") == NULL);
    vt_feed(alt, "\x1b[?1049l", 8);
    alt->force_redraw = true;
    alt_frame = vt_render(alt);
    assert(strstr(alt_frame, "SURVIVE") != NULL);

    // La consulta del protocolo de teclado de kitty (CSI ? u), que fish envía
    // al arrancar, no es un restore-cursor.
    Vt* kb = make_vt(5, 20);
    vt_feed(kb, "abc", 3);
    vt_feed(kb, "\x1b[?u", 4);
    assert(vt_cursor_x(kb) == 3 && vt_cursor_y(kb) == 0);

    vt_feed(vt, "\x1b[?2004h", 8);
    assert(vt_bracketed_paste(vt));
    vt_feed(vt, "\x1b[?25l", 6);
    const char* frame = vt_render(vt);
    assert(strstr(frame, "\x1b[?25l") != NULL);
    puts("modes/alt screen OK");
}

static void test_replies(void) {
    Vt* vt = make_vt(5, 20);
    vt_feed(vt, "\x1b[6n", 4);
    assert(strcmp(reply_buffer, "\x1b[1;1R") == 0);
    reply_buffer[0] = '\0';
    vt_feed(vt, "\x1b[c", 3);
    assert(strstr(reply_buffer, "\x1b[?") != NULL);
    puts("DSR/DA OK");
}

static void test_split_sequences(void) {
    Vt* vt = make_vt(5, 20);
    vt_feed(vt, "\x1b[2;3", 5);
    vt_feed(vt, "HQ", 2);
    assert(vt_cursor_x(vt) == 3 && vt_cursor_y(vt) == 1);
    assert(vt_cell(vt, 1, 2) == 'Q');
    vt_feed(vt, "\xe2", 1);
    vt_feed(vt, "\x82", 1);
    vt_feed(vt, "\xac", 1);
    assert(vt_cell(vt, 1, 3) == 0x20ac);
    puts("split sequences OK");
}

static void test_mark_scroll_wrap_and_clear(void) {
    Vt* vt = make_vt(5, 20);
    vt_feed(vt, "\x1b]9901;MARK\x07", 12);
    const char* frame = vt_render(vt);
    char* first = malloc(strlen(frame) + 1);
    assert(first != NULL);
    strcpy(first, frame);
    for (int i = 0; i < 10; i++) vt_tick(vt);
    const char* later = vt_render(vt);
    assert(strcmp(first, later) != 0);
    free(first);
    assert(strstr(later, "MARK") != NULL);
    for (int i = 0; i < 100; i++) vt_tick(vt);
    assert(vt_mark_active(vt, 0));
    assert(vt_mark_row(vt, 0) >= 0);
    vt->marks[0].pos = 5; /* force a fully visible window for the assertion */
    const char* wrapped = vt_render(vt);
    assert(strstr(wrapped, "MARK") != NULL);
    vt_feed(vt, "\x1b]9902\x07", 7);
    assert(!vt_mark_active(vt, 0));
    puts("mark OK");
}

static void test_scrollback(void) {
    Vt* vt = make_vt(3, 20);
    const char* lines = "first\r\nsecond\r\nthird\r\nfourth\r\n";
    vt_feed(vt, lines, strlen(lines));
    const char* frame = vt_render(vt);
    char* before = malloc(strlen(frame) + 1);
    assert(before != NULL);
    strcpy(before, frame);
    assert(strstr(before, "fourth") != NULL);
    vt_scroll(vt, 2);
    const char* after = vt_render(vt);
    assert(strstr(after, "second") != NULL);
    assert(strcmp(before, after) != 0);
    free(before);
    puts("scrollback OK");
}

static void test_extreme_csi_params(void) {
    Vt* vt = make_vt(3, 20);
    const char* attacks[] = {
        "\x1b[1000000X", "\x1b[1000000P", "\x1b[1000000@",
        "\x1b[999999999999999999999999999C",
    };
    for (unsigned int i = 0; i < sizeof(attacks) / sizeof(attacks[0]); i++) {
        vt_feed(vt, attacks[i], strlen(attacks[i]));
    }
    assert(vt_cursor_x(vt) >= 0 && vt_cursor_x(vt) < 20);
    const char* frame = vt_render(vt);
    assert(frame != NULL);
    puts("extreme CSI params OK");
}

static void test_split_osc_st(void) {
    Vt* vt = make_vt(3, 20);
    vt_feed(vt, "\x1b]0;title", strlen("\x1b]0;title"));
    vt_feed(vt, "\x1b", 1);
    vt_feed(vt, "\\", 1);
    vt_feed(vt, "VISIBLE", strlen("VISIBLE"));
    assert(strcmp(vt_title(vt), "title") == 0);
    const char* frame = vt_render(vt);
    assert(strstr(frame, "VISIBLE") != NULL);
    puts("split OSC ST OK");
}

static void test_mark_follows_scroll(void) {
    Vt* vt = make_vt(3, 20);
    vt_feed(vt, "\x1b[3;1H", strlen("\x1b[3;1H"));
    vt_feed(vt, "\x1b]9901;MARK\x07", strlen("\x1b]9901;MARK\x07"));
    assert(vt_mark_active(vt, 0));
    assert(vt_mark_row(vt, 0) == 2);
    vt_feed(vt, "\n", 1);
    assert(vt_mark_active(vt, 0));
    assert(vt_mark_row(vt, 0) == 1);
    for (int i = 0; i < 10; i++) vt_tick(vt);
    const char* frame = vt_render(vt);
    assert(strstr(frame, "MARK") != NULL);
    puts("mark follows scroll OK");
}

static bool frame_ends_at_cursor(const char* frame, int row, int col) {
    char expected[32];
    snprintf(expected, sizeof(expected), "\x1b[%d;%dH", row + 1, col + 1);
    size_t n = strlen(expected), m = strlen(frame);
    return m >= n && strcmp(frame + m - n, expected) == 0;
}

static void test_cursor_restored_after_cell_writes(void) {
    Vt* vt = make_vt(3, 20);
    vt_feed(vt, "A", 1);
    const char* frame = vt_render(vt);
    assert(frame_ends_at_cursor(frame, 0, 1));

    // A mark writes cells on another row: the host cursor must still end at
    // the emulated shell cursor, not at the end of the mark text.
    const char* setup = "\x1b[1;1H\x1b]9901;XX\x07\x1b[3;1H";
    vt_feed(vt, setup, strlen(setup));
    for (int i = 0; i < 10; i++) vt_tick(vt);
    frame = vt_render(vt);
    assert(frame_ends_at_cursor(frame, 2, 0));
    puts("cursor restored after writes OK");
}

static void test_differential_render(void) {
    Vt* vt = make_vt(24, 80);
    const char* first = vt_render(vt);
    assert(strlen(first) > 0);
    const char* idle = vt_render(vt);
    assert(strlen(idle) == 0);

    vt_feed(vt, "A", 1);
    const char* one_cell = vt_render(vt);
    assert(strlen(one_cell) > 0 && strlen(one_cell) < 100);

    vt_tick(vt);
    const char* still_idle = vt_render(vt);
    assert(strlen(still_idle) == 0);
    puts("differential render OK");
}

static void test_speed_option(void) {
    Vt* vt = make_vt(3, 20);
    vt_feed(vt, "\x1b]9904;10\x07", strlen("\x1b]9904;10\x07"));
    vt_feed(vt, "\x1b]9901;FAST\x07", strlen("\x1b]9901;FAST\x07"));
    assert(vt->marks[0].cps == 10);
    for (int i = 0; i < 40; i++) vt_tick(vt);
    assert(vt->marks[0].pos == 10); /* 10 cells at 10 cps */
    puts("speed option OK");
}

static void test_separator(void) {
    Vt* vt = make_vt(3, 20);
    vt_feed(vt, "\x1b]9903\x07", strlen("\x1b]9903\x07"));
    assert(vt_mark_active(vt, 0));
    const char* frame = vt_render(vt);
    assert(strstr(frame, "\x1b[48;2;255;255;255m") != NULL);

    // 9903 con id se puede cerrar; la acción hr también acepta id.
    vt_feed(vt, "\x1b]9903;77\x07", strlen("\x1b]9903;77\x07"));
    assert(find_element(vt, 77) != NULL);
    run_action(vt, NULL, "close|77");
    assert(find_element(vt, 77) == NULL);
    run_action(vt, NULL, "hr|78");
    assert(find_element(vt, 78) != NULL);
    run_action(vt, NULL, "close|78");
    assert(find_element(vt, 78) == NULL);

    vt_feed(vt, "\x1b]9902\x07", strlen("\x1b]9902\x07"));
    assert(!vt_mark_active(vt, 0));
    puts("separator OK");
}

static void test_clear_removes_marks(void) {
    Vt* vt = make_vt(3, 20);
    vt_feed(vt, "\x1b]9901;CLEARME\x07", strlen("\x1b]9901;CLEARME\x07"));
    vt_feed(vt, "\x1b]9903\x07", strlen("\x1b]9903\x07"));
    assert(vt_mark_active(vt, 0));
    assert(vt_mark_active(vt, 1));

    vt_feed(vt, "\x1b[2J", 4); /* tput clear */
    assert(!vt_mark_active(vt, 0));
    assert(!vt_mark_active(vt, 1));
    const char* frame = vt_render(vt);
    assert(strstr(frame, "CLEARME") == NULL);
    assert(strstr(frame, "\x1b[48;2;255;255;255m") == NULL);

    vt_feed(vt, "\x1b]9901;AGAIN\x07", strlen("\x1b]9901;AGAIN\x07"));
    assert(vt_mark_active(vt, 0));
    vt_feed(vt, "\x1b", 1);
    vt_feed(vt, "c", 1); /* RIS reset */
    assert(!vt_mark_active(vt, 0));
    puts("clear removes marks OK");
}

static void test_mark_reappears_in_scrollback(void) {
    Vt* vt = make_vt(3, 20);
    vt_feed(vt, "\x1b]9901;HL\x07", strlen("\x1b]9901;HL\x07"));
    int marked_line = vt->line_ids[0];
    assert(vt_mark_active(vt, 0));

    vt_feed(vt, "a\nb\nc\nd\ne\n", strlen("a\nb\nc\nd\ne\n"));
    assert(vt_mark_active(vt, 0));  // the mark follows its line into history

    vt_scroll(vt, 5);  // go back to the marked line
    vt->marks[0].pos = 5;
    const char* frame = vt_render(vt);
    assert(strstr(frame, "HL") != NULL);
    assert(vt_mark_active(vt, 0));
    assert(vt->marks[0].line_id == marked_line);

    vt_scroll(vt, -5);  // back to live screen
    frame = vt_render(vt);
    assert(frame != NULL);
    puts("mark in scrollback OK");
}

static void test_snap_to_bottom(void) {
    Vt* vt = make_vt(3, 20);
    vt_feed(vt, "a\nb\nc\nd\ne\n", strlen("a\nb\nc\nd\ne\n"));
    vt_scroll(vt, 3);
    assert(vt->view == 3);
    const char* frame = vt_render(vt);
    char* scrolled = malloc(strlen(frame) + 1);
    assert(scrolled != NULL);
    strcpy(scrolled, frame);
    vt_snap_to_bottom(vt);
    assert(vt->view == 0);
    const char* bottom = vt_render(vt);
    assert(strcmp(scrolled, bottom) != 0);
    free(scrolled);
    puts("snap to bottom OK");
}

static void test_parity_gaps(void) {
    Vt* vt = make_vt(4, 10);
    vt_feed(vt, "\x1b[38;5;196mA", strlen("\x1b[38;5;196mA"));
    const char* frame = vt_render(vt);
    assert(strstr(frame, "\x1b[38;5;196m") != NULL);

    vt = make_vt(4, 10);
    vt_feed(vt, "\x1b[5n", 4);
    assert(strcmp(reply_buffer, "\x1b[0n") == 0);

    vt = make_vt(4, 10);
    vt_feed(vt, "\x1b(BX", 4);
    assert(vt_cell(vt, 0, 0) == 'X');

    vt = make_vt(4, 10);
    vt_feed(vt, "\x1b[?7l1234567890", strlen("\x1b[?7l1234567890"));
    assert(vt_cursor_x(vt) == 9);
    assert(vt_cell(vt, 0, 9) == '0');

    vt = make_vt(4, 10);
    vt_feed(vt, "\x1b[31m\x1b" "7" "\x1b[32m\x1b" "8A", 15);
    frame = vt_render(vt);
    assert(strstr(frame, "\x1b[31m") != NULL);

    vt = make_vt(4, 10);
    vt_feed(vt, "\x1b]0;titulo\x07", strlen("\x1b]0;titulo\x07"));
    assert(vt_take_title(vt));
    assert(!vt_take_title(vt));
    assert(strcmp(vt_title(vt), "titulo") == 0);
    puts("parity gaps OK");
}

static void test_combining(void) {
    Vt* vt = make_vt(3, 20);
    vt_feed(vt, "e\xcc\x81", 3);
    assert(vt_cell(vt, 0, 0) == 'e');
    assert(vt->cells[0][0].combining == 0x301);
    const char* frame = vt_render(vt);
    assert(strstr(frame, "e\xcc\x81") != NULL);
    puts("combining OK");
}

static void test_utf8_mark(void) {
    Vt* vt = make_vt(3, 20);
    vt_feed(vt, "\x1b]9901;\xc3\xa9\x07", strlen("\x1b]9901;\xc3\xa9\x07"));
    for (int i = 0; i < 10; i++) vt_tick(vt);
    const char* frame = vt_render(vt);
    assert(strstr(frame, "\xc3\xa9") != NULL);
    puts("UTF-8 mark OK");
}

static void test_clear_scrollback_3j(void) {
    Vt* vt = make_vt(3, 20);
    vt_feed(vt, "a\nb\nc\nd\ne\n", strlen("a\nb\nc\nd\ne\n"));
    assert(vt->hist_count > 0);
    vt_feed(vt, "\x1b[3J", 4);
    assert(vt->hist_count == 0);
    vt_scroll(vt, 5);
    assert(vt->view == 0);
    puts("CSI 3J scrollback OK");
}

static void test_alt_screen_preserves_history(void) {
    Vt* vt = make_vt(4, 20);
    vt_feed(vt, "0\r\n1\r\n2\r\n3\r\n4\r\n5\r\n",
            strlen("0\r\n1\r\n2\r\n3\r\n4\r\n5\r\n"));
    int hist_before = vt->hist_count;
    assert(hist_before > 0);
    vt_feed(vt, "\x1b]9901;ANCLA\x07", strlen("\x1b]9901;ANCLA\x07"));
    int mark_line = vt->marks[0].line_id;
    int row0_before = vt->line_ids[0];

    // Entrar en pantalla alternativa (Neovim/vim): el historial y los
    // elementos de la pantalla principal siguen existiendo pero ocultos.
    vt_feed(vt, "\x1b[?1049h\x1b[2JEDITOR", strlen("\x1b[?1049h\x1b[2JEDITOR"));
    assert(vt->in_alt);
    assert(vt->hist_count == hist_before);
    assert(vt->marks[0].active && vt->marks[0].line_id == mark_line);
    assert(vt->view == 0);
    vt_scroll(vt, 5);
    assert(vt->view == 0);

    // Escribir dentro de la app no contamina el historial principal.
    vt_feed(vt, "\r\nx\r\ny\r\nz\r\nw", strlen("\r\nx\r\ny\r\nz\r\nw"));
    assert(vt->hist_count == hist_before);

    // Salir: la pantalla principal, su contenido y su scrollback vuelven.
    vt_feed(vt, "\x1b[?1049l", strlen("\x1b[?1049l"));
    assert(!vt->in_alt);
    assert(vt->hist_count == hist_before);
    assert(vt->line_ids[0] == row0_before);
    assert(vt->marks[0].active);
    vt->force_redraw = true;
    const char* frame = vt_render(vt);
    assert(strstr(frame, "ANCLA") != NULL);
    puts("alt screen preserves history OK");
}

static void test_new_parity_gaps(void) {
    Vt* vt = make_vt(4, 20);
    // 24 SGR params: must not read past p[23].
    const char* hostile = "\x1b[1;1;1;1;1;1;1;1;1;1;1;1;1;1;1;1;1;1;1;1;1;38;2;1m";
    vt_feed(vt, hostile, strlen(hostile));
    const char* frame = vt_render(vt);
    assert(frame != NULL);

    vt = make_vt(4, 20);
    vt_feed(vt, "\x1b[?2004$p", strlen("\x1b[?2004$p"));
    assert(strcmp(reply_buffer, "\x1b[?2004;0$y") == 0);
    vt_feed(vt, "\x1b[?2004h\x1b[?2004$p", strlen("\x1b[?2004h\x1b[?2004$p"));
    assert(strstr(reply_buffer, "\x1b[?2004;1$y") != NULL);

    vt = make_vt(4, 20);
    vt_feed(vt, "\x1b[?1002h\x1b[?1006h", strlen("\x1b[?1002h\x1b[?1006h"));
    assert(vt_mouse_modes(vt) & VT_MOUSE_1002);
    assert(vt_mouse_modes(vt) & VT_MOUSE_1006);

    vt = make_vt(4, 20);
    vt_feed(vt, "a\nb\nc\nd\ne\n", strlen("a\nb\nc\nd\ne\n"));
    vt_feed(vt, "\x1b[?1049h", strlen("\x1b[?1049h"));
    vt_scroll(vt, 5);
    assert(vt->view == 0);
    puts("new parity gaps OK");
}

static void test_parity_round3(void) {
    Vt* vt = make_vt(4, 20);
    vt_feed(vt, "\x1b[$q", 4);
    assert(strcmp(reply_buffer, "\x1b[0;0$y") == 0);
    reply_buffer[0] = '\0';
    vt_feed(vt, "\x1b[10$q", strlen("\x1b[10$q"));
    assert(strcmp(reply_buffer, "\x1b[1;0$y") == 0);
    reply_buffer[0] = '\0';
    vt_feed(vt, "\x1b[r$q", 5);
    assert(strcmp(reply_buffer, "\x1b[0;2$y") == 0);
    reply_buffer[0] = '\0';
    vt_feed(vt, "\x1b[\"p$q", strlen("\x1b[\"p$q"));
    assert(strcmp(reply_buffer, "\x1b[61;0$y") == 0);
    vt_feed(vt, "\x1b[?2004$p", strlen("\x1b[?2004$p"));
    assert(strstr(reply_buffer, "\x1b[?2004;") != NULL);

    vt = make_vt(4, 20);
    vt_feed(vt, "\x1b[>4;2m", strlen("\x1b[>4;2m"));
    assert(vt->modify_other_keys == 2);
    vt_feed(vt, "\x1b[I", 3);
    assert(vt->focused);
    vt_feed(vt, "\x1b[O", 3);
    assert(!vt->focused);

    vt = make_vt(4, 20);
    vt_feed(vt, "\x1b]52;c;HOLA\x07", strlen("\x1b]52;c;HOLA\x07"));
    char clip[64];
    assert(vt_take_clipboard(vt, clip, sizeof(clip)));
    assert(strcmp(clip, "HOLA") == 0);
    assert(!vt_take_clipboard(vt, clip, sizeof(clip)));

    vt = make_vt(4, 20);
    const char* link_seq = "\x1b]8;;https://x" "\x07" "A" "\x1b]8;;" "\x07";
    vt_feed(vt, link_seq, strlen(link_seq));
    assert(strcmp(vt->hyperlink, "") == 0);
    puts("parity round3 OK");
}

static void test_mark_clears_rows(void) {
    Vt* vt = make_vt(3, 20);
    vt_feed(vt, "\x1b]9901;BYE\x07", strlen("\x1b]9901;BYE\x07"));
    assert(vt_mark_active(vt, 0));
    vt_feed(vt, "\x1b]9902\x07", strlen("\x1b]9902\x07"));
    assert(vt->dirty_rows[0]);
    assert(!vt_mark_active(vt, 0));
    puts("mark clears rows OK");
}

static void test_mark_moves_in_scrollback(void) {
    Vt* vt = make_vt(3, 20);
    vt_feed(vt, "\x1b]9901;MOVE\x07", strlen("\x1b]9901;MOVE\x07"));
    vt_feed(vt, "a\nb\nc\nd\ne\nf\n", strlen("a\nb\nc\nd\ne\nf\n"));
    vt_scroll(vt, 6);
    const char* frame = vt_render(vt);
    char* before = malloc(strlen(frame) + 1);
    assert(before != NULL);
    strcpy(before, frame);
    for (int i = 0; i < 10; i++) vt_tick(vt);
    assert(vt->dirty);
    const char* after = vt_render(vt);
    assert(strcmp(before, after) != 0);
    free(before);
    puts("mark moves in scrollback OK");
}

static void test_origin_save_restore(void) {
    Vt* vt = make_vt(10, 40);
    const char* seq = "\x1b[3;20r\x1b[?6h\x1b[1;1H\x1b[s"
                      "\x1b[?6l\x1b[2;1H\x1b[u";
    vt_feed(vt, seq, strlen(seq));
    assert(vt->origin);
    assert(vt_cursor_y(vt) == 2);
    puts("origin save/restore OK");
}

static void test_decrqss_literal_and_split(void) {
    Vt* vt = make_vt(4, 20);
    const char* literal = "\x1b[2J$x";
    vt_feed(vt, literal, strlen(literal));
    assert(vt_cell(vt, 0, 0) == '$');
    assert(vt_cell(vt, 0, 1) == 'x');

    vt = make_vt(4, 20);
    vt_feed(vt, "\x1b[r", 3);
    vt_feed(vt, "$q", 2);
    assert(strcmp(reply_buffer, "\x1b[0;2$y") == 0);

    const char* variants[] = {"\x1b[r$x", "\x1b[m$x", "\x1b[q$x"};
    for (unsigned int i = 0; i < 3; i++) {
        vt = make_vt(4, 20);
        vt_feed(vt, variants[i], strlen(variants[i]));
        assert(vt_cell(vt, 0, 0) == '$');
        assert(vt_cell(vt, 0, 1) == 'x');
    }
    puts("DECRQSS literal/split OK");
}

static void test_elements(void) {
    Vt* vt = make_vt(6, 60);
    reply_buffer[0] = '\0';

    vt_feed(vt, "\x1b]9905;https://x;ENLACE\x07", strlen("\x1b]9905;https://x;ENLACE\x07"));
    const char* frame = vt_render(vt);
    assert(strstr(frame, "ENLACE") != NULL);
    char host[600];
    assert(vt_take_link_host(vt, host, sizeof(host)));
    assert(strstr(host, "\x1b]8;;https://x") != NULL);
    // Solo el OSC8: si la etiqueta se pinta en el host, aparece en la
    // posición actual del cursor y corrompe filas del frame.
    assert(strstr(host, "ENLACE") == NULL);
    assert(vt_element_at(vt, 0, 0) >= 0);
    assert(vt_element_click(vt, 0, 0, 0));
    assert(reply_buffer[0] == '\0');  // el evento se queda en markterm
    char copied[64];
    assert(vt_take_clipboard(vt, copied, sizeof(copied)));
    assert(strcmp(copied, "https://x") == 0);
    assert(strcmp(vt->clipboard_sel, "c") == 0);
    assert(!vt_take_clipboard(vt, copied, sizeof(copied)));

    // Long url+label must still end with the OSC 8 reset.
    vt = make_vt(6, 60);
    char long_osc[700];
    int len = snprintf(long_osc, sizeof(long_osc),
                       "\x1b]9905;%s;%s\x07",
                       "https://example.com/aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
                       "Etiqueta larga con texto suficiente para desbordar el buffer de anuncio");
    vt_feed(vt, long_osc, (size_t)len);
    assert(vt_take_link_host(vt, host, sizeof(host)));
    assert(strstr(host, "\x1b]8;;\x07") != NULL);

    reply_buffer[0] = '\0';
    vt = make_vt(6, 60);
    vt_feed(vt, "\x1b]9907;1;50\x07", strlen("\x1b]9907;1;50\x07"));
    frame = vt_render(vt);
    assert(strstr(frame, "50%") != NULL);

    reply_buffer[0] = '\0';
    vt = make_vt(6, 60);
    vt_feed(vt, "\x1b]9908;2;OK\x07", strlen("\x1b]9908;2;OK\x07"));
    frame = vt_render(vt);
    assert(strstr(frame, "[ OK ]") != NULL);
    assert(vt_element_click(vt, 0, 1, 0));
    assert(reply_buffer[0] == '\0');

    vt = make_vt(6, 60);
    vt_feed(vt, "\x1b]9913;3;Titulo;Cuerpo\x07", strlen("\x1b]9913;3;Titulo;Cuerpo\x07"));
    frame = vt_render(vt);
    assert(strstr(frame, "> Titulo") != NULL);
    assert(vt_element_click(vt, 0, 0, 0));
    vt->force_redraw = true;
    frame = vt_render(vt);
    assert(strstr(frame, "v Titulo") != NULL);
    assert(strstr(frame, "Cuerpo") != NULL);  // cuerpo en su propia línea

    reply_buffer[0] = '\0';
    vt = make_vt(6, 60);
    vt_feed(vt, "\x1b]9911;4;Nombre:\x07", strlen("\x1b]9911;4;Nombre:\x07"));
    assert(vt_modal_active(vt));
    vt_modal_feed(vt, 'A');
    vt_modal_feed(vt, 'B');
    vt_modal_feed(vt, '\r');
    assert(!vt_modal_active(vt));
    assert(reply_buffer[0] == '\0');  // markterm owns the event, no OSC eco

    // Backspace en un modal borra el codepoint UTF-8 completo.
    vt = make_vt(6, 60);
    vt_feed(vt, "\x1b]9911;9;U:\x07", strlen("\x1b]9911;9;U:\x07"));
    vt_modal_feed(vt, 0xc3);
    vt_modal_feed(vt, 0xa9);
    assert(strcmp(vt->modal_value, "\xc3\xa9") == 0);
    vt_modal_feed(vt, 127);
    assert(vt->modal_value[0] == '\0');

    reply_buffer[0] = '\0';
    vt = make_vt(6, 60);
    vt_feed(vt, "\x1b]9912;5;Clave:\x07", strlen("\x1b]9912;5;Clave:\x07"));
    vt_modal_feed(vt, 'X');
    vt_modal_feed(vt, '\r');
    assert(reply_buffer[0] == '\0');

    reply_buffer[0] = '\0';
    vt = make_vt(6, 60);
    vt_feed(vt, "\x1b]9911;6;U:\x07", strlen("\x1b]9911;6;U:\x07"));
    vt_modal_feed(vt, 27);
    assert(!vt_modal_active(vt));
    assert(reply_buffer[0] == '\0');

    // UTF-8 labels decode to codepoints, not raw bytes.
    vt = make_vt(6, 60);
    vt_feed(vt, "\x1b]9908;7;\xc3\xa9X\x07", strlen("\x1b]9908;7;\xc3\xa9X\x07"));
    vt->force_redraw = true;
    frame = vt_render(vt);
    assert(strstr(frame, "\xc3\xa9") != NULL);
    assert(strstr(frame, "\xc3\x83\xc2\xa9") == NULL);

    // Disabled button does not emit a click reply.
    reply_buffer[0] = '\0';
    vt = make_vt(6, 60);
    vt_feed(vt, "\x1b]9908;8;OFF\x07\x1b]9909;8;0\x07",
            strlen("\x1b]9908;8;OFF\x07\x1b]9909;8;0\x07"));
    assert(!vt_element_click(vt, 0, 0, 0));
    assert(reply_buffer[0] == '\0');

    // Overlap: the visible (last registered) element wins the click.
    reply_buffer[0] = '\0';
    vt = make_vt(6, 60);
    vt_feed(vt, "\x1b]9908;1;A\x07\x1b]9908;2;B\x07",
            strlen("\x1b]9908;1;A\x07\x1b]9908;2;B\x07"));
    assert(vt_element_click(vt, 0, 0, 0));
    assert(reply_buffer[0] == '\0');
    puts("elements OK");
}

static void test_event_rendering(void) {
    Vt* vt = make_vt(6, 60);
    vt_feed(vt, "\x1b]9913;3;Resumen;cuerpo\x07",
            strlen("\x1b]9913;3;Resumen;cuerpo\x07"));
    assert(vt_element_click(vt, 0, 0, 0));
    vt->force_redraw = true;
    const char* frame = vt_render(vt);
    assert(strstr(frame, "DETALLES 3: expandido") != NULL);

    assert(vt_element_click(vt, 0, 0, 0));
    vt->force_redraw = true;
    frame = vt_render(vt);
    assert(strstr(frame, "DETALLES 3: plegado") != NULL);
    assert(strstr(frame, "DEDETALLES") == NULL);
    assert(strstr(frame, "expandido") == NULL);

    vt = make_vt(6, 60);
    vt_feed(vt, "\x1b]9908;7;P;caf\xc3\xa9\x07",
            strlen("\x1b]9908;7;P;caf\xc3\xa9\x07"));
    assert(vt_element_click(vt, 0, 0, 0));
    vt->force_redraw = true;
    frame = vt_render(vt);
    assert(strstr(frame, "caf\xc3\xa9") != NULL);
    assert(strstr(frame, "caf\xc3\x83\xc2\xa9") == NULL);
    puts("event rendering OK");
}

static void test_event_after_scroll(void) {
    Vt* vt = make_vt(6, 60);
    vt_feed(vt, "\x1b]9905;https://example.com/aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa;L\x07",
            strlen("\x1b]9905;https://example.com/aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa;L\x07"));
    assert(vt_element_click(vt, 0, 0, 0));  // evento largo, col≈0

    vt_feed(vt, "\n\n\n\n\n\n\n\n", 8);     // scroll: cambia el line_id de la fila
    vt_feed(vt, "ABCDEFGHIJ\n", 11);
    vt_feed(vt, "\x1b]9908;7;B;corto\x07",
            strlen("\x1b]9908;7;B;corto\x07"));
    int row = vt->cy;
    assert(vt_element_click(vt, row, 0, 0));
    vt->force_redraw = true;
    const char* frame = vt_render(vt);
    assert(strstr(frame, "ABCDEFGHIJ") != NULL);
    assert(strstr(frame, "BOTON 7: corto") != NULL);
    puts("event after scroll OK");
}

static void test_new_elements(void) {
    Vt* vt = make_vt(10, 60);

    vt_feed(vt, "\x1b]9915;1;A;toast|OK|40;0\x07",
            strlen("\x1b]9915;1;A;toast|OK|40;0\x07"));
    assert(vt_element_click(vt, 0, 0, 0));
    assert(vt->marks[0].value == 1);
    assert(vt->marks[1].active && vt->marks[1].kind == EL_TOAST);

    vt = make_vt(10, 60);
    vt_feed(vt, "\x1b]9920;2;V;50;100\x07",
            strlen("\x1b]9920;2;V;50;100\x07"));
    assert(vt_element_click(vt, 0, 8, 0));
    assert(vt->marks[0].value > 50);

    vt = make_vt(10, 60);
    vt_feed(vt, "\x1b]9917;3;A|B;uno|dos;0\x07",
            strlen("\x1b]9917;3;A|B;uno|dos;0\x07"));
    assert(vt_element_click(vt, 0, 7, 0));
    assert(vt->marks[0].value == 1);

    vt = make_vt(10, 60);
    vt_feed(vt, "\x1b]9919;4;H1|H2;r1a|r1b;r2a|r2b\x07",
            strlen("\x1b]9919;4;H1|H2;r1a|r1b;r2a|r2b\x07"));
    vt->force_redraw = true;
    {
        const char* table_frame = vt_render(vt);
        assert(strstr(table_frame, "> r1a|r1b") != NULL);  // sin fila vacía
    }
    assert(vt_element_click(vt, 0, 0, 0));
    assert(vt->marks[0].value == 1);

    vt = make_vt(10, 60);
    vt_feed(vt, "\x1b]9916;5;Color;Rojo|Verde|Azul;0\x07",
            strlen("\x1b]9916;5;Color;Rojo|Verde|Azul;0\x07"));
    assert(vt_element_click(vt, 0, 2, 0));
    assert(vt_modal_active(vt));
    vt_modal_feed(vt, '2');
    vt_modal_feed(vt, '\r');
    assert(!vt_modal_active(vt));
    assert(vt->marks[0].value == 1);

    // La selección actual se siembra al abrir y sobrevive a Enter.
    vt = make_vt(10, 60);
    vt_feed(vt, "\x1b]9916;5;Color;Rojo|Verde|Azul;2\x07",
            strlen("\x1b]9916;5;Color;Rojo|Verde|Azul;2\x07"));
    assert(vt->marks[0].value == 2);
    assert(vt_element_click(vt, 0, 2, 0));
    assert(vt->modal_sel == 2);
    vt_modal_feed(vt, '\r');
    assert(vt->marks[0].value == 2);

    // Índice fuera de rango se normaliza sin crash.
    vt = make_vt(10, 60);
    vt_feed(vt, "\x1b]9916;5;X;a|b;99\x07",
            strlen("\x1b]9916;5;X;a|b;99\x07"));
    assert(vt->marks[0].value == 0);

    // Expiry satura en INT_MAX sin desbordamiento firmado.
    vt = make_vt(10, 60);
    vt->ticks = INT_MAX - 5;
    vt_feed(vt, "\x1b]9918;6;Aviso;400\x07",
            strlen("\x1b]9918;6;Aviso;400\x07"));
    assert(vt->marks[0].expiry == INT_MAX);
    vt_tick(vt);
    (void)vt_render(vt);

    // Un clic sobre el toast no activa el elemento que hay debajo.
    vt = make_vt(10, 60);
    vt_feed(vt, "\n\n\n\n\n\n\x1b]9908;9;B;X\x07",
            strlen("\n\n\n\n\n\n\x1b]9908;9;B;X\x07"));
    int toast_row = vt_cursor_y(vt);
    vt_feed(vt, "\x1b]9918;6;Aviso;400\x07",
            strlen("\x1b]9918;6;Aviso;400\x07"));
    // Sin render previo: la geometría se calcula al vuelo.
    assert(vt->toast_h == 0);
    assert(vt_element_click(vt, toast_row, 55, 0));
    assert(vt->marks[0].value == 1);  // botón intacto

    vt = make_vt(10, 60);
    vt_feed(vt, "\x1b]9918;6;Aviso;3\x07",
            strlen("\x1b]9918;6;Aviso;3\x07"));
    const char* frame = vt_render(vt);
    assert(strstr(frame, "\xe2\x95\xad") != NULL);  // caja del toast
    for (int i = 0; i < 4; i++) vt_tick(vt);
    frame = vt_render(vt);
    assert(strstr(frame, "\xe2\x95\xad") == NULL);

    // Sin toast, toast_id 0 no debe resolver al <mark> de id 0 y pintar una
    // caja fantasma en el primer frame (ticks 0).
    vt = make_vt(10, 60);
    vt_feed(vt, "\x1b]9901;MARK\x07", strlen("\x1b]9901;MARK\x07"));
    frame = vt_render(vt);
    assert(strstr(frame, "MARK") != NULL);
    assert(strstr(frame, "\xe2\x95\xad") == NULL);
    puts("new elements OK");
}

static void test_sparkline_and_hit_widths(void) {
    Vt* vt = make_vt(10, 60);
    vt_feed(vt, "\x1b]9936;51;CPU;0,50,100;100\x07",
            strlen("\x1b]9936;51;CPU;0,50,100;100\x07"));
    VtMark* spark = find_element(vt, 51);
    assert(spark != NULL && spark->kind == EL_SPARKLINE);
    assert(spark->value == 100 && spark->max == 100);
    assert(strcmp(spark->body, "0,50,100") == 0);
    vt->force_redraw = true;
    const char* frame = vt_render(vt);
    assert(strstr(frame, "CPU") != NULL);
    assert(strstr(frame, "\xe2\x96\x81") != NULL);  // ▁
    assert(strstr(frame, "100%") != NULL);
    // CPU + espacio + 3 muestras + " 100%" = 12 celdas.
    assert(vt_element_at(vt, 0, 11) == 0);
    assert(vt_element_at(vt, 0, 12) == -1);
    assert(vt_element_click(vt, 0, 0, 0));
    vt->force_redraw = true;
    frame = vt_render(vt);
    assert(strstr(frame, "SPARKLINE 51: 100%") != NULL);

    vt_feed(vt, "\x1b]9929;sparkpush|51|20\x07",
            strlen("\x1b]9929;sparkpush|51|20\x07"));
    assert(strcmp(spark->body, "0,50,100,20") == 0);
    assert(spark->value == 20);
    vt_feed(vt, "\x1b]9929;sparkset|51|100,0\x07",
            strlen("\x1b]9929;sparkset|51|100,0\x07"));
    assert(strcmp(spark->body, "100,0") == 0);
    assert(spark->value == 0);

    // Valores fuera de rango y max inválido se normalizan.
    vt = make_vt(10, 60);
    vt_feed(vt, "\x1b]9936;52;X;150,-5;0\x07",
            strlen("\x1b]9936;52;X;150,-5;0\x07"));
    spark = find_element(vt, 52);
    assert(spark != NULL && spark->max == 100);
    assert(strcmp(spark->body, "100,0") == 0);

    // La unidad opcional muestra el valor real (p. ej. 240ms), no un %.
    vt = make_vt(10, 60);
    vt_feed(vt, "\x1b]9936;53;Lat;12,240;1000;ms\x07",
            strlen("\x1b]9936;53;Lat;12,240;1000;ms\x07"));
    spark = find_element(vt, 53);
    assert(spark != NULL && spark->value == 240);
    assert(strcmp(spark->unit, "ms") == 0);
    vt->force_redraw = true;
    frame = vt_render(vt);
    assert(strstr(frame, "240ms") != NULL);
    assert(vt_element_click(vt, 0, 0, 0));
    vt->force_redraw = true;
    frame = vt_render(vt);
    assert(strstr(frame, "SPARKLINE 53: 240ms") != NULL);

    // El hit-test de tabla/slider/select cubre solo lo dibujado.
    vt = make_vt(10, 60);
    vt_feed(vt, "\x1b]9919;4;H1|H2;r1a|r1b;r2a|r2b\x07",
            strlen("\x1b]9919;4;H1|H2;r1a|r1b;r2a|r2b\x07"));
    assert(vt_element_at(vt, 0, 28) >= 0);
    assert(vt_element_at(vt, 0, 29) == -1);

    vt = make_vt(10, 60);
    vt_feed(vt, "\x1b]9920;2;Volumen;50;100\x07",
            strlen("\x1b]9920;2;Volumen;50;100\x07"));
    assert(vt_element_at(vt, 0, 29) >= 0);
    assert(vt_element_at(vt, 0, 30) == -1);

    vt = make_vt(10, 60);
    vt_feed(vt, "\x1b]9916;5;Color;Rojo|Verde;0\x07",
            strlen("\x1b]9916;5;Color;Rojo|Verde;0\x07"));
    assert(vt_element_at(vt, 0, 16) >= 0);
    assert(vt_element_at(vt, 0, 17) == -1);
    puts("sparkline and hit widths OK");
}

static void test_spinner_animation(void) {
    Vt* vt = make_vt(6, 60);
    vt_feed(vt, "\x1b]9938;41;Cargando\x07",
            strlen("\x1b]9938;41;Cargando\x07"));
    VtMark* sp = find_element(vt, 41);
    assert(sp != NULL && sp->kind == EL_SPINNER);
    assert(strcmp(sp->text, "Cargando") == 0);
    assert(sp->value == VT_SPINNER_BRAILLE && sp->pos == 0);
    vt->force_redraw = true;
    const char* frame = vt_render(vt);
    assert(strstr(frame, "\xe2\xa0\x8b Cargando") != NULL);  // ⠋ Cargando

    // Un frame cada 4 ticks (40 ticks por segundo).
    for (int i = 0; i < 3; i++) vt_tick(vt);
    assert(sp->pos == 0);
    vt_tick(vt);
    assert(sp->pos == 1);
    vt->force_redraw = true;
    frame = vt_render(vt);
    assert(strstr(frame, "\xe2\xa0\x99 Cargando") != NULL);  // ⠙ Cargando

    // El hit-test cubre frame + espacio + etiqueta: 10 celdas.
    assert(vt_element_at(vt, 0, 9) >= 0);
    assert(vt_element_at(vt, 0, 10) == -1);
    assert(vt_element_click(vt, 0, 0, 0));  // estático: consume el clic

    // Estilos alternativos y nombre desconocido (vuelve a braille).
    vt = make_vt(6, 60);
    vt_feed(vt, "\x1b]9938;42;Linea;line\x07",
            strlen("\x1b]9938;42;Linea;line\x07"));
    VtMark* line = find_element(vt, 42);
    assert(line != NULL && line->value == VT_SPINNER_LINE);
    vt->force_redraw = true;
    frame = vt_render(vt);
    assert(strstr(frame, "| Linea") != NULL);
    line->pos = 3;
    vt->force_redraw = true;
    frame = vt_render(vt);
    assert(strstr(frame, "\\ Linea") != NULL);

    vt = make_vt(6, 60);
    vt_feed(vt, "\x1b]9938;43;Raro;nope\x07",
            strlen("\x1b]9938;43;Raro;nope\x07"));
    VtMark* rare = find_element(vt, 43);
    assert(rare != NULL && rare->value == VT_SPINNER_BRAILLE);
    puts("spinner animation OK");
}

static void test_menu_and_list(void) {
    // <menu>: items etiqueta=accion separados por ~.
    Vt* vt = make_vt(10, 60);
    vt_feed(vt, "\x1b]9939;61;Acciones;Abrir=toast|Abierto|60"
                "~Cerrar=toast|Cerrado|60;0\x07",
            strlen("\x1b]9939;61;Acciones;Abrir=toast|Abierto|60"
                   "~Cerrar=toast|Cerrado|60;0\x07"));
    VtMark* menu = find_element(vt, 61);
    assert(menu != NULL && menu->kind == EL_MENU);
    assert(menu_count(menu) == 2);
    char label[VT_MARK_TEXT];
    char action[VT_MARK_TEXT];
    assert(menu_item(menu, 1, label, sizeof(label), action, sizeof(action)));
    assert(strcmp(label, "Cerrar") == 0 && strcmp(action, "toast|Cerrado|60") == 0);
    vt->force_redraw = true;
    const char* frame = vt_render(vt);
    assert(strstr(frame, "Acciones: Abrir") != NULL);
    assert(strstr(frame, "\xe2\x96\xbe") != NULL);  // ▾

    // Clic en el menú: desplegable flotante; Enter ejecuta la acción del ítem.
    assert(vt_element_click(vt, 0, 1, 0));
    assert(vt_modal_active(vt) && vt->modal_kind == EL_MENU);
    frame = vt_render(vt);
    assert(strstr(frame, "Menu: Acciones") != NULL);
    assert(strstr(frame, "Cerrar") != NULL);
    vt_modal_feed(vt, '\r');
    assert(!vt_modal_active(vt));
    assert(menu->value == 0);
    frame = vt_render(vt);
    assert(strstr(frame, "Abierto") != NULL);  // toast del ítem

    // Flechas dentro del desplegable y segunda acción.
    assert(vt_element_click(vt, 0, 1, 0));
    vt_modal_move(vt, 1);
    assert(vt->modal_sel == 1);
    vt_modal_feed(vt, '\r');
    assert(menu->value == 1);
    vt->force_redraw = true;  // el render diferencial no reescribe letras iguales
    frame = vt_render(vt);
    assert(strstr(frame, "Cerrado") != NULL);

    // <list>: bloque multilínea insertado bajo la cabecera.
    vt = make_vt(10, 60);
    vt_feed(vt, "\x1b]9940;62;Servidores;web-1|web-2|db-1;0;2\x07",
            strlen("\x1b]9940;62;Servidores;web-1|web-2|db-1;0;2\x07"));
    VtMark* list = find_element(vt, 62);
    assert(list != NULL && list->kind == EL_LIST);
    assert(list->max == 2 && list->value == 0 && list->pos == 0);
    frame = vt_render(vt);
    assert(strstr(frame, "Servidores: web-1") != NULL);
    // "  web-1" escrito como texto VT real en la fila siguiente.
    assert(vt_cell(vt, 1, 2) == 'w');
    assert(vt_cell(vt, 1, 6) == '1');
    // El hit-test cubre las filas del bloque.
    assert(vt_element_at(vt, 1, 0) >= 0);
    assert(vt_element_at(vt, 2, 4) >= 0);
    assert(vt_element_at(vt, 3, 0) == -1);

    assert(vt_element_click(vt, 2, 3, 0));  // segunda fila
    assert(list->value == 1);
    vt->force_redraw = true;
    frame = vt_render(vt);
    assert(strstr(frame, "Servidores: web-2") != NULL);

    // Scroll por acción: la ventana de 2 filas avanza una posición.
    vt_feed(vt, "\x1b]9929;listscroll|62|1\x07",
            strlen("\x1b]9929;listscroll|62|1\x07"));
    assert(list->pos == 1);
    assert(vt_cell(vt, 1, 2) == 'w' && vt_cell(vt, 1, 4) == 'b');  // web-2
    vt_feed(vt, "\x1b]9929;list|62|2\x07", strlen("\x1b]9929;list|62|2\x07"));
    assert(list->value == 2);
    puts("menu and list OK");
}

static void test_keyboard_focus(void) {
    Vt* vt = make_vt(8, 60);
    vt_feed(vt, "\x1b]9908;1;Uno;toast|UNO|40\x07",
            strlen("\x1b]9908;1;Uno;toast|UNO|40\x07"));
    vt_feed(vt, "\n\x1b]9908;2;Dos;toast|DOS|40\x07",
            strlen("\n\x1b]9908;2;Dos;toast|DOS|40\x07"));
    assert(!vt_focus_active(vt));
    vt_focus_toggle(vt);
    assert(vt_focus_active(vt));
    assert(vt->marks[vt->focus_index].id == 1);
    vt->force_redraw = true;
    const char* focused = vt_render(vt);
    assert(strstr(focused, "\x1b[4m") != NULL);  // foco subrayado
    assert(vt_focus_step(vt, 1));
    assert(vt->marks[vt->focus_index].id == 2);
    assert(vt_focus_activate(vt));
    VtMark* toast = find_element(vt, vt->toast_id);
    assert(toast != NULL && strcmp(toast->text, "DOS") == 0);
    vt_focus_clear(vt);
    assert(!vt_focus_active(vt));
    puts("keyboard focus OK");
}

static void test_details_in_scrollback(void) {
    Vt* vt = make_vt(8, 40);
    vt_feed(vt, "\x1b]9913;3;V;u~w\x07", strlen("\x1b]9913;3;V;u~w\x07"));
    vt_feed(vt, "\n\n\n\n\n", 5);
    vt->view = 2;
    int vrow = -1;
    for (int r = 0; r < 8; r++) {
        int i = vt_element_at(vt, r, 0);
        if (i >= 0 && vt->marks[i].kind == EL_DETAILS) { vrow = r; break; }
    }
    assert(vrow >= 0);
    assert(vt_element_click(vt, vrow, 0, 0));
    assert(vt->view == 0);
    VtMark* d = &vt->marks[0];
    assert(d->value == 1 && d->max == 2);
    vt->force_redraw = true;
    const char* frame = vt_render(vt);
    assert(strstr(frame, "u") != NULL);
    assert(strstr(frame, "w") != NULL);
    puts("details in scrollback OK");
}

static void test_edit_utf8_and_action_once(void) {
    Vt* vt = make_vt(8, 60);
    vt_feed(vt, "\x1b]9931;8;C;;x\x07", strlen("\x1b]9931;8;C;;x\x07"));
    assert(vt_element_click(vt, 0, 1, 0));
    vt_edit_feed(vt, 'a');
    vt_edit_feed(vt, 0xc3);
    vt_edit_feed(vt, 0xa9);  // é
    assert(strcmp(vt->marks[0].body, "a\xc3\xa9") == 0);
    vt_edit_feed(vt, '\b');
    assert(strcmp(vt->marks[0].body, "a") == 0);
    const char* frame = vt_render(vt);
    assert(strstr(frame, "a") != NULL);
    assert(strstr(frame, "\xc3\x9f") == NULL);  // sin ß fantasma

    // body y action no deben ejecutarse dos veces.
    vt = make_vt(8, 60);
    vt_feed(vt, "\x1b]9928;5;M;0;100\x07",
            strlen("\x1b]9928;5;M;0;100\x07"));
    vt_feed(vt, "\x1b]9915;1;X;meteradd|5|10;0\x07",
            strlen("\x1b]9915;1;X;meteradd|5|10;0\x07"));
    vt_feed(vt, "\x1b]9929;1;meteradd|5|10\x07",
            strlen("\x1b]9929;1;meteradd|5|10\x07"));
    assert(vt_element_click(vt, 0, 1, 0));
    assert(vt->marks[0].value == 10);
    puts("edit UTF-8 and action once OK");
}

static void test_edittext_and_theme(void) {
    Vt* vt = make_vt(8, 60);
    vt_feed(vt, "\x1b]9931;8;Nombre;;toast|Guardado|40\x07",
            strlen("\x1b]9931;8;Nombre;;toast|Guardado|40\x07"));
    assert(vt_element_click(vt, 0, 1, 0));
    assert(vt_edit_active(vt));
    vt_edit_feed(vt, 'A');
    vt_edit_feed(vt, 'B');
    assert(strcmp(vt->marks[0].body, "AB") == 0);
    vt_edit_feed(vt, '\r');
    assert(!vt_edit_active(vt));
    assert(vt->toast_id > 0);

    vt = make_vt(8, 60);
    vt_feed(vt, "\x1b]9930;1\x07", strlen("\x1b]9930;1\x07"));
    const char* frame = vt_render(vt);
    assert(strstr(frame, "\x1b[38;2;30;30;35m") != NULL);
    vt_feed(vt, "\x1b]9903\x07", strlen("\x1b]9903\x07"));
    vt->force_redraw = true;
    frame = vt_render(vt);
    // HR con tema: fg negro explícito sobre bg blanco, sin DEF_FG.
    assert(strstr(frame, "\x1b[38;2;0;0;0m") != NULL);
    vt_feed(vt, "\x1b]9930;0\x07", strlen("\x1b]9930;0\x07"));
    vt->force_redraw = true;
    frame = vt_render(vt);
    assert(strstr(frame, "\x1b[39m") != NULL);
    puts("edittext and theme OK");
}

static void test_radio_and_meter_edges(void) {
    Vt* vt = make_vt(6, 60);
    vt_feed(vt, "\x1b]9923;1;Aho|Manana|Nino;1\x07",
            strlen("\x1b]9923;1;Aho|Manana|Nino;1\x07"));
    assert(vt->marks[0].value == 1);  // la selección inicial se respeta
    const char* names[] = {"Aho", "Manana", "Nino"};
    int widths[3];
    for (int i = 0; i < 3; i++) widths[i] = 6 + (int)strlen(names[i]);
    int col = 0;
    for (int i = 0; i < 3; i++) {
        assert(vt_element_click(vt, 0, col, 0));
        assert(vt->marks[0].value == i);
        col += widths[i];
    }

    vt = make_vt(6, 60);
    vt_feed(vt, "\x1b]9928;9;CPU;2000000000;2000000000\x07",
            strlen("\x1b]9928;9;CPU;2000000000;2000000000\x07"));
    const char* frame = vt_render(vt);
    assert(strstr(frame, "100%") != NULL);
    puts("radio and meter edges OK");
}

static void test_auto_ids_are_unique(void) {
    Vt* vt = make_vt(6, 60);
    vt_feed(vt, "\x1b]9907;100000;50\x07",
            strlen("\x1b]9907;100000;50\x07"));
    vt_feed(vt, "\x1b]9921;80\x07", strlen("\x1b]9921;80\x07"));
    int a = -1, b = -1;
    for (int i = 0; i < VT_MAX_MARKS; i++) {
        if (!vt->marks[i].active || vt->marks[i].kind != EL_PROGRESS) continue;
        if (a < 0) a = i;
        else if (b < 0) b = i;
    }
    assert(a >= 0 && b >= 0);
    assert(vt->marks[a].id != vt->marks[b].id);
    vt_feed(vt, "\x1b]9922;100000;90\x07",
            strlen("\x1b]9922;100000;90\x07"));
    assert(vt->marks[a].value == 90);
    assert(vt->marks[b].value == 80);
    (void)vt_render(vt);

    // Saturación: con INT_MAX ocupado, busca un id libre hacia abajo.
    vt = make_vt(6, 60);
    vt->next_auto_id = INT_MAX;
    vt_feed(vt, "\x1b]9907;2147483647;50\x07",
            strlen("\x1b]9907;2147483647;50\x07"));
    vt_feed(vt, "\x1b]9921;80\x07", strlen("\x1b]9921;80\x07"));
    int found = 0;
    for (int i = 0; i < VT_MAX_MARKS; i++) {
        if (vt->marks[i].active && vt->marks[i].kind == EL_PROGRESS) found++;
    }
    assert(found == 2);
    assert(vt->marks[0].id != vt->marks[1].id);
    puts("auto ids are unique OK");
}

static void test_details_at_bottom(void) {
    Vt* vt = make_vt(24, 60);
    vt_feed(vt, "\x1b[24;1H", strlen("\x1b[24;1H"));
    vt_feed(vt, "\x1b]9908;1;B;details|20|M|a~b~c\x07",
            strlen("\x1b]9908;1;B;details|20|M|a~b~c\x07"));
    assert(vt_element_click(vt, 23, 0, 0));
    VtMark* d = NULL;
    for (int i = 0; i < VT_MAX_MARKS; i++) {
        if (vt->marks[i].active && vt->marks[i].kind == EL_DETAILS) {
            d = &vt->marks[i];
            break;
        }
    }
    assert(d != NULL);
    assert(d->row >= 0 && d->row < vt->rows);
    assert(vt_element_at(vt, d->row, 0) >= 0);
    // El botón de la última fila no queda huérfano: sigue alcanzable.
    bool button_alive = false;
    for (int r = 0; r < vt->rows; r++) {
        int i = vt_element_at(vt, r, 0);
        if (i >= 0 && vt->marks[i].kind == EL_BUTTON) button_alive = true;
    }
    assert(button_alive);
    assert(vt_element_click(vt, d->row, 0, 0));   // desplegar
    assert(d->value == 1 && d->max > 0);
    assert(vt_element_click(vt, d->row, 0, 0));  // plegar
    assert(d->value == 0 && d->max == 0);
    (void)vt_render(vt);
    puts("details at bottom OK");
}

static void test_modal_action_keeps_cursor_row(void) {
    Vt* vt = make_vt(8, 60);
    vt_feed(vt, "\x1b]9908;3;D;dialog|5|P?\x07",
            strlen("\x1b]9908;3;D;dialog|5|P?\x07"));
    int row = vt_cursor_y(vt);
    assert(vt_element_click(vt, row, 0, 0));
    assert(vt_modal_active(vt));     // la acción dialog| sí se ejecutó
    assert(vt_cursor_y(vt) == row);  // el modal es overlay, no avanza fila
    vt_modal_feed(vt, 'A');
    vt_modal_feed(vt, '\r');
    assert(vt_cursor_y(vt) == row);
    (void)vt_render(vt);
    puts("modal action keeps cursor row OK");
}

static void test_events_off_by_default(void) {
    Vt* vt = make_vt(6, 60);
    vt->events_enabled = false;
    vt_feed(vt, "\x1b]9908;7;corto;C\x07",
            strlen("\x1b]9908;7;corto;C\x07"));
    const char* frame = vt_render(vt);
    assert(strstr(frame, "corto") != NULL);  // el elemento sigue dibujado
    assert(vt_element_click(vt, 0, 0, 0));
    vt->force_redraw = true;
    frame = vt_render(vt);
    assert(strstr(frame, "BOTON") == NULL);  // sin log del evento
    puts("events off by default OK");
}

static void test_dump_json(void) {
    Vt* vt = make_vt(4, 20);
    vt_feed(vt, "\x1b]9908;7;Go;toast|ok|40\x07", strlen("\x1b]9908;7;Go;toast|ok|40\x07"));
    char* json = vt_dump_json(vt);
    assert(json != NULL);
    assert(strstr(json, "\"rows\":4") != NULL);
    assert(strstr(json, "\"kind\":\"button\"") != NULL);
    assert(strstr(json, "\"id\":7") != NULL);
    assert(strstr(json, "\"text\":\"Go\"") != NULL);
    assert(strstr(json, "\"cells\":[") != NULL);
    assert(strstr(json, "\"cp\":") != NULL);
    assert(strstr(json, "\"attr\":") != NULL);
    free(json);
    puts("dump json OK");
}

static void test_action_chains(void) {
    Vt* vt = make_vt(8, 60);
    vt_feed(vt, "\x1b]9908;1;B;mark|A\\+B\x07",
            strlen("\x1b]9908;1;B;mark|A\\+B\x07"));
    assert(vt_element_click(vt, vt_cursor_y(vt), 0, 0));
    vt->force_redraw = true;
    const char* frame = vt_render(vt);
    assert(strstr(frame, "A+B") != NULL);

    vt_feed(vt, "\n\x1b]9908;2;L;link|https://h/?q=1\\+2|L\x07",
            strlen("\n\x1b]9908;2;L;link|https://h/?q=1\\+2|L\x07"));
    assert(vt_element_click(vt, vt_cursor_y(vt), 0, 0));
    bool found = false;
    for (int i = 0; i < VT_MAX_MARKS; i++) {
        if (vt->marks[i].active && vt->marks[i].kind == EL_LINK &&
            strstr(vt->marks[i].url, "?q=1+2") != NULL) {
            found = true;
        }
    }
    assert(found);

    vt = make_vt(8, 60);
    vt_feed(vt, "\x1b]9908;3;D;dialog|5|Pregunta?\x07",
            strlen("\x1b]9908;3;D;dialog|5|Pregunta?\x07"));
    assert(vt_element_click(vt, vt_cursor_y(vt), 0, 0));
    assert(vt_modal_active(vt));
    vt_feed(vt, "\n\x1b]9908;4;C;close|5\x07",
            strlen("\n\x1b]9908;4;C;close|5\x07"));
    assert(vt_element_click(vt, vt_cursor_y(vt), 0, 0));
    assert(!vt_modal_active(vt));
    puts("action chains OK");
}

static void test_floating_modal_cleanup(void) {
    Vt* vt = make_vt(5, 40);
    // Col 10 cae dentro de la caja (left=5, w=30); col 0 queda en el telón.
    vt_feed(vt, "\n\n          e\xcc\x81", strlen("\n\n          e\xcc\x81"));
    const char* before = vt_render(vt);
    assert(strstr(before, "\xcc\x81") != NULL);

    const char* open = "\x1b]9912;7;Pregunta?\x07";
    vt_feed(vt, open, strlen(open));
    const char* frame = vt_render(vt);
    assert(strstr(frame, "\xe2\x95\xad") != NULL);   // ╭ de la caja
    assert(strstr(frame, "\xcc\x81") == NULL);       // combining no se filtra

    vt_modal_feed(vt, '\r');
    frame = vt_render(vt);
    assert(strstr(frame, "\xe2\x95\xad") == NULL);   // sin residuo
    assert(strstr(frame, "\xe2\x95\xb0") == NULL);   // ╰
    assert(strstr(frame, "Pregunta?") == NULL);      // sin versión inline
    puts("floating modal cleanup OK");
}

static void test_element_styles(void) {
    Vt* vt = make_vt(8, 60);

    // Estilo pendiente: colores con nombre y hexadecimal, y atributos SGR.
    vt_feed(vt, "\x1b]9932;sky;navy;bold,underline\x07",
            strlen("\x1b]9932;sky;navy;bold,underline\x07"));
    vt_feed(vt, "\x1b]9908;1;Go\x07", strlen("\x1b]9908;1;Go\x07"));
    VtMark* button = find_element(vt, 1);
    assert(button != NULL);
    assert(button->style.mask == (VT_STYLE_FG | VT_STYLE_BG | VT_STYLE_ATTR));
    assert(button->style.fg[0] == 56 && button->style.fg[1] == 189);
    assert(button->style.bg[0] == 30 && button->style.bg[2] == 138);
    assert(button->style.attr & VT_ATTR_BOLD);
    assert(button->style.attr & VT_ATTR_UNDER);
    const char* frame = vt_render(vt);
    assert(strstr(frame, "\x1b[38;2;56;189;248m") != NULL);
    assert(strstr(frame, "\x1b[48;2;30;58;138m") != NULL);

    // Cambio por id: '-' conserva el canal previo.
    vt_feed(vt, "\x1b]9933;1;green;-;italic\x07",
            strlen("\x1b]9933;1;green;-;italic\x07"));
    assert(button->style.mask == (VT_STYLE_FG | VT_STYLE_BG | VT_STYLE_ATTR));
    assert(button->style.fg[0] == 74 && button->style.fg[1] == 222);
    assert(button->style.bg[0] == 30);
    assert(button->style.attr == VT_ATTR_ITALIC);

    // La acción `style` pasa por el mismo dispatcher que los clics.
    vt_feed(vt, "\x1b]9929;1;style|1|red|ink|bold\x07",
            strlen("\x1b]9929;1;style|1|red|ink|bold\x07"));
    assert(vt_element_click(vt, 0, 1, 0));
    assert(button->style.fg[0] == 248 && button->style.fg[2] == 113);
    assert(button->style.bg[0] == 2 && button->style.bg[2] == 23);

    // Reset del estilo pendiente y color hexadecimal en un separador.
    vt_feed(vt, "\x1b]9932;reset\x07", strlen("\x1b]9932;reset\x07"));
    vt_feed(vt, "\x1b]9903\x07", strlen("\x1b]9903\x07"));
    assert(vt->marks[1].style.mask == 0);
    vt_feed(vt, "\x1b]9932;-;#ff00ff;none\x07",
            strlen("\x1b]9932;-;#ff00ff;none\x07"));
    vt_feed(vt, "\x1b]9903\x07", strlen("\x1b]9903\x07"));
    assert(vt->marks[2].style.bg[0] == 255 && vt->marks[2].style.bg[1] == 0);
    vt->force_redraw = true;
    frame = vt_render(vt);
    assert(strstr(frame, "\x1b[48;2;255;0;255m") != NULL);
    puts("element styles OK");
}

static void test_text_element(void) {
    Vt* vt = make_vt(6, 40);
    const char* osc =
        "\x1b]9932;sky;#0f172a;bold\x07"
        "\x1b]9927;1\x07"
        "\x1b]9934;7;Hola mundo\x07";
    vt_feed(vt, osc, strlen(osc));
    VtMark* text = find_element(vt, 7);
    assert(text != NULL);
    assert(text->kind == EL_TEXT);
    assert(text->group == 1);
    assert(strcmp(text->text, "Hola mundo") == 0);
    assert(vt_element_click(vt, 0, 2, 0));  // consume el clic sin efecto

    vt->force_redraw = true;
    const char* frame = vt_render(vt);
    assert(strstr(frame, "Hola mundo") != NULL);
    assert(strstr(frame, "\x1b[48;2;15;23;42m") != NULL);

    // Mismo id: actualiza la etiqueta en su línea, no crea otra.
    vt_feed(vt, "\x1b]9934;7;Adios\x07", strlen("\x1b]9934;7;Adios\x07"));
    vt->force_redraw = true;
    frame = vt_render(vt);
    assert(strstr(frame, "Adios") != NULL);
    assert(strstr(frame, "Hola mundo") == NULL);
    puts("text element OK");
}

static void write_test_ppm(const char* path, const unsigned char* pixels) {
    FILE* f = fopen(path, "wb");
    assert(f != NULL);
    assert(fputs("P6\n2 4\n255\n", f) >= 0);
    assert(fwrite(pixels, 1, 2 * 4 * 3, f) == 2 * 4 * 3);
    fclose(f);
}

static void test_image_element(void) {
    const char* path = "/tmp/markterm-test-image.ppm";
    // Dos píxeles de ancho por cuatro de alto: dos filas de celdas con
    // medios bloques (rojo/verde arriba, azul/blanco abajo).
    const unsigned char pixels[2 * 4 * 3] = {
        255, 0, 0,   0, 255, 0,
        0, 255, 0,   255, 0, 0,
        0, 0, 255,   255, 255, 255,
        255, 255, 255, 0, 0, 255,
    };
    write_test_ppm(path, pixels);

    Vt* vt = make_vt(8, 40);
    char seq[256];
    snprintf(seq, sizeof(seq), "\x1b]9937;77;Foto;%s\x07", path);
    vt_feed(vt, seq, strlen(seq));
    VtMark* m = find_element(vt, 77);
    assert(m != NULL && m->kind == EL_IMAGE);
    assert(m->active && m->image_w == 2 && m->image_h == 4);
    assert(strcmp(m->text, "Foto") == 0);

    vt->force_redraw = true;
    const char* frame = vt_render(vt);
    assert(strstr(frame, "\xe2\x96\x80") != NULL);       // ▀
    assert(strstr(frame, "38;2;255;0;0") != NULL);        // fg rojo
    assert(strstr(frame, "48;2;0;255;0") != NULL);        // bg verde
    assert(vt_element_at(vt, 0, 0) == 0);
    assert(vt_element_at(vt, 1, 1) == 0);                  // segunda fila
    assert(vt_element_at(vt, 1, 2) == -1);                 // fuera del ancho
    assert(vt_element_click(vt, 0, 0, 0));                 // estático: consume

    // El mismo id recarga la imagen en su línea, sin crear otro elemento.
    const unsigned char blue[2 * 4 * 3] = {
        0, 0, 255, 0, 0, 255, 0, 0, 255, 0, 0, 255,
        0, 0, 255, 0, 0, 255, 0, 0, 255, 0, 0, 255,
    };
    write_test_ppm(path, blue);
    vt_feed(vt, seq, strlen(seq));
    assert(find_element(vt, 77) == m);
    assert(m->image_pixels != NULL && m->image_h == 4);
    vt->force_redraw = true;
    frame = vt_render(vt);
    assert(strstr(frame, "38;2;0;0;255") != NULL);

    // La acción interna imageload recarga sin crear otro elemento.
    write_test_ppm(path, pixels);
    snprintf(seq, sizeof(seq), "\x1b]9929;imageload|77|%s\x07", path);
    vt_feed(vt, seq, strlen(seq));
    assert(find_element(vt, 77) == m);
    vt->force_redraw = true;
    frame = vt_render(vt);
    assert(strstr(frame, "38;2;255;0;0") != NULL);

    // Una recarga inválida conserva la imagen anterior.
    char bad[256];
    snprintf(bad, sizeof(bad), "\x1b]9937;77;Foto;/no/existe.ppm\x07");
    vt_feed(vt, bad, strlen(bad));
    assert(m->active && m->image_pixels != NULL);

    char* json = vt_dump_json(vt);
    assert(strstr(json, "\"kind\":\"image\"") != NULL);
    assert(strstr(json, "\"image_w\":2") != NULL);
    free(json);

    vt_deinit(vt);
    remove(path);
    puts("image element OK");
}

typedef struct {
    /* Una imagen troceada llega ahora en un solo sink; el buffer debe caber
     * varias emisiones acumuladas por el test. */
    char data[65536];
    size_t len;
} GraphicsCapture;

static void capture_graphics(const char* data, size_t len, void* ctx) {
    GraphicsCapture* c = ctx;
    if (c->len + len >= sizeof(c->data)) return;
    memcpy(c->data + c->len, data, len);
    c->len += len;
    c->data[c->len] = '\0';
}

static void write_graphics_ppm(const char* path, int w, int h,
                               const unsigned char* pixels) {
    FILE* f = fopen(path, "wb");
    assert(f != NULL);
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    assert(fwrite(pixels, 1, (size_t)w * (size_t)h * 3, f) ==
           (size_t)w * (size_t)h * 3);
    fclose(f);
}

static void test_kitty_graphics(void) {
    const char* path = "/tmp/markterm-test-kitty.ppm";
    const unsigned char red[3] = {255, 0, 0};
    write_graphics_ppm(path, 1, 1, red);

    Vt* vt = make_vt(8, 40);
    vt->graphics_mode = VT_GRAPHICS_KITTY;
    char seq[256];
    snprintf(seq, sizeof(seq), "\x1b]9937;88;Foto;%s\x07", path);
    vt_feed(vt, seq, strlen(seq));
    vt->force_redraw = true;
    (void)vt_render(vt);  // como el bucle real: fija la fila del elemento

    GraphicsCapture cap = {0};
    vt_graphics_emit(vt, capture_graphics, &cap);
    // 1x1 rojo: base64 "/wAA" y colocación de una celda.
    assert(strstr(cap.data, "\x1b_Ga=t,f=24,s=1,v=1,i=1,q=2;/wAA") != NULL);
    assert(strstr(cap.data, "\x1b_Ga=p,i=1,p=1,c=1,r=1,z=1,q=2") != NULL);

    // Sin cambios no se retransmite ni se recoloca.
    size_t stable = cap.len;
    vt_graphics_emit(vt, capture_graphics, &cap);
    assert(cap.len == stable);

    // Mover el elemento recoloca la misma imagen (no la reenvía).
    VtMark* m = find_element(vt, 88);
    assert(m != NULL);
    m->x = 3;
    vt_graphics_emit(vt, capture_graphics, &cap);
    const char* moved = cap.data + stable;
    assert(strstr(moved, "a=p,i=1,p=1,c=1,r=1") != NULL);
    assert(strstr(moved, "a=t") == NULL);

    // Recargar reemplaza la imagen en el mismo id (sin borrado ni id nuevo).
    const unsigned char blue[3] = {0, 0, 255};
    write_graphics_ppm(path, 1, 1, blue);
    vt_feed(vt, seq, strlen(seq));
    size_t before = cap.len;
    vt_graphics_emit(vt, capture_graphics, &cap);
    const char* reload = cap.data + before;
    assert(strstr(reload, "a=d,d=i,i=1") == NULL);
    assert(strstr(reload, "a=t,f=24,s=1,v=1,i=1,q=2") != NULL);
    assert(strstr(reload, "/wAA") == NULL);   // ya no es rojo
    assert(strstr(reload, "AAD/") != NULL);  // azul 00 00 ff

    // Imagen grande: el base64 se trocea con m=1 y termina con m=0.
    enum { GW = 64, GH = 24 };
    unsigned char big[GW * GH * 3];
    memset(big, 0x7f, sizeof(big));
    write_graphics_ppm(path, GW, GH, big);
    vt_feed(vt, seq, strlen(seq));
    before = cap.len;
    vt_graphics_emit(vt, capture_graphics, &cap);
    const char* chunks = cap.data + before;
    assert(strstr(chunks, ",m=1") != NULL);
    assert(strstr(chunks, "m=0;") != NULL);
    // Cada trozo (también los de continuación) es una APC propia: si le falta
    // el prefijo ESC _ G, el base64 se escribe como texto sobre el cursor.
    for (const char* p = chunks; (p = strstr(p, "m=")) != NULL; p += 2) {
        bool in_apc = p[-1] == ',' ||
                      (p[-1] == 'G' && p[-2] == '_' && p[-3] == '\x1b');
        assert(in_apc);
    }
    assert(strstr(chunks, "\x1b_Gm=0;") != NULL);
    // La imagen no cabe en 8x40 (x=3): se recorta a la pantalla en vez de
    // pedir al terminal que haga scroll; C=1 impide que mueva el cursor.
    assert(strstr(chunks, "c=37,r=8") != NULL);
    assert(strstr(chunks, "w=37,h=16") != NULL);
    assert(strstr(chunks, "C=1") != NULL);

    // Recorte superior: si el ancla del stage sube al historial, la parte
    // inferior que sigue en pantalla se recoloca recortando la fuente (y>0)
    // en vez de borrar la imagen de golpe.
    m->image_cols = 16;
    m->image_rows = 6;
    vt_feed(vt, "\x1b[8;1H", 6);
    vt_feed(vt, "\n", 1);
    before = cap.len;
    vt_graphics_emit(vt, capture_graphics, &cap);
    const char* scrolled = cap.data + before;
    assert(strstr(scrolled, "a=p,i=1,p=1,c=16,r=5") != NULL);
    assert(strstr(scrolled, "x=0,y=4,w=64,h=20") != NULL);
    assert(strstr(scrolled, "C=1") != NULL);
    assert(strstr(scrolled, "a=t") == NULL);  // solo recoloca, no retransmite

    // Si el elemento desaparece se borra su imagen en el host.
    m->active = false;
    before = cap.len;
    vt_graphics_emit(vt, capture_graphics, &cap);
    assert(strstr(cap.data + before, "a=d,d=i,i=1") != NULL);

    // Volver a mostrarlo transmite una imagen nueva con id nuevo.
    m->active = true;
    before = cap.len;
    vt_graphics_emit(vt, capture_graphics, &cap);
    assert(strstr(cap.data + before, "i=2,q=2") != NULL);

    // Un repintado completo (CSI 2J) obliga a retransmitir la imagen.
    vt->force_redraw = true;
    (void)vt_render(vt);
    before = cap.len;
    vt_graphics_emit(vt, capture_graphics, &cap);
    assert(strstr(cap.data + before, "a=t,f=24") != NULL);
    assert(strstr(cap.data + before, "i=3,q=2") != NULL);

    before = cap.len;
    vt_graphics_clear(vt, capture_graphics, &cap);
    assert(strstr(cap.data + before, "a=d,d=i,i=3") != NULL);

    // Con el protocolo apagado no se emite nada.
    cap.len = 0;
    cap.data[0] = '\0';
    vt->graphics_mode = VT_GRAPHICS_OFF;
    vt_graphics_emit(vt, capture_graphics, &cap);
    assert(cap.len == 0);

    vt_deinit(vt);
    remove(path);
    puts("kitty graphics OK");
}

static void graphtoggle_hook(Vt* vt, int mode) {
    vt->graphics_mode = mode;
}

static void test_graphtoggle_action(void) {
    Vt* vt = make_vt(8, 40);
    vt->graphics_mode_set = graphtoggle_hook;
    // Un botón cuyo body es graphtoggle, como el "Modo" del demo.
    const char* seq = "\x1b]9908;93;Modo;graphtoggle\x07";
    vt_feed(vt, seq, strlen(seq));
    assert(find_element(vt, 93) != NULL);
    // La acción sin argumentos alterna al modo contrario al actual.
    run_action(vt, NULL, "graphtoggle");
    assert(vt->graphics_mode == VT_GRAPHICS_KITTY);
    run_action(vt, NULL, "graphtoggle");
    assert(vt->graphics_mode == VT_GRAPHICS_OFF);
    vt_deinit(vt);
    puts("graphtoggle action OK");
}

static void test_video_playback(void) {
    Vt* vt = make_vt(12, 40);
    // Stage de imagen y textos que el reproductor actualiza.
    const char* text_seq = "\x1b]9934;91;\x07\x1b]9934;92;\x07";
    vt_feed(vt, text_seq, strlen(text_seq));
    VtMark* bar = find_element(vt, 91);
    VtMark* status = find_element(vt, 92);
    assert(bar != NULL && status != NULL);

    // Las rutas no necesitan existir: el test comprueba el estado del
    // reproductor y que videostage crea el <image> con las dimensiones dadas.
    run_action(vt, NULL, "videoset|0|/tmp/nope-a.mp4|20|8|3|CLIP-A");
    run_action(vt, NULL, "videoset|1|/tmp/nope-b.mp4|12|8|3|CLIP-B");
    assert(vt->video_count == 2);
    assert(vt->videos[0].fps == 20);
    assert(vt->videos[0].cols == 8 && vt->videos[0].rows == 3);
    // Doble resolución por eje respecto a la rejilla de medios bloques.
    assert(vt->videos[0].width == 16 && vt->videos[0].height == 12);
    assert(strcmp(vt->videos[0].name, "CLIP-A") == 0);

    run_action(vt, NULL, "videostage|90|91|92");
    VtMark* stage = find_element(vt, 90);
    assert(stage != NULL && stage->kind == EL_IMAGE);
    assert(stage->image_w == 16 && stage->image_h == 12);
    assert(stage->image_cols == 8 && stage->image_rows == 3);
    assert(stage->image_pixels != NULL);
    assert(vt->video_index == 0 && vt->videos[0].pos == 0);
    assert(strstr(status->text, "CLIP-A") != NULL);
    assert(strstr(status->text, "unicode") != NULL);
    assert(strstr(bar->text, "\xe2\x96\x91") != NULL);  // ░ al inicio

    // Unicode muestrea la imagen 2x respecto a la rejilla: la celda (0,0)
    // toma el píxel (0,0) arriba y el (2,0) abajo.
    memset(stage->image_pixels, 0,
           (size_t)stage->image_w * (size_t)stage->image_h * 3);
    size_t stride = (size_t)stage->image_w * 3;
    stage->image_pixels[0] = 255;               // (0,0) rojo
    stage->image_pixels[2 * stride + 2] = 255;  // (2,0) azul
    stage->image_serial++;
    vt->force_redraw = true;
    (void)vt_render(vt);
    assert(vt->shadow[0][0].fg[0] == 255 && vt->shadow[0][0].fg[2] == 0);
    assert(vt->shadow[0][0].bg[2] == 255 && vt->shadow[0][0].bg[0] == 0);

    // En kitty la imagen se coloca en celdas (8x3), no en píxeles.
    vt->graphics_mode = VT_GRAPHICS_KITTY;
    vt->force_redraw = true;
    (void)vt_render(vt);
    GraphicsCapture vcap = {0};
    vt_graphics_emit(vt, capture_graphics, &vcap);
    assert(strstr(vcap.data, "a=t,f=24,s=16,v=12,i=") != NULL);
    assert(strstr(vcap.data, "c=8,r=3") != NULL);
    vt->graphics_mode = VT_GRAPHICS_OFF;

    // Pausa: no se leen frames ni se mueve la posición.
    run_action(vt, NULL, "videopause");
    assert(vt->video_paused);
    for (int i = 0; i < 20; i++) vt_tick(vt);
    assert(vt->videos[0].pos == 0);
    assert(strstr(status->text, "PAUSA") != NULL);
    run_action(vt, NULL, "videopause");
    assert(!vt->video_paused);

    // Relanzar el demo monta un stage nuevo: arranca sin la pausa anterior.
    run_action(vt, NULL, "videopause");
    assert(vt->video_paused);
    run_action(vt, NULL, "videostage|90|91|92");
    assert(!vt->video_paused);
    assert(strstr(status->text, "PAUSA") == NULL);

    // Seek: fija la posición de inmediato (sin frames totales conocidos).
    run_action(vt, NULL, "videoseek|3");
    assert(vt->videos[0].pos == 3);
    run_action(vt, NULL, "videoseek|-10");
    assert(vt->videos[0].pos == 0);

    // Cambio de clip con los botones de transporte.
    run_action(vt, NULL, "videonext");
    assert(vt->video_index == 1);
    run_action(vt, NULL, "videoprev");
    assert(vt->video_index == 0);
    run_action(vt, NULL, "video|1");
    assert(vt->video_index == 1);

    char* json = vt_dump_json(vt);
    assert(strstr(json, "\"count\":2") != NULL);
    assert(strstr(json, "\"index\":1") != NULL);
    free(json);

    vt_deinit(vt);
    puts("video playback OK");
}

static void test_horizontal_offset(void) {
    Vt* vt = make_vt(6, 40);
    vt_feed(vt, "\x1b]9935;10\x07\x1b]9934;7;Hola\x07",
            strlen("\x1b]9935;10\x07\x1b]9934;7;Hola\x07"));
    VtMark* text = find_element(vt, 7);
    assert(text != NULL && text->x == 10);
    assert(vt_element_at(vt, 0, 5) == -1);
    assert(vt_element_at(vt, 0, 10) >= 0);
    assert(vt_element_click(vt, 0, 11, 0));  // etiqueta estática: consume
    vt->force_redraw = true;
    const char* frame = vt_render(vt);
    assert(strstr(frame, "Hola") != NULL);
    assert(vt->shadow[0][10].cp == 'H');
    assert(vt->shadow[0][5].cp == ' ');

    // El desplazamiento es pendiente: reset afecta a los siguientes.
    vt_feed(vt, "\x1b]9935;0\x07\x1b]9934;8;Cero\x07",
            strlen("\x1b]9935;0\x07\x1b]9934;8;Cero\x07"));
    assert(find_element(vt, 8)->x == 0);

    // Un botón desplazado no se activa desde la izquierda del margen.
    vt = make_vt(6, 40);
    vt_feed(vt, "\x1b]9935;5\x07\x1b]9908;9;Ir;toast|OK|40\x07",
            strlen("\x1b]9935;5\x07\x1b]9908;9;Ir;toast|OK|40\x07"));
    assert(vt_element_at(vt, 0, 4) == -1);
    assert(vt_element_click(vt, 0, 6, 0));
    assert(vt->marks[1].active && vt->marks[1].kind == EL_TOAST);

    // Un radio desplazado resuelve la opción con la columna local.
    vt = make_vt(6, 40);
    vt_feed(vt, "\x1b]9935;5\x07\x1b]9923;3;A|B;0\x07",
            strlen("\x1b]9935;5\x07\x1b]9923;3;A|B;0\x07"));
    assert(vt_element_at(vt, 0, 4) == -1);
    assert(vt_element_click(vt, 0, 14, 0));
    assert(vt->marks[0].value == 1);
    puts("horizontal offset OK");
}

static void test_color_fidelity(void) {
    // Texto normal: sin color explícito, se delega en el anfitrión (39/49).
    Vt* vt = make_vt(4, 20);
    vt_feed(vt, "x", 1);
    const char* frame = vt_render(vt);
    assert(strstr(frame, "\x1b[39m") != NULL);
    assert(strstr(frame, "\x1b[49m") != NULL);

    // ANSI 16: se conserva el índice, no se fija RGB en tiempo de parseo.
    vt = make_vt(4, 20);
    vt_feed(vt, "\x1b[1;2;3;31;44mA", strlen("\x1b[1;2;3;31;44mA"));
    frame = vt_render(vt);
    assert(strstr(frame, "\x1b[1m") != NULL);
    assert(strstr(frame, "\x1b[2m") != NULL);
    assert(strstr(frame, "\x1b[3m") != NULL);
    assert(strstr(frame, "\x1b[31m") != NULL);
    assert(strstr(frame, "\x1b[44m") != NULL);
    assert(VT_COLOR_IS_INDEX(vt->cells[0][0].fg_color));
    assert(VT_COLOR_INDEX_OF(vt->cells[0][0].fg_color) == 1);
    assert(VT_COLOR_IS_INDEX(vt->cells[0][0].bg_color));
    assert(VT_COLOR_INDEX_OF(vt->cells[0][0].bg_color) == 4);

    // Colores brillantes y 256.
    vt = make_vt(4, 20);
    vt_feed(vt, "\x1b[91;102mA\x1b[38;5;208;48;5;17mB",
            strlen("\x1b[91;102mA\x1b[38;5;208;48;5;17mB"));
    frame = vt_render(vt);
    assert(strstr(frame, "\x1b[91m") != NULL);
    assert(strstr(frame, "\x1b[102m") != NULL);
    assert(strstr(frame, "\x1b[38;5;208m") != NULL);
    assert(strstr(frame, "\x1b[48;5;17m") != NULL);

    // TrueColor se conserva literal.
    vt = make_vt(4, 20);
    vt_feed(vt, "\x1b[38;2;10;20;30;48;2;40;50;60mT",
            strlen("\x1b[38;2;10;20;30;48;2;40;50;60mT"));
    frame = vt_render(vt);
    assert(strstr(frame, "\x1b[38;2;10;20;30m") != NULL);
    assert(strstr(frame, "\x1b[48;2;40;50;60m") != NULL);
    assert(vt->cells[0][0].fg_color == VT_COLOR_SET_RGB);

    // Reverse queda como atributo para que el anfitrión lo resuelva con su
    // propia paleta, y 22 quita negrita/dim.
    vt = make_vt(4, 20);
    vt_feed(vt, "\x1b[1;2;7mR\x1b[22mD", strlen("\x1b[1;2;7mR\x1b[22mD"));
    frame = vt_render(vt);
    assert(strstr(frame, "\x1b[7m") != NULL);
    assert(!(vt->cells[0][1].attr & VT_ATTR_BOLD));
    assert(!(vt->cells[0][1].attr & VT_ATTR_FAINT));
    assert(vt->cells[0][1].attr & VT_ATTR_REVERSE);

    // 39/49 vuelven al color por defecto tras un color explícito.
    vt = make_vt(4, 20);
    vt_feed(vt, "\x1b[31;44mA\x1b[39;49mB", strlen("\x1b[31;44mA\x1b[39;49mB"));
    assert(vt->cells[0][1].fg_color == VT_COLOR_DEFAULT);
    assert(vt->cells[0][1].bg_color == VT_COLOR_DEFAULT);
    frame = vt_render(vt);
    assert(strstr(frame, "\x1b[31m") != NULL);
    const char* reset = strstr(frame, "\x1b[39m\x1b[49m");
    assert(reset != NULL);
    assert(strstr(reset, "B") != NULL);

    // Temas claro/oscuro: 9930 resuelve los defaults y 0 vuelve a 39/49.
    vt = make_vt(4, 20);
    vt_feed(vt, "\x1b]9930;1\x07x", strlen("\x1b]9930;1\x07x"));
    vt->force_redraw = true;
    frame = vt_render(vt);
    assert(strstr(frame, "\x1b[38;2;30;30;35m") != NULL);
    assert(strstr(frame, "\x1b[48;2;245;245;245m") != NULL);
    vt_feed(vt, "\x1b]9930;2\x07", strlen("\x1b]9930;2\x07"));
    frame = vt_render(vt);
    assert(strstr(frame, "\x1b[38;2;220;220;225m") != NULL);
    assert(strstr(frame, "\x1b[48;2;18;18;24m") != NULL);
    vt_feed(vt, "\x1b]9930;0\x07", strlen("\x1b]9930;0\x07"));
    frame = vt_render(vt);
    assert(strstr(frame, "\x1b[39m") != NULL);
    assert(strstr(frame, "\x1b[49m") != NULL);
    puts("color fidelity OK");
}


static void test_all_elements_reserve_geometry_and_prompt(void) {
    const char* path = "/tmp/markterm-test-all-geom.ppm";
    static unsigned char pixels[32 * 16 * 3];
    memset(pixels, 0x66, sizeof(pixels));
    write_graphics_ppm(path, 32, 16, pixels);
    Vt* vt = make_vt(48, 70);
    vt->graphics_mode = VT_GRAPHICS_KITTY;

    const char* seqs[] = {
        "\x1b]9901;MARK\x07\r\n",
        "\x1b]9903;900\x07\r\n",
        "\x1b]9905;https://example.test;LINK\x07\r\n",
        "\x1b]9907;101;50\x07\r\n",
        "\x1b]9908;102;BOTON;toast|ok|20\x07\r\n",
        "\x1b]9913;119;DET;linea1~linea2\x07\r\n",
        "\x1b]9915;103;CHECK;toast|ok|20;0\x07\r\n",
        "\x1b]9916;104;SEL;A|B;0\x07\r\n",
        "\x1b]9917;105;T1|T2;B1|B2;0\x07\r\n",
        "\x1b]9919;106;H1|H2;A|1;B|2\x07\r\n",
        "\x1b]9920;107;SLIDER;50;100\x07\r\n",
        "\x1b]9923;108;X|Y;0\x07\r\n",
        "\x1b]9925;109;BADGE;toast|ok|20\x07\r\n",
        "\x1b]9928;110;METER;50;100\x07\r\n",
        "\x1b]9931;111;EDIT;;toast|ok|20\x07\r\n",
        "\x1b]9934;112;TEXT\x07\r\n",
        "\x1b]9936;113;SPARK;1,2,3;10\x07\r\n",
        "\x1b]9938;114;SPIN;braille\x07\r\n",
        "\x1b]9939;115;MENU;A=toast|a|20~B=toast|b|20;0\x07\r\n",
        "\x1b]9940;116;LIST;a|b|c;0;2\x07\r\n",
        "\x1b]9919;120;Name|Val;A|1~B|2\x07\r\n",
    };
    for (size_t i = 0; i < sizeof(seqs) / sizeof(seqs[0]); i++)
        vt_feed(vt, seqs[i], strlen(seqs[i]));
    char img[256];
    snprintf(img, sizeof(img), "\x1b]9937;121;IMG;%s\x07", path);
    vt_feed(vt, img, strlen(img));
    // Debajo de la imagen (que reserva sus filas) queda el prompt.
    vt_feed(vt, "\r\n\r\n\r\n\r\n\r\n\r\n\r\n\r\n\r\n\r\n\x1b[?25l",
            strlen("\r\n\r\n\r\n\r\n\r\n\r\n\r\n\r\n\r\n\r\n\x1b[?25l"));
    vt_feed(vt, "PROMPT_DISPONIBLE", strlen("PROMPT_DISPONIBLE"));

    int visible = 0;
    for (int i = 0; i < vt->marks_cap; i++) {
        VtMark* m = &vt->marks[i];
        if (!m->active) continue;
        VtGeom g = vt_element_geometry(vt, m);
        if (!g.visible) {
            assert(g.rows == 0 || g.cols == 0 || g.top < 0 || g.top >= vt->rows ||
                   g.left < 0 || g.left >= vt->cols);
            continue;
        }
        visible++;
        assert(g.top >= 0 && g.top < vt->rows);
        assert(g.left >= 0 && g.left < vt->cols);
        assert(g.rows > 0 && g.cols > 0);
        assert(g.top + g.rows <= vt->rows);
        assert(g.left + g.cols <= vt->cols);
        assert(g.cols <= g.full_cols && g.rows <= g.full_rows);
        assert(g.full_cols >= 1 && g.full_rows >= 1);
        assert(g.anchor != INT_MIN);
        if (m->kind == EL_IMAGE) {
            assert(g.cols == vt_image_cells_x(m));
            assert(g.rows == vt_image_cells_y(m));
        }
        // El clic fuera de la geometría visible no debe seleccionar este
        // elemento en su fila (las filas son únicas en esta prueba).
        int outside_col = g.left + g.cols;
        if (outside_col < vt->cols) {
            int hit = vt_element_at(vt, g.top, outside_col);
            if (hit >= 0) {
                VtMark* other = &vt->marks[hit];
                assert(other->line_id != m->line_id ||
                       other->kind == EL_IMAGE);
            }
        }
    }
    assert(visible >= 18);

    // El prompt escrito debajo sigue en el modelo y en el frame renderizado.
    vt->force_redraw = true;
    const char* frame = vt_render(vt);
    assert(strstr(frame, "PROMPT_DISPONIBLE") != NULL);
    int prompt_row = -1;
    for (int r = 0; r < vt->rows; r++) {
        char text[256] = {0};
        int p = 0;
        for (int c = 0; c < vt->cols && p < 250; c++) {
            uint32_t cp = vt_cell(vt, r, c);
            if (cp > 0 && cp < 128) text[p++] = (char)cp;
        }
        if (strstr(text, "PROMPT_DISPONIBLE") != NULL) { prompt_row = r; break; }
    }
    assert(prompt_row >= 0);

    // Diagnóstico: todos los elementos exponen geometry y el cursor sigue
    // disponible en la fila del prompt.
    vt->diag_geometry = true;
    char* json = vt_dump_json(vt);
    assert(json != NULL);
    assert(strstr(json, "\"cursor_x\":") != NULL);
    assert(strstr(json, "\"geometry\":") != NULL);
    free(json);

    vt_deinit(vt);
    remove(path);
    puts("all elements geometry and prompt OK");
}

static void test_geometry_clipping_and_diag(void) {
    const char* path = "/tmp/markterm-test-geom.ppm";
    static unsigned char pixels[64 * 24 * 3];
    memset(pixels, 0x55, sizeof(pixels));
    write_graphics_ppm(path, 64, 24, pixels);
    Vt* vt = make_vt(6, 20);
    vt->graphics_mode = VT_GRAPHICS_KITTY;
    char seq[256];
    snprintf(seq, sizeof(seq), "\x1b]9937;71;Foto;%s\x07", path);
    vt_feed(vt, seq, strlen(seq));
    VtMark* m = find_element(vt, 71);
    assert(m != NULL && m->image_pixels != NULL);
    // Relación no uniforme píxel/celda: la geometría no debe presuponer 2x/1x.
    m->image_cols = 7;
    m->image_rows = 3;
    m->image_serial++;

    // Recorte derecho.
    m->x = 17;
    VtGeom g = vt_element_geometry(vt, m);
    assert(g.visible && g.clipped_right && !g.clipped_left);
    assert(g.left == 17 && g.top == 0 && g.cols == 3 && g.rows == 3);
    assert(g.full_cols == 7 && g.full_rows == 3);
    assert(g.src_x == 0 && g.src_y == 0);
    assert(g.src_w == 3 * 64 / 7);
    assert(g.src_h == 24);
    GraphicsCapture cap = {0};
    vt_graphics_emit(vt, capture_graphics, &cap);
    // La colocación real de kitty debe coincidir con esa misma geometría.
    assert(strstr(cap.data, "a=p,i=1,p=1,c=3,r=3") != NULL);
    assert(strstr(cap.data, "x=0,y=0,w=27,h=24") != NULL);
    assert(strstr(cap.data, "\x1b[1;18H") != NULL);

    // Recorte izquierdo (x negativa).
    m->x = -2;
    g = vt_element_geometry(vt, m);
    assert(g.visible && g.clipped_left && !g.clipped_right);
    assert(g.left == 0 && g.cols == 5);
    assert(g.src_x == 2 * 64 / 7);
    assert(g.src_w == 64 - 2 * 64 / 7);
    cap.len = 0;
    cap.data[0] = '\0';
    vt_graphics_emit(vt, capture_graphics, &cap);
    assert(strstr(cap.data, "a=p,i=1,p=1,c=5,r=3") != NULL);
    assert(strstr(cap.data, "x=18,y=0,w=46,h=24") != NULL);
    assert(strstr(cap.data, "\x1b[1;1H") != NULL);

    // Recorte inferior: el ancla está cerca del borde y la imagen no cabe.
    m->x = 1;
    m->line_id = vt->line_ids[4];
    m->row = 4;
    g = vt_element_geometry(vt, m);
    assert(g.visible && g.clipped_bottom && !g.clipped_top);
    assert(g.top == 4 && g.rows == 2 && g.cols == 7);
    assert(g.src_y == 0 && g.src_h == 2 * 24 / 3);
    cap.len = 0;
    cap.data[0] = '\0';
    vt_graphics_emit(vt, capture_graphics, &cap);
    assert(strstr(cap.data, "a=p,i=1,p=1,c=7,r=2") != NULL);
    assert(strstr(cap.data, "\x1b[5;2H") != NULL);
    assert(strstr(cap.data, "w=64,h=16") != NULL);

    // Recorte superior al desplazar el ancla al historial.
    m->line_id = vt->line_ids[0];
    m->row = 0;
    vt_feed(vt, "\x1b[6;1H\n", 7);
    g = vt_element_geometry(vt, m);
    assert(g.clipped_top && g.anchor == -1);
    assert(g.top == 0 && g.rows == 2 && g.src_y == 8 && g.src_h == 16);

    // Diagnóstico opcional: límites, altura real, posición y cursor en JSON.
    vt->diag_geometry = true;
    char* json = vt_dump_json(vt);
    assert(strstr(json, "\"geometry\":") != NULL);
    assert(strstr(json, "\"actual_height\":") != NULL);
    assert(strstr(json, "\"clipped_top\":true") != NULL);
    assert(strstr(json, "\"cursor_x\":") != NULL);
    free(json);

    vt_deinit(vt);
    remove(path);
    puts("geometry clipping and diagnostics OK");
}

static void test_dynamic_marks_and_expulsion(void) {
    Vt* vt = make_vt(8, 40);
    char seq[128];
    for (int i = 0; i < 100; i++) {
        snprintf(seq, sizeof(seq), "\x1b]9934;%d;E%d\x07", i + 1, i);
        vt_feed(vt, seq, strlen(seq));
    }
    assert(vt->marks_cap >= 128);
    int active = 0;
    for (int i = 0; i < vt->marks_cap; i++)
        if (vt->marks[i].active) active++;
    assert(active == 100);
    for (int i = 1; i <= 100; i++) assert(find_element(vt, i) != NULL);

    // Crecimiento durante una acción encadenada: el puntero al botón no
    // debe quedar colgando tras reasignar la tabla de marcas.
    vt = make_vt(8, 40);
    for (int i = 0; i < VT_MAX_MARKS - 1; i++) {
        snprintf(seq, sizeof(seq), "\x1b]9934;%d;X\x07", i + 1);
        vt_feed(vt, seq, strlen(seq));
    }
    vt_feed(vt, "\x1b]9908;900;B;details|901|D|x\x07",
            strlen("\x1b]9908;900;B;details|901|D|x\x07"));
    assert(vt_element_click(vt, 0, 1, 0));
    assert(find_element(vt, 900) != NULL);
    assert(find_element(vt, 901) != NULL);
    assert(find_element(vt, 901)->kind == EL_DETAILS);

    // Visible -> historial (invisible pero vivo) -> expulsado (recursos libres).
    vt = make_vt(4, 20);
    vt_feed(vt, "\x1b]9934;7;M\x07", strlen("\x1b]9934;7;M\x07"));
    VtMark* m = find_element(vt, 7);
    assert(m != NULL && m->active);
    for (int i = 0; i < 10; i++) vt_feed(vt, "\n", 1);
    m = find_element(vt, 7);
    assert(m != NULL && m->active && !m->expelled);
    VtGeom g = vt_element_geometry(vt, m);
    assert(!g.visible && g.anchor < 0);
    // Panel oculto no es expulsión.
    vt->active_group = 2;
    assert(find_element(vt, 7) != NULL);
    vt->active_group = 1;
    for (int i = 0; i < 520; i++) vt_feed(vt, "\n", 1);
    m = find_element(vt, 7);
    assert(m == NULL);
    bool found_expelled = false;
    for (int i = 0; i < vt->marks_cap; i++) {
        if (vt->marks[i].expelled) {
            assert(!vt->marks[i].active);
            assert(vt->marks[i].image_pixels == NULL);
            found_expelled = true;
        }
    }
    assert(found_expelled);

    // Una entrada expulsada se reutiliza y se limpia su estado.
    vt_feed(vt, "\x1b]9934;8;N\x07", strlen("\x1b]9934;8;N\x07"));
    m = find_element(vt, 8);
    assert(m != NULL && m->active && !m->expelled);

    // La imagen de un componente expulsado libera también sus píxeles.
    const char* path = "/tmp/markterm-test-expel.ppm";
    const unsigned char px[3] = {1, 2, 3};
    write_graphics_ppm(path, 1, 1, px);
    vt = make_vt(4, 20);
    snprintf(seq, sizeof(seq), "\x1b]9937;9;I;%s\x07", path);
    vt_feed(vt, seq, strlen(seq));
    VtMark* img = find_element(vt, 9);
    assert(img != NULL && img->image_pixels != NULL);
    for (int i = 0; i < 530; i++) vt_feed(vt, "\n", 1);
    assert(find_element(vt, 9) == NULL);
    remove(path);
    vt_deinit(vt);
    puts("dynamic marks and expulsion OK");
}

static void test_cpu_invisible_components(void) {
    Vt* vt = make_vt(6, 40);
    assert(!vt_needs_tick(vt));
    vt_feed(vt, "\x1b]9927;1\x07\x1b]9938;1;Espera;braille\x07",
            strlen("\x1b]9927;1\x07\x1b]9938;1;Espera;braille\x07"));
    assert(vt_needs_tick(vt));
    vt->active_group = 2;  // el panel activo no contiene el spinner
    assert(!vt_needs_tick(vt));
    assert(vt_has_active_marks(vt));
    vt->active_group = 1;
    assert(vt_needs_tick(vt));

    // En la pantalla alternativa los elementos se ocultan y no animan.
    vt_feed(vt, "\x1b[?1049h", 8);
    assert(!vt_needs_tick(vt));
    vt_feed(vt, "\x1b[?1049l", 8);
    assert(vt_needs_tick(vt));

    // Un toast activo sí necesita reloj para caducar.
    vt_feed(vt, "\x1b]9918;2;Aviso;20\x07", strlen("\x1b]9918;2;Aviso;20\x07"));
    assert(vt_needs_tick(vt));
    vt->toast_id = 0;
    vt_deinit(vt);
    puts("cpu invisible components OK");
}

static void test_resize_reflow(void) {
    Vt* vt = make_vt(6, 20);
    int old_ids[6];
    for (int r = 0; r < 6; r++) {
        char seq[32];
        snprintf(seq, sizeof(seq), "\x1b[%d;1HL%d", r + 1, r);
        vt_feed(vt, seq, strlen(seq));
        old_ids[r] = vt->line_ids[r];
    }
    vt_feed(vt, "\x1b[1;1H\x1b]9934;5;M\x07",
            strlen("\x1b[1;1H\x1b]9934;5;M\x07"));
    VtMark* m = find_element(vt, 5);
    assert(m != NULL && m->line_id == old_ids[0]);
    vt_resize(vt, 3, 20);
    assert(vt->rows == 3 && vt->hist_count == 3);
    assert(vt->line_ids[0] == old_ids[3]);
    assert(vt->line_ids[2] == old_ids[5]);
    for (int i = 0; i < 3; i++) {
        int actual = (vt->hist_head - vt->hist_count + i + VT_SCROLLBACK)
                     % VT_SCROLLBACK;
        assert(vt->history_line_ids[actual] == old_ids[i]);
    }
    m = find_element(vt, 5);
    assert(m != NULL && m->active && m->line_id == old_ids[0]);
    VtGeom g = vt_element_geometry(vt, m);
    assert(g.anchor < 0 && g.clipped_top);

    vt_resize(vt, 6, 20);
    assert(vt->rows == 6);
    assert(vt->line_ids[0] == old_ids[3]);
    assert(vt->line_ids[2] == old_ids[5]);
    assert(vt->line_ids[3] != old_ids[3]);

    m->x = 15;
    vt_resize(vt, 6, 10);
    assert(vt->cols == 10 && m->x == 9);
    vt_deinit(vt);
    puts("resize reflow OK");
}

static void test_slider_drag_list_table_tabs(void) {
    Vt* vt = make_vt(10, 40);
    vt_feed(vt, "\x1b]9920;3;Vol;50;100\x07",
            strlen("\x1b]9920;3;Vol;50;100\x07"));
    VtMark* s = find_element(vt, 3);
    assert(s != NULL);
    assert(vt_element_click(vt, 0, 0, 0));
    assert(vt->drag_id == 3);
    assert(s->value == 0);
    assert(vt_element_drag(vt, 0, 8));
    assert(s->value == 53);
    assert(vt->drag_changed);
    vt_element_mouse_release(vt);
    assert(vt->drag_id == 0 && !vt->drag_changed);

    // ListView: rueda interna sin mover el historial.
    vt = make_vt(10, 40);
    vt_feed(vt, "\x1b]9940;4;Lista;a|b|c|d|e|f|g|h|i|j;0;3\x07",
            strlen("\x1b]9940;4;Lista;a|b|c|d|e|f|g|h|i|j;0;3\x07"));
    VtMark* l = find_element(vt, 4);
    assert(l != NULL && l->max == 3);
    run_action(vt, NULL, "list|4|8");
    assert(l->value == 8 && l->pos == 6);
    assert(vt_element_scroll_at(vt, 1, 0, 5));
    assert(l->pos == 1);
    assert(l->max == 3 && vt->view == 0);

    // Tabla compacta: selección directa y orden numérico.
    vt = make_vt(10, 60);
    vt_feed(vt, "\x1b]9919;5;N|V;b|2;a|10;c|1\x07",
            strlen("\x1b]9919;5;N|V;b|2;a|10;c|1\x07"));
    VtMark* t = find_element(vt, 5);
    assert(t != NULL && t->kind == EL_TABLE);
    assert(vt_element_click(vt, 0, 12, 0));
    assert(t->value == 1);
    run_action(vt, t, "tablesort|5|1");
    assert(strcmp(t->body, "c|1;b|2;a|10") == 0);

    // Tabla multilínea: filas reales bajo la cabecera, selección y orden.
    vt = make_vt(10, 60);
    vt_feed(vt, "\x1b]9919;6;N|V;b|2~a|10~c|1\x07",
            strlen("\x1b]9919;6;N|V;b|2~a|10~c|1\x07"));
    t = find_element(vt, 6);
    assert(t != NULL && t->max == 3);
    vt->force_redraw = true;
    const char* frame = vt_render(vt);
    assert(strstr(frame, "b|2") != NULL);
    assert(vt_element_click(vt, 2, 0, 0));
    assert(t->value == 1);
    run_action(vt, t, "tablesort|6|1");
    assert(strcmp(t->body, "c|1~b|2~a|10") == 0);
    assert(t->max == 3);
    vt->force_redraw = true;
    frame = vt_render(vt);
    assert(strstr(frame, "c|1") != NULL);

    // Pestañas con bases de grupo independientes.
    vt = make_vt(8, 60);
    vt_feed(vt, "\x1b]9917;1;A|B;a|b;0;10\x07"
                "\x1b]9917;2;C|D;c|d;0;20\x07",
            strlen("\x1b]9917;1;A|B;a|b;0;10\x07"
                   "\x1b]9917;2;C|D;c|d;0;20\x07"));
    run_action(vt, NULL, "tab|1|1");
    assert(vt->active_group == 11);
    run_action(vt, NULL, "tab|2|1");
    assert(vt->active_group == 21);
    vt_deinit(vt);

    // Las filas VT insertadas por list/tabla de un panel inactivo se
    // reservan en blanco y no se filtran al cambiar de pestaña.
    vt = make_vt(12, 60);
    vt_feed(vt, "\x1b]9917;1;P1|P2;x|y;0;10\x07",
            strlen("\x1b]9917;1;P1|P2;x|y;0;10\x07"));
    run_action(vt, NULL, "tab|1|0");
    assert(vt->active_group == 10);
    vt_feed(vt, "\x1b]9927;10\x07\x1b]9940;7;Lista;L1|L2;0;2\x07",
            strlen("\x1b]9927;10\x07\x1b]9940;7;Lista;L1|L2;0;2\x07"));
    vt_feed(vt, "\x1b]9927;11\x07\x1b]9919;8;H;T1|V1~T2|V2\x07",
            strlen("\x1b]9927;11\x07\x1b]9919;8;H;T1|V1~T2|V2\x07"));
    vt->force_redraw = true;
    const char* gframe = vt_render(vt);
    assert(strstr(gframe, "L1") != NULL);
    assert(strstr(gframe, "T1|V1") == NULL);
    assert(strstr(gframe, "T2|V2") == NULL);
    run_action(vt, NULL, "tab|1|1");
    assert(vt->active_group == 11);
    gframe = vt_render(vt);
    assert(strstr(gframe, "T1|V1") != NULL);
    assert(strstr(gframe, "T2|V2") != NULL);
    assert(strstr(gframe, "L1") == NULL);
    assert(strstr(gframe, "L2") == NULL);
    run_action(vt, NULL, "group|10");
    gframe = vt_render(vt);
    assert(strstr(gframe, "L1") != NULL);
    assert(strstr(gframe, "T1|V1") == NULL);
    vt_deinit(vt);
    puts("slider drag, list, table and tabs OK");
}

static void test_nested_and_history_details(void) {
    Vt* vt = make_vt(10, 50);
    vt_feed(vt, "\x1b]9913;1;Padre;fila~+ Hijo|dentro^mas\x07",
            strlen("\x1b]9913;1;Padre;fila~+ Hijo|dentro^mas\x07"));
    VtMark* d = find_element(vt, 1);
    assert(d != NULL);
    assert(vt_element_click(vt, 0, 0, 0));
    d = find_element(vt, 1);
    assert(d->value == 1 && d->max == 2);
    VtMark* child = NULL;
    for (int i = 0; i < vt->marks_cap; i++) {
        if (vt->marks[i].active && vt->marks[i].parent_id == 1) {
            child = &vt->marks[i];
            break;
        }
    }
    assert(child != NULL && child->kind == EL_DETAILS);
    assert(strcmp(child->text, "Hijo") == 0);
    int child_id = child->id;
    int crow = -1;
    for (int r = 0; r < vt->rows; r++) {
        if (line_id_at(vt, r) == child->line_id) { crow = r; break; }
    }
    assert(crow >= 1);
    assert(vt_element_click(vt, crow, 0, 0));
    child = find_element(vt, child_id);
    assert(child != NULL && child->value == 1 && child->max == 2);
    vt->force_redraw = true;
    const char* frame = vt_render(vt);
    assert(strstr(frame, "dentro") != NULL && strstr(frame, "mas") != NULL);
    // Plegar el padre desactiva y retira también las líneas del hijo.
    assert(vt_element_click(vt, 0, 0, 0));
    d = find_element(vt, 1);
    assert(d->value == 0 && d->max == 0);
    assert(find_element(vt, child_id) == NULL);

    // Details cuyo ancla ya solo vive en el historial: se despliega en su
    // sitio conservando el scrollback (sin saltar al final).
    vt = make_vt(6, 40);
    vt_feed(vt, "\x1b]9913;2;Hist;a~b\x07", strlen("\x1b]9913;2;Hist;a~b\x07"));
    vt_feed(vt, "\x1b[6;1H", 6);
    for (int i = 0; i < 8; i++) vt_feed(vt, "\n", 1);
    VtMark* h = find_element(vt, 2);
    assert(h != NULL && vt->hist_count == 8);
    vt_scroll(vt, 8);
    assert(vt->view == 8);
    int hrow = -1;
    for (int r = 0; r < vt->rows; r++) {
        if (line_id_at(vt, r) == h->line_id) { hrow = r; break; }
    }
    assert(hrow == 0);
    assert(vt_element_click(vt, hrow, 0, 0));
    h = find_element(vt, 2);
    assert(h->value == 1 && h->max == 2);
    assert(vt->hist_count == 10 && vt->view != 0);
    vt->force_redraw = true;
    frame = vt_render(vt);
    assert(strstr(frame, "a") != NULL && strstr(frame, "b") != NULL);
    // Volver a plegar en el historial.
    assert(vt_element_click(vt, 0, 0, 0));
    h = find_element(vt, 2);
    assert(h->value == 0 && h->max == 0 && vt->hist_count == 8);
    assert(vt->view != 0);
    vt_deinit(vt);
    puts("nested and history details OK");
}

int main(void) {
    test_plain_text();
    test_color_fidelity();
    test_sgr_colors_and_attributes();
    test_utf8_and_wide();
    test_cursor_and_edit_ops();
    test_alt_screen_and_modes();
    test_replies();
    test_split_sequences();
    test_mark_scroll_wrap_and_clear();
    test_scrollback();
    test_extreme_csi_params();
    test_split_osc_st();
    test_mark_follows_scroll();
    test_differential_render();
    test_cursor_restored_after_cell_writes();
    test_speed_option();
    test_separator();
    test_clear_removes_marks();
    test_mark_reappears_in_scrollback();
    test_snap_to_bottom();
    test_parity_gaps();
    test_combining();
    test_utf8_mark();
    test_clear_scrollback_3j();
    test_new_parity_gaps();
    test_alt_screen_preserves_history();
    test_parity_round3();
    test_mark_clears_rows();
    test_mark_moves_in_scrollback();
    test_origin_save_restore();
    test_decrqss_literal_and_split();
    test_elements();
    test_event_rendering();
    test_event_after_scroll();
    test_events_off_by_default();
    test_modal_action_keeps_cursor_row();
    test_edittext_and_theme();
    test_edit_utf8_and_action_once();
    test_radio_and_meter_edges();
    test_auto_ids_are_unique();
    test_details_at_bottom();
    test_details_in_scrollback();
    test_new_elements();
    test_sparkline_and_hit_widths();
    test_spinner_animation();
    test_menu_and_list();
    test_keyboard_focus();
    test_dump_json();
    test_action_chains();
    test_floating_modal_cleanup();
    test_element_styles();
    test_text_element();
    test_image_element();
    test_kitty_graphics();
    test_graphtoggle_action();
    test_video_playback();
    test_horizontal_offset();
    test_geometry_clipping_and_diag();
    test_all_elements_reserve_geometry_and_prompt();
    test_dynamic_marks_and_expulsion();
    test_cpu_invisible_components();
    test_resize_reflow();
    test_slider_drag_list_table_tabs();
    test_nested_and_history_details();
    puts("markterm vt OK");
    return 0;
}