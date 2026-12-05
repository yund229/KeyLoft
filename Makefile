# KeyLoft Makefile (Linux / macOS / MinGW)
CC      ?= cc
CFLAGS  ?= -O2 -Wall -Wextra -std=c11
DEFS    := -D_POSIX_C_SOURCE=200809L -D_DEFAULT_SOURCE
SRC     := src/resp.c src/db.c src/commands.c src/aof.c src/eventloop.c

all: keyloft-server kl_tests

keyloft-server: $(SRC) src/main.c src/keyloft.h
	$(CC) $(CFLAGS) $(DEFS) -o $@ $(SRC) src/main.c

kl_tests: tests/tests_main.c tests/test_resp.c tests/test_db.c tests/test_integration.c $(SRC) src/keyloft.h
	$(CC) $(CFLAGS) $(DEFS) -o $@ tests/tests_main.c tests/test_resp.c tests/test_db.c tests/test_integration.c $(SRC) -lpthread

test: kl_tests
	./kl_tests

clean:
	rm -f keyloft-server kl_tests

.PHONY: all test clean
