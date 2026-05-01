#ifndef NETWORK_H
#define NETWORK_H

int connect_inet(const char *host, const char *service);
int open_listener(const char *service, int queue_size);

#endif
