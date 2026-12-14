CC = gcc
CFLAGS = -Wall -Wextra -g
CFLAGS += -Iinclude

SRC = $(wildcard src/*.c)
BIN = build/program.out

$(BIN): $(SRC)
	mkdir -p build
	$(CC) $(CFLAGS) -o $(BIN) $(SRC)

clean: 
	rm -rf build