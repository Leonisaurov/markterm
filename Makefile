CC ?= cc
CFLAGS ?= -O2 -Wall -Wextra -std=c99
TI_DIR := vendor/terminal_interceptor
TI_LIB := $(TI_DIR)/libterminal_interceptor.a

.DEFAULT_GOAL := markterm

$(TI_LIB):
	$(MAKE) -C $(TI_DIR) build-lib

OBJS = main.o vt.o
DEPS = vt.h $(TI_DIR)/pty.h

# A header change must rebuild every translation unit that sees the struct
# layout: a stale main.o with an older sizeof(Vt) makes vt_init() memset past
# the BSS object and crash at startup (SIGSEGV right after TIOCGWINSZ).
$(OBJS): $(DEPS)

markterm: $(OBJS) $(TI_LIB)
	$(CC) $(CFLAGS) $(OBJS) $(TI_LIB) -o $@

%.o: %.c
	$(CC) $(CFLAGS) -I$(TI_DIR) -c $< -o $@

tests/test_vt: tests/test_vt.c vt.o vt.h
	$(CC) $(CFLAGS) -I. tests/test_vt.c vt.o -o $@

test: tests/test_vt markterm
	./tests/test_vt
	python3 -m unittest discover -s tests -p 'e2e.py' -v

tests/bench_vt: tests/bench_vt.c vt.o vt.h
	$(CC) $(CFLAGS) -O2 -I. tests/bench_vt.c vt.o -o $@

bench: tests/bench_vt
	./tests/bench_vt

demo: markterm
	./markterm

clean:
	$(MAKE) -C $(TI_DIR) clean
	rm -f $(OBJS) markterm tests/test_vt tests/bench_vt

.PHONY: test bench demo clean
