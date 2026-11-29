#include "../vt.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void test_plain_text(void) {
    Vt vt;
    vt_init(&vt, 24, 80);
    vt_feed(&vt, "hello", 5);
    char* frame = vt_render(&vt);
    assert(strstr(frame, "hello") != NULL);
    free(frame);
    puts("plain text OK");
}

static void test_mark_scrolls_and_wraps(void) {
    Vt vt;
    vt_init(&vt, 5, 20);
    vt_feed(&vt, "\x1b]9901;MARK\x07", 12);
    char* first = vt_render(&vt);
    vt_tick(&vt);
    vt_tick(&vt);
    char* later = vt_render(&vt);
    assert(strcmp(first, later) != 0);
    assert(strstr(later, "MARK") != NULL);

    for (int i = 0; i < 100; i++) vt_tick(&vt);
    char* wrapped = vt_render(&vt);
    assert(strstr(wrapped, "MARK") != NULL);

    free(first);
    free(later);
    free(wrapped);
    puts("mark scroll/wrap OK");
}

static void test_scrollback(void) {
    Vt vt;
    vt_init(&vt, 3, 20);
    const char* lines = "first\r\nsecond\r\nthird\r\nfourth\r\n";
    vt_feed(&vt, lines, strlen(lines));
    char* before = vt_render(&vt);
    assert(strstr(before, "fourth") != NULL);

    vt_scroll(&vt, 2);
    char* after = vt_render(&vt);
    assert(strstr(after, "second") != NULL);
    assert(strcmp(before, after) != 0);

    free(before);
    free(after);
    puts("scrollback OK");
}

static void test_erase_and_cursor(void) {
    Vt vt;
    vt_init(&vt, 10, 40);
    vt_feed(&vt, "abcdef\x1b[2;3H\x1b[KZZ", 17);
    char* frame = vt_render(&vt);
    assert(strstr(frame, "ZZ") != NULL);
    free(frame);
    puts("cursor/erase OK");
}

int main(void) {
    test_plain_text();
    test_mark_scrolls_and_wraps();
    test_scrollback();
    test_erase_and_cursor();
    puts("markterm vt OK");
    return 0;
}
