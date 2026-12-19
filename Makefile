CC ?= cc
# libFuzzer solo existe en clang; `make fuzz` lo usa aunque CC sea gcc.
FUZZ_CC ?= clang
CFLAGS ?= -O2 -Wall -Wextra -std=c99
STRICT_CFLAGS = -Wpedantic -Wformat=2 -Wshadow -Wconversion -Wstrict-prototypes -Wmissing-prototypes
TI_DIR := vendor/terminal_interceptor
TI_LIB := $(TI_DIR)/libterminal_interceptor.a

.DEFAULT_GOAL := markterm

$(TI_LIB):
	$(MAKE) -C $(TI_DIR) build-lib

OBJS = main.o vt_core.o vt_parser.o vt_elements.o vt_render.o vt_graphics.o
DEPS = vt.h vt_internal.h $(TI_DIR)/pty.h

# A header change must rebuild every translation unit that sees the struct
# layout: a stale main.o with an older sizeof(Vt) makes vt_init() memset past
# the BSS object and crash at startup (SIGSEGV right after TIOCGWINSZ).
$(OBJS): $(DEPS)

markterm: $(OBJS) $(TI_LIB)
	$(CC) $(CFLAGS) $(OBJS) $(TI_LIB) -o $@

%.o: %.c
	$(CC) $(CFLAGS) -I$(TI_DIR) -c $< -o $@

tests/test_vt: tests/test_vt.c $(OBJS) vt.h
	$(CC) $(CFLAGS) -I. tests/test_vt.c vt_core.o vt_parser.o vt_elements.o vt_render.o vt_graphics.o -o $@

test: tests/test_vt markterm
	./tests/test_vt
	python3 -m unittest discover -s tests -p 'e2e.py' -v

tests/bench_vt: tests/bench_vt.c vt_core.o vt_parser.o vt_elements.o vt_render.o vt_graphics.o vt.h
	$(CC) $(CFLAGS) -O2 -I. tests/bench_vt.c vt_core.o vt_parser.o vt_elements.o vt_render.o vt_graphics.o -o $@

# Instrument the VT unit suite without changing the normal object files.
tests/test_vt_sanitize: tests/test_vt.c vt_core.c vt_parser.c vt_elements.c vt_render.c vt_graphics.c vt_internal.h vt.h
	$(CC) $(CFLAGS) -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer -I. tests/test_vt.c vt_core.c vt_parser.c vt_elements.c vt_render.c vt_graphics.c -o $@

sanitize: tests/test_vt_sanitize
	@case "$$(uname -s)" in \
	Darwin) \
		echo "note: LeakSanitizer no esta soportado en Darwin; se ejecuta la suite ASan/UBSan sin detect_leaks" >&2; \
		ASAN_OPTIONS=detect_leaks=0 ./tests/test_vt_sanitize ;; \
	*) \
		ASAN_OPTIONS=detect_leaks=1 ./tests/test_vt_sanitize ;; \
	esac

bench: tests/bench_vt
	./tests/bench_vt

demo: markterm
	./markterm

snapshot:
	@mkdir -p tests/golden
	python3 tests/snapshot_demos.py

lint:
	$(CC) $(CFLAGS) $(STRICT_CFLAGS) -Werror -I$(TI_DIR) -c main.c -o /tmp/markterm_main_lint.o
	$(CC) $(CFLAGS) $(STRICT_CFLAGS) -Werror -I$(TI_DIR) -c vt_core.c -o /tmp/markterm_vt_core_lint.o
	$(CC) $(CFLAGS) $(STRICT_CFLAGS) -Werror -I$(TI_DIR) -c vt_parser.c -o /tmp/markterm_vt_parser_lint.o
	$(CC) $(CFLAGS) $(STRICT_CFLAGS) -Werror -I$(TI_DIR) -c vt_elements.c -o /tmp/markterm_vt_elements_lint.o
	$(CC) $(CFLAGS) $(STRICT_CFLAGS) -Werror -I$(TI_DIR) -c vt_render.c -o /tmp/markterm_vt_render_lint.o
	$(CC) $(CFLAGS) $(STRICT_CFLAGS) -Werror -I$(TI_DIR) -c vt_graphics.c -o /tmp/markterm_vt_graphics_lint.o
	$(CC) $(CFLAGS) $(STRICT_CFLAGS) -Werror -I. -c tests/test_vt.c -o /tmp/markterm_test_vt_lint.o
	$(CC) $(CFLAGS) $(STRICT_CFLAGS) -Werror -I. -c tests/bench_vt.c -o /tmp/markterm_bench_vt_lint.o
	$(CC) $(CFLAGS) $(STRICT_CFLAGS) -Werror -I. -c fuzz/fuzz_vt.c -o /tmp/markterm_fuzz_vt_lint.o
	rm -f /tmp/markterm_*_lint.o

# Las fuentes se compilan dentro del target: reutilizar los .o de CC dejaba
# el parser sin instrumentar y libFuzzer no veía casi nada del motor.
FUZZ_SRCS = fuzz/fuzz_vt.c vt_core.c vt_parser.c vt_elements.c vt_render.c vt_graphics.c
fuzz:
	$(FUZZ_CC) $(CFLAGS) -g -fsanitize=fuzzer,address,undefined -I. $(FUZZ_SRCS) -o fuzz/fuzz_vt

clean:
	$(MAKE) -C $(TI_DIR) clean
	rm -f $(OBJS) markterm tests/test_vt tests/test_vt_sanitize tests/bench_vt fuzz/fuzz_vt

.PHONY: test sanitize bench demo lint fuzz snapshot clean
