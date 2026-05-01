#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "protocol.h"

typedef struct Client Client;

struct Client {
    int fd;
    int logged_in;
    int refcount;
    char name[MAX_NAME_LEN + 1];
    char status[MAX_STATUS_LEN + 1];
    pthread_t thread;
    pthread_mutex_t send_lock;
    Client *next;
};

typedef struct {
    Client *clients;
    pthread_mutex_t lock;
} ServerState;

static ServerState server = { NULL, PTHREAD_MUTEX_INITIALIZER };

typedef struct {
    int fd;
} ThreadArgs;

static int send_fields(Client *client, const char *code,
    const char *field1, const char *field2, const char *field3) {
    int rc;

    pthread_mutex_lock(&client->send_lock);
    rc = write_message_fields(client->fd, code, field1, field2, field3);
    pthread_mutex_unlock(&client->send_lock);
    return rc;
}

static void client_release(Client *client) {
    int destroy = 0;

    pthread_mutex_lock(&server.lock);
    client->refcount--;
    if (client->refcount == 0) {
        destroy = 1;
    }
    pthread_mutex_unlock(&server.lock);

    if (destroy) {
        pthread_mutex_destroy(&client->send_lock);
        free(client);
    }
}

static void send_error(Client *client, const char *code, const char *text, int fatal) {
    send_fields(client, "ERR", code, text, NULL);
    if (fatal) {
        shutdown(client->fd, SHUT_RDWR);
    }
}

static void server_add_client(Client *client) {
    pthread_mutex_lock(&server.lock);
    client->next = server.clients;
    server.clients = client;
    pthread_mutex_unlock(&server.lock);
}

static void server_remove_client(Client *client) {
    Client **link;
    int destroy = 0;

    pthread_mutex_lock(&server.lock);
    for (link = &server.clients; *link; link = &(*link)->next) {
        if (*link == client) {
            *link = client->next;
            client->next = NULL;
            client->refcount--;
            if (client->refcount == 0) {
                destroy = 1;
            }
            break;
        }
    }
    pthread_mutex_unlock(&server.lock);

    if (destroy) {
        pthread_mutex_destroy(&client->send_lock);
        free(client);
    }
}

static Client *server_find_name_locked(const char *name) {
    Client *cur;

    for (cur = server.clients; cur; cur = cur->next) {
        if (cur->logged_in && strcmp(cur->name, name) == 0) {
            return cur;
        }
    }
    return NULL;
}

static Client **collect_recipients(const char *recipient, Client *sender, size_t *count) {
    Client *cur;
    Client **list = NULL;
    size_t used = 0;
    size_t cap = 0;

    *count = 0;

    pthread_mutex_lock(&server.lock);
    if (strcmp(recipient, ROOM_ALL) == 0) {
        for (cur = server.clients; cur; cur = cur->next) {
            if (!cur->logged_in) {
                continue;
            }
            if (used == cap) {
                size_t newcap = cap == 0 ? 8 : cap * 2;
                Client **tmp = realloc(list, newcap * sizeof(*tmp));
                if (!tmp) {
                    free(list);
                    *count = (size_t)-1;
                    pthread_mutex_unlock(&server.lock);
                    return NULL;
                }
                list = tmp;
                cap = newcap;
            }
            cur->refcount++;
            list[used++] = cur;
        }
    } else {
        cur = server_find_name_locked(recipient);
        if (cur) {
            list = malloc(sizeof(*list));
            if (!list) {
                *count = (size_t)-1;
                pthread_mutex_unlock(&server.lock);
                return NULL;
            }
            cur->refcount++;
            list[used++] = cur;
        }
    }
    pthread_mutex_unlock(&server.lock);

    (void)sender;
    *count = used;
    return list;
}

static int send_chat(Client *target, const char *sender, const char *recipient, const char *text) {
    return send_fields(target, "MSG", sender, recipient, text);
}

static void release_recipient_list(Client **recipients, size_t count) {
    size_t i;

    for (i = 0; i < count; i++) {
        client_release(recipients[i]);
    }
    free(recipients);
}

static void broadcast_status(const char *name, const char *status) {
    char text[MAX_NAME_LEN + MAX_STATUS_LEN + 32];
    Client **recipients;
    size_t count;
    size_t i;

    snprintf(text, sizeof(text), "%s is now \"%s\"", name, status);
    recipients = collect_recipients(ROOM_ALL, NULL, &count);
    if (!recipients) {
        return;
    }

    for (i = 0; i < count; i++) {
        send_chat(recipients[i], ROOM_ALL, ROOM_ALL, text);
    }
    release_recipient_list(recipients, count);
}

static void handle_name(Client *client, const Message *msg) {
    if (validate_name(msg->field1) == 3) {
        send_error(client, "3", "Illegal screen name", 0);
        return;
    }
    if (validate_name(msg->field1) == 4) {
        send_error(client, "4", "Screen name too long", 0);
        return;
    }

    pthread_mutex_lock(&server.lock);
    if (server_find_name_locked(msg->field1)) {
        pthread_mutex_unlock(&server.lock);
        send_error(client, "1", "Name in use", 0);
        return;
    }
    client->logged_in = 1;
    strcpy(client->name, msg->field1);
    pthread_mutex_unlock(&server.lock);

    send_chat(client, ROOM_ALL, client->name, "Welcome to the chat!");
}

