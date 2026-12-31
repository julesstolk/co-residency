# Makefile for the ARM / Raspberry Pi memory-bandwidth covert-channel tools.
# Portable C (no arch-specific asm): builds on armhf, aarch64 and x86.
#
#   make         — build both tools
#   make clean   — remove binaries

CC      = gcc
CFLAGS  = -O2 -Wall -Wextra -std=c11

TARGETS = mem_bw_sender mem_lat_receiver

all: $(TARGETS)

mem_bw_sender: mem_bw_sender.c
	$(CC) $(CFLAGS) -pthread -o $@ $<

mem_lat_receiver: mem_lat_receiver.c
	$(CC) $(CFLAGS) -o $@ $<

clean:
	rm -f $(TARGETS)

.PHONY: all clean
