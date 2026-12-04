CC ?= cc
CFLAGS ?= -O2 -g -Wall -Wextra -Wpedantic -std=c11
LDLIBS = -pthread

all: roomlink-server roomlink-client
roomlink-server: src/server.c src/transfer.c src/transfer.h
	$(CC) $(CFLAGS) src/server.c src/transfer.c -o $@ $(LDLIBS)
roomlink-client: src/client.c src/client_transfer.c src/client_transfer.h src/history.c src/history.h src/network.c src/network.h src/profile.c src/profile.h
	$(CC) $(CFLAGS) $(shell pkg-config --cflags gtk+-3.0) src/client.c src/client_transfer.c src/history.c src/network.c src/profile.c -o $@ $(shell pkg-config --libs gtk+-3.0)
test-transfer: tests/test_transfer.c src/transfer.c src/transfer.h
	$(CC) $(CFLAGS) -Isrc tests/test_transfer.c src/transfer.c -o $@
test-profile: tests/test_profile.c src/profile.c src/profile.h
	$(CC) $(CFLAGS) $(shell pkg-config --cflags gtk+-3.0) -Isrc tests/test_profile.c src/profile.c -o $@ $(shell pkg-config --libs gtk+-3.0)
test: roomlink-server test-transfer test-profile
	./test-transfer
	./test-profile
	python3 tests/test_server.py
test-gui: all
	xvfb-run -a -s '-screen 0 1920x1080x24' python3 tests/test_gui_x11.py
clean:
	rm -f roomlink-server roomlink-client test-transfer test-profile
.PHONY: all test test-gui clean
