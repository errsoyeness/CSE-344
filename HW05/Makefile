CC      = gcc
CFLAGS  = -Wall -Wextra -std=c11 -pthread -O2
LDFLAGS = -pthread

TARGET  = cargoGTU
OBJS    = main.o priority_queue.o logger.o shift.o courier.o signals.o

.PHONY: all clean

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CC) $(CFLAGS) -o $@ $(OBJS) $(LDFLAGS)

main.o: main.c priority_queue.h shift.h logger.h courier.h signals.h
	$(CC) $(CFLAGS) -c main.c -o $@

priority_queue.o: priority_queue.c priority_queue.h
	$(CC) $(CFLAGS) -c priority_queue.c -o $@

logger.o: logger.c logger.h
	$(CC) $(CFLAGS) -c logger.c -o $@

shift.o: shift.c shift.h priority_queue.h logger.h
	$(CC) $(CFLAGS) -c shift.c -o $@

courier.o: courier.c courier.h shift.h logger.h priority_queue.h
	$(CC) $(CFLAGS) -c courier.c -o $@

signals.o: signals.c signals.h shift.h logger.h priority_queue.h
	$(CC) $(CFLAGS) -c signals.c -o $@

clean:
	rm -f $(TARGET) $(OBJS)
