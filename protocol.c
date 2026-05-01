#define _POSIX_C_SOURCE 200809L

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "protocol.h"

static ssize_t read_exact(int fd, void *buf, size_t len) {
    size_t done = 0;

    while (done < len) {
        ssize_t rc = read(fd, (char *)buf + done, len - done);
        if (rc == 0) {
            return done == 0 ? 0 : -1;
        }
        if (rc < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }
        done += (size_t)rc;
    }
    return (ssize_t)done;
}

static ssize_t write_all(int fd, const void *buf, size_t len) {
    size_t done = 0;

    while (done < len) {
        ssize_t rc = write(fd, (const char *)buf + done, len - done);
        if (rc < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }
        done += (size_t)rc;
    }
    return (ssize_t)done;
}

static int read_header(int fd, char *version, char *code, size_t *body_len) {
    char field[3][32];
    size_t len[3] = { 0, 0, 0 };
    int idx = 0;

    while (idx < 3) {
        char ch;
        ssize_t rc = read_exact(fd, &ch, 1);
        if (rc <= 0) {
            return (int)rc;
        }
        if (ch == '|') {
            field[idx][len[idx]] = '\0';
            idx++;
            continue;
        }
        if (len[idx] + 1 >= sizeof(field[idx])) {
            return -1;
        }
        field[idx][len[idx]++] = ch;
    }

    strcpy(version, field[0]);
    strcpy(code, field[1]);

    if (strlen(field[2]) == 0 || strlen(field[2]) > 5) {
        return -1;
    }
    for (size_t i = 0; field[2][i]; i++) {
        if (!isdigit((unsigned char)field[2][i])) {
            return -1;
        }
    }

    *body_len = (size_t)strtoul(field[2], NULL, 10);
    if (*body_len > MAX_BODY_LEN) {
        return -1;
    }
    return 1;
}

static char *copy_slice(const char *src, size_t len) {
    char *out = malloc(len + 1);
    if (!out) {
        return NULL;
    }
    memcpy(out, src, len);
    out[len] = '\0';
    return out;
}

static int parse_single_field(Message *msg, const char *body, size_t len) {
    if (len < 1 || body[len - 1] != '|') {
        return -1;
    }
    msg->field1 = copy_slice(body, len - 1);
    return msg->field1 ? 0 : -1;
}

static int parse_two_fields(Message *msg, const char *body, size_t len) {
    const char *sep;

    if (len < 2 || body[len - 1] != '|') {
        return -1;
    }
    sep = memchr(body, '|', len - 1);
    if (!sep) {
        return -1;
    }
    msg->field1 = copy_slice(body, (size_t)(sep - body));
    msg->field2 = copy_slice(sep + 1, len - (size_t)(sep - body) - 2);
    if (!msg->field1 || !msg->field2) {
        return -1;
    }
    return 0;
}

static int parse_three_fields(Message *msg, const char *body, size_t len) {
    const char *sep1;
    const char *sep2;

    if (len < 3 || body[len - 1] != '|') {
        return -1;
    }

    sep1 = memchr(body, '|', len - 1);
    if (!sep1) {
        return -1;
    }
    sep2 = memchr(sep1 + 1, '|', len - (size_t)(sep1 - body) - 2);
    if (!sep2) {
        return -1;
    }

    msg->field1 = copy_slice(body, (size_t)(sep1 - body));
    msg->field2 = copy_slice(sep1 + 1, (size_t)(sep2 - sep1 - 1));
    msg->field3 = copy_slice(sep2 + 1, len - (size_t)(sep2 - body) - 2);
    if (!msg->field1 || !msg->field2 || !msg->field3) {
        return -1;
    }
    return 0;
}

void message_free(Message *msg) {
    if (!msg) {
        return;
    }
    free(msg->field1);
    free(msg->field2);
    free(msg->field3);
    memset(msg, 0, sizeof(*msg));
}

