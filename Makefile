CC = gcc
CFLAGS = -Wall -Wextra -Isrc
LDFLAGS = -lpthread

ENGINE_SRCS = src/game_logic.c src/shop.c src/chest.c src/combat.c src/logger.c
TEST_SRCS = src/test_engine.c $(ENGINE_SRCS)

.PHONY: all test clean

all: test

test: $(TEST_SRCS)
	$(CC) $(CFLAGS) $(TEST_SRCS) -o test_engine $(LDFLAGS)
	./test_engine

clean:
	rm -f test_engine server client src/*.o
client: src/client.c src/protocol.c src/protocol.h
	$(CC) $(CFLAGS) -pthread src/client.c src/protocol.c -o $@ -lreadline
