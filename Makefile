CC = gcc
CFLAGS = -std=c11 -Wall -Wextra -O2 -pthread -Isrc
TSAN_CFLAGS = -std=c11 -Wall -Wextra -O1 -g -fsanitize=thread -pthread -Isrc
LDFLAGS = -pthread -lm

SRCS = src/main.c src/variant.c src/sched/sched.c src/sync/sync.c src/sync/csem.c
OBJS = $(SRCS:.c=.o)
TARGET = minios

.PHONY: all clean tsan test

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS)

%.o: %.c
	$(CC) $(CFLAGS) -c $< -o $@

tsan:
	$(CC) $(TSAN_CFLAGS) -o $(TARGET) $(SRCS) $(LDFLAGS)

clean:
	rm -f $(OBJS) $(TARGET)

test: $(TARGET)
	./tests/verify.sh