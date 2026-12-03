CC      = gcc
CFLAGS  = -Wall -std=c11 -D_POSIX_C_SOURCE=200809L
TARGET  = procSearch
SRCS    = main.c signals.c pattern.c worker.c utils.c tree.c
OBJS    = $(SRCS:.c=.o)

.PHONY: all clean

all: $(TARGET)

# Link all object files into the final executable
$(TARGET): $(OBJS)
	$(CC) $(CFLAGS) -o $(TARGET) $(OBJS)

# Compile each .c file into a .o file
# The header dependency ensures recompilation when procSearch.h changes
%.o: %.c procSearch.h
	$(CC) $(CFLAGS) -c -o $@ $<

clean:
	rm -f $(TARGET) $(OBJS)
