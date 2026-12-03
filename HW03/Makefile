CC = gcc
CFLAGS = -Wall -g -pthread
LDFLAGS = -lrt -pthread

SRCS = main.c shared_memory.c utils.c word_carrier.c letter_carrier.c sorting.c elevator.c
OBJS = $(SRCS:.c=.o)
TARGET = hw3

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS)

%.o: %.c common.h
	$(CC) $(CFLAGS) -c $< -o $@

clean:
	rm -f $(OBJS) $(TARGET)

.PHONY: all clean
