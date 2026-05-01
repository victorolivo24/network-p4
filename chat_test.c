#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "network.h"
#include "protocol.h"

static int failures = 0;

static void sleep_ms(long ms) {
    struct timespec ts;

    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (ms % 1000) * 1000000L;
    nanosleep(&ts, NULL);
}

static void fail(const char *name, const char *detail) {
    fprintf(stderr, "FAIL: %s: %s\n", name, detail);
    failures++;
}

static void expect(int cond, const char *name, const char *detail) {
    if (!cond) {
        fail(name, detail);
    }
}

static pid_t start_server(const char *port) {
    pid_t pid = fork();

    if (pid == 0) {
        execl("./chatd", "./chatd", port, (char *)NULL);
        perror("execl");
        _exit(1);
    }

    sleep_ms(200);
    return pid;
}

static void stop_server(pid_t pid) {
    int status;

    kill(pid, SIGTERM);
    waitpid(pid, &status, 0);
}

static int connect_client(const char *port) {
    return connect_inet("127.0.0.1", port);
}

static void check_msg(const Message *msg, MessageType type,
    const char *field1, const char *field2, const char *field3,
    const char *test_name) {
    char detail[256];

    expect(msg->type == type, test_name, "unexpected message type");
    if (field1) {
        snprintf(detail, sizeof(detail), "field1 mismatch (got %s)",
            msg->field1 ? msg->field1 : "(null)");
        expect(msg->field1 && strcmp(msg->field1, field1) == 0, test_name, detail);
    }
    if (field2) {
        snprintf(detail, sizeof(detail), "field2 mismatch (got %s)",
            msg->field2 ? msg->field2 : "(null)");
        expect(msg->field2 && strcmp(msg->field2, field2) == 0, test_name, detail);
    }
    if (field3) {
        snprintf(detail, sizeof(detail), "field3 mismatch (got %s)",
            msg->field3 ? msg->field3 : "(null)");
        expect(msg->field3 && strcmp(msg->field3, field3) == 0, test_name, detail);
    }
}

static void test_login_and_broadcast(const char *port) {
    int alice = connect_client(port);
    int bob = connect_client(port);
    Message msg;

    expect(alice >= 0 && bob >= 0, "login-broadcast", "connect failed");
    write_message_fields(alice, "NAM", "Alice", NULL, NULL);
    expect(read_message(alice, &msg) > 0, "login-broadcast", "missing welcome");
    check_msg(&msg, MSG_MSG, ROOM_ALL, "Alice", "Welcome to the chat!", "login-broadcast");
    message_free(&msg);

    write_message_fields(bob, "NAM", "Bob", NULL, NULL);
    expect(read_message(bob, &msg) > 0, "login-broadcast", "missing second welcome");
    message_free(&msg);

    write_message_fields(alice, "MSG", "", ROOM_ALL, "Hello");
    expect(read_message(alice, &msg) > 0, "login-broadcast", "alice missing room msg");
    check_msg(&msg, MSG_MSG, "Alice", ROOM_ALL, "Hello", "login-broadcast");
    message_free(&msg);
    expect(read_message(bob, &msg) > 0, "login-broadcast", "bob missing room msg");
    check_msg(&msg, MSG_MSG, "Alice", ROOM_ALL, "Hello", "login-broadcast");
    message_free(&msg);

    close(alice);
    close(bob);
}

static void test_private_unknown_user(const char *port) {
    int sock = connect_client(port);
    Message msg;

    expect(sock >= 0, "private-unknown", "connect failed");
    write_message_fields(sock, "NAM", "Carol", NULL, NULL);
    expect(read_message(sock, &msg) > 0, "private-unknown", "missing welcome");
    message_free(&msg);

    write_message_fields(sock, "MSG", "", "Nobody", "Secret");
    expect(read_message(sock, &msg) > 0, "private-unknown", "missing error");
    check_msg(&msg, MSG_ERR, "2", "Unknown recipient", NULL, "private-unknown");
    message_free(&msg);

    close(sock);
}