int read_message(int fd, Message *msg) {
    char version[32];
    char code[32];
    size_t body_len;
    char *body;
    int rc;

    memset(msg, 0, sizeof(*msg));
    rc = read_header(fd, version, code, &body_len);
    if (rc <= 0) {
        return rc;
    }

    if (strcmp(version, PROTOCOL_VERSION) != 0 || strlen(code) != 3) {
        return -1;
    }

    body = malloc(body_len + 1);
    if (!body) {
        return -1;
    }
    rc = (int)read_exact(fd, body, body_len);
    if (rc <= 0 || (size_t)rc != body_len) {
        free(body);
        return -1;
    }
    body[body_len] = '\0';

    strcpy(msg->code, code);

    if (strcmp(code, "NAM") == 0) {
        msg->type = MSG_NAM;
        rc = parse_single_field(msg, body, body_len);
    } else if (strcmp(code, "SET") == 0) {
        msg->type = MSG_SET;
        rc = parse_single_field(msg, body, body_len);
    } else if (strcmp(code, "WHO") == 0) {
        msg->type = MSG_WHO;
        rc = parse_single_field(msg, body, body_len);
    } else if (strcmp(code, "ERR") == 0) {
        msg->type = MSG_ERR;
        rc = parse_two_fields(msg, body, body_len);
    } else if (strcmp(code, "MSG") == 0) {
        msg->type = MSG_MSG;
        rc = parse_three_fields(msg, body, body_len);
    } else {
        rc = -1;
    }

    free(body);
    if (rc != 0) {
        message_free(msg);
        return -1;
    }
    return 1;
}

int write_message_fields(int fd, const char *code,
    const char *field1, const char *field2, const char *field3) {
    char header[64];
    char *body;
    size_t len1 = field1 ? strlen(field1) : 0;
    size_t len2 = field2 ? strlen(field2) : 0;
    size_t len3 = field3 ? strlen(field3) : 0;
    size_t body_len;
    int header_len;

    body_len = len1 + len2 + len3 + 1;
    if (field2) {
        body_len++;
    }
    if (field3) {
        body_len++;
    }

    body = malloc(body_len + 1);
    if (!body) {
        return -1;
    }

    if (field3) {
        snprintf(body, body_len + 1, "%s|%s|%s|", field1 ? field1 : "",
            field2 ? field2 : "", field3);
    } else if (field2) {
        snprintf(body, body_len + 1, "%s|%s|", field1 ? field1 : "", field2);
    } else {
        snprintf(body, body_len + 1, "%s|", field1 ? field1 : "");
    }

    header_len = snprintf(header, sizeof(header), "%s|%s|%zu|",
        PROTOCOL_VERSION, code, body_len);
    if (header_len < 0 || (size_t)header_len >= sizeof(header)) {
        free(body);
        return -1;
    }

    if (write_all(fd, header, (size_t)header_len) < 0 ||
        write_all(fd, body, body_len) < 0) {
        free(body);
        return -1;
    }

    free(body);
    return 0;
}

int validate_name(const char *name) {
    size_t len;

    if (!name) {
        return 3;
    }
    len = strlen(name);
    if (len == 0) {
        return 3;
    }
    if (len > MAX_NAME_LEN) {
        return 4;
    }
    for (size_t i = 0; i < len; i++) {
        unsigned char ch = (unsigned char)name[i];
        if (!isalnum(ch) && ch != '-' && ch != '_') {
            return 3;
        }
    }
    return 0;
}

int validate_text(const char *text, size_t max_len) {
    size_t len;

    if (!text) {
        return 3;
    }
    len = strlen(text);
    if (len > max_len) {
        return 4;
    }
    if (max_len == MAX_CHAT_LEN && len == 0) {
        return 3;
    }
    for (size_t i = 0; i < len; i++) {
        unsigned char ch = (unsigned char)text[i];
        if (ch < 32 || ch > 126) {
            return 3;
        }
    }
    return 0;
}
