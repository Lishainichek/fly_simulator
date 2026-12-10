#ifndef UDP_H
#define UDP_H

#include "events.h"
#include <netinet/in.h>
#include <signal.h>

#define PACKET_SIZE 1200
#define HEARTBEAT_MS 500
#define TIMEOUT_MS 3000

extern volatile sig_atomic_t stopped;
extern const char *const role_names[];

long long milliseconds(void);
int read_number(const char *text, int max);
int role_id(const char *name);
int open_udp(const char *ip, int port, int server);

#endif