static void test_who_and_status(const char *port) {
    int alice = connect_client(port);
    int bob = connect_client(port);
    Message msg;

    expect(alice >= 0 && bob >= 0, "who-status", "connect failed");
    write_message_fields(alice, "NAM", "Dora", NULL, NULL);
    expect(read_message(alice, &msg) > 0, "who-status", "missing welcome");
    message_free(&msg);
    write_message_fields(bob, "NAM", "Evan", NULL, NULL);
    expect(read_message(bob, &msg) > 0, "who-status", "missing welcome");
    message_free(&msg);

    write_message_fields(alice, "SET", "Ready", NULL, NULL);
    expect(read_message(alice, &msg) > 0, "who-status", "alice missing status broadcast");
    message_free(&msg);
    expect(read_message(bob, &msg) > 0, "who-status", "bob missing status broadcast");
    message_free(&msg);

    write_message_fields(bob, "WHO", "Dora", NULL, NULL);
    expect(read_message(bob, &msg) > 0, "who-status", "missing who response");
    check_msg(&msg, MSG_MSG, ROOM_ALL, "Evan", "Dora: Ready", "who-status");
    message_free(&msg);

    write_message_fields(bob, "WHO", ROOM_ALL, NULL, NULL);
    expect(read_message(bob, &msg) > 0, "who-status", "missing room listing");
    expect(strstr(msg.field3, "Dora: Ready") != NULL, "who-status", "missing Dora status");
    expect(strstr(msg.field3, "Evan") != NULL, "who-status", "missing Evan entry");
    message_free(&msg);

    close(alice);
    close(bob);
}

static void test_partial_and_malformed(const char *port) {
    int sock = connect_client(port);
    Message msg;
    const char *raw = "1|NAM|4|Zed|";
    const char *bad = "1|BOG|4|Oops|";
    size_t i;

    expect(sock >= 0, "partial-malformed", "connect failed");
    for (i = 0; raw[i]; i++) {
        expect(write(sock, raw + i, 1) == 1, "partial-malformed", "partial write failed");
        sleep_ms(1);
    }
    expect(read_message(sock, &msg) > 0, "partial-malformed", "missing welcome");
    check_msg(&msg, MSG_MSG, ROOM_ALL, "Zed", "Welcome to the chat!", "partial-malformed");
    message_free(&msg);

    expect(write(sock, bad, strlen(bad)) == (ssize_t)strlen(bad), "partial-malformed", "bad write failed");
    expect(read_message(sock, &msg) > 0, "partial-malformed", "missing fatal error");
    check_msg(&msg, MSG_ERR, "0", "Unreadable", NULL, "partial-malformed");
    message_free(&msg);

    expect(read_message(sock, &msg) == 0, "partial-malformed", "socket should close after fatal error");
    close(sock);
}

static void test_catch_all_error(const char *port) {
    int sock = connect_client(port);
    Message msg;

    expect(sock >= 0, "catch-all", "connect failed");
    write_message_fields(sock, "MSG", "", ROOM_ALL, "Hello too soon");
    expect(read_message(sock, &msg) > 0, "catch-all", "missing catch-all error");
    check_msg(&msg, MSG_ERR, "5", "Must login first", NULL, "catch-all");
    message_free(&msg);

    write_message_fields(sock, "NAM", "LateUser", NULL, NULL);
    expect(read_message(sock, &msg) > 0, "catch-all", "missing welcome after recoverable error");
    check_msg(&msg, MSG_MSG, ROOM_ALL, "LateUser", "Welcome to the chat!", "catch-all");
    message_free(&msg);
    close(sock);
}

int main(void) {
    const char *port = "24567";
    pid_t server;

    server = start_server(port);
    test_login_and_broadcast(port);
    test_private_unknown_user(port);
    test_who_and_status(port);
    test_partial_and_malformed(port);
    test_catch_all_error(port);
    stop_server(server);

    if (failures != 0) {
        return EXIT_FAILURE;
    }

    printf("All chat tests passed.\n");
    return EXIT_SUCCESS;
}
