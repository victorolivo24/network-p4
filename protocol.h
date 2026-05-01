#ifndef PROTOCOL_H
#define PROTOCOL_H

#include <stddef.h>

#define PROTOCOL_VERSION "1"
#define ROOM_ALL "#all"
#define MAX_NAME_LEN 32
#define MAX_STATUS_LEN 64
#define MAX_CHAT_LEN 80
#define MAX_BODY_LEN 99999

typedef enum {
    MSG_NAM,
    MSG_SET,
    MSG_MSG,
    MSG_WHO,
    MSG_ERR,
    MSG_INVALID
} MessageType;

typedef struct {
    MessageType type;
    char code[4];
    char *field1;
    char *field2;
    char *field3;
} Message;

void message_free(Message *msg);
int read_message(int fd, Message *msg);
int write_message_fields(int fd, const char *code,
    const char *field1, const char *field2, const char *field3);
int validate_name(const char *name);
int validate_text(const char *text, size_t max_len);

#endif
