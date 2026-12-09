CC ?= cc
CFLAGS ?= -O2 -g
CFLAGS += -std=c11 -Wall -Wextra -Wno-unused-parameter
GTK_CFLAGS := $(shell pkg-config --cflags gtk+-3.0)
GTK_LIBS := $(shell pkg-config --libs gtk+-3.0)

all: build/zine-desk

build/zine-desk: src/main.c src/layout.c src/layout.h
	@mkdir -p build
	$(CC) $(CFLAGS) $(GTK_CFLAGS) -o $@ src/main.c src/layout.c $(GTK_LIBS) -lm

build/test_layout: tests/test_layout.c src/layout.c src/layout.h
	@mkdir -p build
	$(CC) $(CFLAGS) -Isrc -o $@ tests/test_layout.c src/layout.c -lm

run: build/zine-desk
	./build/zine-desk fixtures/portrait.png

test: build/test_layout
	./build/test_layout

# Drives the real window on a private, throwaway X display.
test-gui: build/zine-desk
	sh tests/gui_smoke.sh

clean:
	rm -rf build

.PHONY: all run test test-gui clean
