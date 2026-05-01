CC = gcc
CFLAGS = -std=c11 -Wall -Wextra -Werror -pedantic -g
LDFLAGS =
PTHREAD = -pthread

COMMON_OBJS = network.o protocol.o
SERVER_OBJS = chatd.o server.o $(COMMON_OBJS)
TEST_OBJS = chat_test.o $(COMMON_OBJS)

all: chatd chat_test

chatd: $(SERVER_OBJS)
	$(CC) $(CFLAGS) -o $@ $(SERVER_OBJS) $(PTHREAD) $(LDFLAGS)

chat_test: $(TEST_OBJS)
	$(CC) $(CFLAGS) -o $@ $(TEST_OBJS) $(LDFLAGS)

%.o: %.c
	$(CC) $(CFLAGS) -c $<

test: chatd chat_test
	./chat_test

clean:
	rm -f chatd chat_test *.o

.PHONY: all test clean
