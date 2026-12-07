#include "vt.h"

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    static Vt vt;
    vt_init(&vt, 24, 80);

    size_t off = 0;
    while (off < size) {
        uint8_t op = data[off++];
        if (op < 200) {
            size_t chunk = (size_t)(op % 32) + 1;
            if (off + chunk > size) chunk = size - off;
            vt_feed(&vt, (const char*)(data + off), chunk);
            off += chunk;
        } else if (op < 220) {
            vt_tick(&vt);
        } else if (op < 235) {
            (void)vt_render(&vt);
        } else if (op < 245) {
            if (off < size) vt_modal_feed(&vt, data[off++]);
        } else if (op < 250) {
            vt_element_click(&vt, (int)(data[off % size] % 30),
                             (int)(data[(off + 1) % size] % 120), 0);
            off += 2;
        } else {
            vt_resize(&vt, 10 + (data[off % size] % 30),
                      20 + (data[(off + 1) % size] % 100));
            off += 2;
        }
        if (off > size) break;
    }
    (void)vt_render(&vt);
    vt_deinit(&vt);
    return 0;
}
