# Makefile for memory bus covert-channel tools
# Works with GCC on Linux, MinGW-w64 on Windows, and WSL.
#
# Usage:
#   make            — build all three tools
#   make clean      — remove binaries

CC      = gcc
CFLAGS  = -O2 -Wall -Wextra -std=c11

# Detect Windows (MinGW sets OS=Windows_NT)
ifeq ($(OS),Windows_NT)
  EXT = .exe
else
  EXT =
endif

TARGETS = mem_lock_sender$(EXT) mem_aligned_sender$(EXT) mem_probe_receiver$(EXT) mem_lock_receiver$(EXT)

all: $(TARGETS)

mem_lock_sender$(EXT): mem_lock_sender.c
	$(CC) $(CFLAGS) -o $@ $<

mem_aligned_sender$(EXT): mem_aligned_sender.c
	$(CC) $(CFLAGS) -o $@ $<

mem_probe_receiver$(EXT): mem_probe_receiver.c
	$(CC) $(CFLAGS) -o $@ $<

mem_lock_receiver$(EXT): mem_lock_receiver.c
	$(CC) $(CFLAGS) -o $@ $<

clean:
	rm -f $(TARGETS)

.PHONY: all clean