static void handle_set(Client *client, const Message *msg) {
    int rc;

    rc = validate_text(msg->field1, MAX_STATUS_LEN);
    if (rc == 3) {
        send_error(client, "3", "Illegal status", 0);
        return;
    }
    if (rc == 4) {
        send_error(client, "4", "Status too long", 0);
        return;
    }

    pthread_mutex_lock(&server.lock);
    strcpy(client->status, msg->field1);
    pthread_mutex_unlock(&server.lock);

    if (client->status[0] != '\0') {
        broadcast_status(client->name, client->status);
    }
}

static void handle_msg(Client *client, const Message *msg) {
    Client **recipients;
    size_t count;
    size_t i;
    int rc;

    rc = validate_text(msg->field3, MAX_CHAT_LEN);
    if (rc == 3) {
        send_error(client, "3", "Illegal message", 0);
        return;
    }
    if (rc == 4) {
        send_error(client, "4", "Message too long", 0);
        return;
    }

    recipients = collect_recipients(msg->field2, client, &count);
    if (!recipients) {
        if (count == 0) {
            send_error(client, "2", "Unknown recipient", 0);
            return;
        }
        send_error(client, "0", "Server failure", 1);
        return;
    }

    for (i = 0; i < count; i++) {
        send_chat(recipients[i], client->name, msg->field2, msg->field3);
    }
    release_recipient_list(recipients, count);
}

static char *dup_status_line(const Client *target) {
    size_t len;
    char *line;

    if (target->status[0] == '\0') {
        line = strdup("No status");
        return line;
    }

    len = strlen(target->name) + strlen(target->status) + 3;
    line = malloc(len);
    if (!line) {
        return NULL;
    }
    snprintf(line, len, "%s: %s", target->name, target->status);
    return line;
}

static char *build_room_listing(void) {
    Client *cur;
    char *buf = NULL;
    size_t used = 0;
    size_t cap = 0;

    pthread_mutex_lock(&server.lock);
    for (cur = server.clients; cur; cur = cur->next) {
        size_t need;
        int written;

        if (!cur->logged_in) {
            continue;
        }

        need = strlen(cur->name) + (cur->status[0] ? strlen(cur->status) + 2 : 0) + 2;
        if (used + need + 1 > cap) {
            size_t newcap = cap == 0 ? 128 : cap * 2;
            while (used + need + 1 > newcap) {
                newcap *= 2;
            }
            char *tmp = realloc(buf, newcap);
            if (!tmp) {
                free(buf);
                pthread_mutex_unlock(&server.lock);
                return NULL;
            }
            buf = tmp;
            cap = newcap;
        }

        if (used > 0) {
            buf[used++] = '\n';
        }

        if (cur->status[0]) {
            written = snprintf(buf + used, cap - used, "%s: %s", cur->name, cur->status);
        } else {
            written = snprintf(buf + used, cap - used, "%s", cur->name);
        }
        used += (size_t)written;
    }
    pthread_mutex_unlock(&server.lock);

    if (!buf) {
        buf = strdup("");
    } else {
        buf[used] = '\0';
    }
    return buf;
}

static void handle_who(Client *client, const Message *msg) {
    char *text;

    if (strcmp(msg->field1, ROOM_ALL) == 0) {
        text = build_room_listing();
        if (!text) {
            send_error(client, "0", "Server failure", 1);
            return;
        }
        send_chat(client, ROOM_ALL, client->name, text);
        free(text);
        return;
    }

    pthread_mutex_lock(&server.lock);
    Client *target = server_find_name_locked(msg->field1);
    if (!target) {
        pthread_mutex_unlock(&server.lock);
        send_error(client, "2", "Unknown recipient", 0);
        return;
    }
    text = dup_status_line(target);
    pthread_mutex_unlock(&server.lock);

    if (!text) {
        send_error(client, "0", "Server failure", 1);
        return;
    }

    send_chat(client, ROOM_ALL, client->name, text);
    free(text);
}

static void *client_thread(void *arg) {
    ThreadArgs *args = arg;
    Client *client;
    Message msg;
    int rc;

    client = calloc(1, sizeof(*client));
    if (!client) {
        close(args->fd);
        free(args);
        return NULL;
    }

    client->fd = args->fd;
    client->refcount = 2;
    pthread_mutex_init(&client->send_lock, NULL);
    free(args);

    server_add_client(client);

    for (;;) {
        rc = read_message(client->fd, &msg);
        if (rc == 0) {
            break;
        }
        if (rc < 0) {
            send_error(client, "0", "Unreadable", 1);
            break;
        }

        if (!client->logged_in && msg.type != MSG_NAM) {
            message_free(&msg);
            send_error(client, "5", "Must login first", 0);
            continue;
        }

        switch (msg.type) {
        case MSG_NAM:
            if (client->logged_in) {
                send_error(client, "5", "Already logged in", 0);
            } else {
                handle_name(client, &msg);
            }
            break;
        case MSG_SET:
            handle_set(client, &msg);
            break;
        case MSG_MSG:
            handle_msg(client, &msg);
            break;
        case MSG_WHO:
            handle_who(client, &msg);
            break;
        default:
            send_error(client, "0", "Unreadable", 1);
            break;
        }

        message_free(&msg);
    }

    server_remove_client(client);
    close(client->fd);
    client_release(client);
    return NULL;
}

int run_server(int listener) {
    int fd;
    ThreadArgs *args;
    pthread_t tid;

    fd = accept(listener, NULL, NULL);
    if (fd < 0) {
        return -1;
    }

    args = malloc(sizeof(*args));
    if (!args) {
        close(fd);
        return 0;
    }
    args->fd = fd;

    if (pthread_create(&tid, NULL, client_thread, args) != 0) {
        close(fd);
        free(args);
        return 0;
    }
    pthread_detach(tid);
    return 1;
}
