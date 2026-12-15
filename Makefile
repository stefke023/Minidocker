CC = gcc
CFLAGS = -Wall -Wextra -g
CFLAGS += -Iinclude -Werror
LDLIBS = -lm

SRC = $(wildcard src/*.c)
BIN = build/program.out

.PHONY: clean

$(BIN): $(SRC) Makefile
	mkdir -p build
	$(CC) $(CFLAGS) -o $(BIN) $(SRC) $(LDLIBS)

clean: 
	rm -rf build