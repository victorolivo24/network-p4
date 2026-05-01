#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include "network.h"

int run_server(int listener);

static volatile sig_atomic_t active = 1;

static void handle_signal(int signum) {
    (void)signum;
    active = 0;
}

static void install_handlers(void) {
    struct sigaction act;

    sigemptyset(&act.sa_mask);
    act.sa_flags = 0;
    act.sa_handler = handle_signal;

    sigaction(SIGINT, &act, NULL);
    sigaction(SIGTERM, &act, NULL);
}

int main(int argc, char **argv) {
    int listener;

    if (argc != 2) {
        fprintf(stderr, "usage: %s port\n", argv[0]);
        return EXIT_FAILURE;
    }

    install_handlers();

    listener = open_listener(argv[1], 16);
    if (listener < 0) {
        return EXIT_FAILURE;
    }

    while (active) {
        int rc = run_server(listener);
        if (rc == 0 || !active) {
            break;
        }
        if (rc < 0 && errno != EINTR) {
            perror("accept");
        }
    }

    close(listener);
    return EXIT_SUCCESS;
}
