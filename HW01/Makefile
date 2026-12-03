CC      = gcc
CFLAGS  = -Wall -Wextra -ansi -pedantic
TARGET  = myFind
SRC     = myFind.c

all: $(TARGET)

$(TARGET): $(SRC)
	$(CC) $(CFLAGS) -o $(TARGET) $(SRC)

clean:
	rm -f $(TARGET)

.PHONY: all clean