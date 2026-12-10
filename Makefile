CC ?= gcc
CFLAGS = -std=c11 -Wall -Wextra -O2 -D_POSIX_C_SOURCE=200809L -Iinc -pthread
CORE = $(filter-out src/main.c src/udp%.c,$(wildcard src/*.c))
HEADERS = $(wildcard inc/*.h)
CLIENT = src/udp.c src/udp_client.c
SERVER = $(CORE) src/udp.c src/udp_server.c src/udp_view.c

all: udp fly_simulator

udp: fly_udp_server fly_udp_client fly_udp_observer

fly_simulator: $(CORE) src/main.c $(HEADERS)
	$(CC) $(CFLAGS) $(CORE) src/main.c -o $@

fly_udp_server: $(SERVER) $(HEADERS)
	$(CC) $(CFLAGS) $(SERVER) -o $@

fly_udp_client: $(CLIENT) $(HEADERS)
	$(CC) $(CFLAGS) $(CLIENT) -o $@

fly_udp_observer: $(CLIENT) $(HEADERS)
	$(CC) $(CFLAGS) -DOBSERVER_APP $(CLIENT) -o $@

test: test-unit test-udp

test-unit: tests/test_sim
	./tests/test_sim

test-udp: udp
	python3 tests/test_udp.py

tests/test_sim: $(CORE) tests/test_sim.c $(HEADERS)
	$(CC) $(CFLAGS) $(CORE) tests/test_sim.c -o $@

demo: udp
	sh scripts/demo.sh

clean:
	rm -f fly_simulator fly_udp_server fly_udp_client fly_udp_observer tests/test_sim

.PHONY: all udp test test-unit test-udp demo clean
