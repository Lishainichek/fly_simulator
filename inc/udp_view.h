#ifndef UDP_VIEW_H
#define UDP_VIEW_H

#include "udp.h"
#include "simulation.h"

#define MAP_SIZE 900

typedef struct {
    int fd;
    struct sockaddr_in address;
    Role role;
    long long last_seen;
} Client;

void reply(const Client *client, const char *format, ...);
void send_state(const Client *client, const Simulation *sim, int detailed);
void send_finish(const Client *client, const Simulation *sim, int interrupted);

#endif
