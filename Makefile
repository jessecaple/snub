CC ?= gcc
CFLAGS ?= -O2
CFLAGS += -std=c11 -Wall -Wextra -Wpedantic -Werror

HEADERS := filter.h settings.h controller.h bridge.h

.PHONY: all clean test test-device

all: snub

snub: main.o bridge.o controller.o settings.o filter.o
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^

test-filter: test_filter.o filter.o
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^

test-bridge: test_bridge.o
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^

%.o: %.c $(HEADERS)
	$(CC) $(CFLAGS) $(CPPFLAGS) -c -o $@ $<

test: test-filter
	./test-filter

test-device: snub test-bridge
	./test-bridge

clean:
	rm -f snub test-filter test-bridge *.o
