CC     ?= gcc
CFLAGS ?= -Wall -Wextra -O2

all: tun_interface socket

tun_interface: tun_interface.c
	$(CC) $(CFLAGS) -o $@ $<

socket: socket.c
	$(CC) $(CFLAGS) -o $@ $<

clean:
	rm -f tun_interface socket

.PHONY: all clean
