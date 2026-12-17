CC ?= gcc
CFLAGS ?= -std=c11 -Wall -Wextra -O2
PREFIX ?= $(HOME)/local

SRCS = cat2.c tables.c
OBJS = cat2.o tables.o

all: cat2 cat2-mcp

libcat2.a: $(OBJS)
	ar rcs $@ $(OBJS)

cat2: main.o libcat2.a
	$(CC) $(CFLAGS) -o $@ main.o libcat2.a

cat2-mcp: mcp.o libcat2.a
	$(CC) $(CFLAGS) -o $@ mcp.o libcat2.a

test_runner: test.o libcat2.a
	$(CC) $(CFLAGS) -o $@ test.o libcat2.a

test: test_runner cat2-mcp
	./test_runner
	@if command -v python3 >/dev/null 2>&1; then \
		python3 test_mcp.py; \
	else \
		echo "python3 not found, skipping cat2-mcp tests"; \
	fi

install: cat2 cat2-mcp
	install -d $(PREFIX)/bin
	install -m 755 cat2 cat2-mcp $(PREFIX)/bin

clean:
	rm -f *.o *.a cat2 cat2-mcp test_runner

cat2.o: cat2.c cat2.h
tables.o: tables.c cat2.h
main.o: main.c cat2.h
mcp.o: mcp.c cat2.h
test.o: test.c cat2.h

.PHONY: all test install clean
