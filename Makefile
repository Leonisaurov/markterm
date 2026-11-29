CC ?= cc
CFLAGS ?= -Wall -Wextra -std=c99
TI_DIR := vendor/terminal_interceptor
TI_LIB := $(TI_DIR)/libterminal_interceptor.a

.DEFAULT_GOAL := markterm

$(TI_LIB):
	$(MAKE) -C $(TI_DIR) build-lib

OBJS = main.o vt.o

markterm: $(OBJS) $(TI_LIB)
	$(CC) $(CFLAGS) $(OBJS) $(TI_LIB) -o $@

%.o: %.c
	$(CC) $(CFLAGS) -I$(TI_DIR) -c $< -o $@

tests/test_vt: tests/test_vt.c vt.o
	$(CC) $(CFLAGS) -I. tests/test_vt.c vt.o -o $@

test: tests/test_vt markterm
	./tests/test_vt
	python3 -m unittest discover -s tests -p 'e2e.py' -v

clean:
	$(MAKE) -C $(TI_DIR) clean
	rm -f $(OBJS) markterm tests/test_vt

.PHONY: test clean
