CC = gcc
CFLAGS = -Wall -Wextra -std=c99
LDFLAGS =

TARGET = p2pnet
SOURCES = p2pnet.c

all: $(TARGET)

$(TARGET): $(SOURCES)
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS)

clean:
	rm -f $(TARGET)
