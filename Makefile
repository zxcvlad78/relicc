CC := cc
CFLAGS := -std=c11 -Wall -Wextra -Wpedantic -O2 -g -Isrc
LDFLAGS :=

SRCS := $(wildcard src/*.c)
OBJS := $(SRCS:.c=.o)
HDRS := $(wildcard src/*.h)
TARGET := relicc

.PHONY: all clean test

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CC) $(CFLAGS) -o $@ $(OBJS) $(LDFLAGS)

src/%.o: src/%.c $(HDRS)
	$(CC) $(CFLAGS) -c $< -o $@

clean:
	rm -f $(TARGET) $(OBJS)
	rm -rf build

test: $(TARGET)
	bash tests/smoke.sh
