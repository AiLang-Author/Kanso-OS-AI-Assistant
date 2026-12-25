CC := gcc
CFLAGS := -O2 -Wall -Wextra -Wno-unused-function -D_GNU_SOURCE $(shell pkg-config --cflags libcurl)
CURL := $(shell pkg-config --libs libcurl)
PQ := /usr/lib/x86_64-linux-gnu/libpq.so.5

all: ../assistant-host ../assistant-cli ../cc_launch_ipc ../cc_settings_ipc ../cc_pgmem_ipc

../assistant-host: assistant-host.c frame.h json.h pg.h
	$(CC) $(CFLAGS) -o $@ assistant-host.c $(CURL) $(PQ)

../assistant-cli: assistant-cli.c frame.h json.h
	$(CC) $(CFLAGS) -o $@ assistant-cli.c

../cc_launch_ipc: cc_launch_ipc.c frame.h json.h
	$(CC) $(CFLAGS) -o $@ cc_launch_ipc.c

../cc_settings_ipc: cc_settings_ipc.c frame.h json.h
	$(CC) $(CFLAGS) -o $@ cc_settings_ipc.c

../cc_pgmem_ipc: cc_pgmem_ipc.c frame.h json.h pg.h
	$(CC) $(CFLAGS) -o $@ cc_pgmem_ipc.c $(PQ)

clean:
	rm -f ../assistant-host ../assistant-cli ../cc_launch_ipc ../cc_settings_ipc ../cc_pgmem_ipc
