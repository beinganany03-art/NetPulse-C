CC      ?= gcc
CFLAGS  ?= -O2 -std=gnu11 -Wall -Wextra
SRC      = $(wildcard src/*.c)
BIN      = netpulse

ifeq ($(OS),Windows_NT)
  LDLIBS = -lws2_32
  BIN    = netpulse.exe
else
  LDLIBS = -pthread -lm
endif

all: $(BIN)

$(BIN): $(SRC) src/netpulse.h
	$(CC) $(CFLAGS) -o $@ $(SRC) $(LDLIBS)

clean:
	rm -f $(BIN) history.csv

.PHONY: all clean
