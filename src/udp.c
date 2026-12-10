#include "udp.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

volatile sig_atomic_t stopped = 0;
const char *const role_names[] = {
    "orders", "dispatcher", "drones", "stations", "weather", "observer", "map"
};

static void on_signal(int number) {
    (void)number;
    stopped = 1;
}

long long milliseconds(void) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (long long)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

int read_number(const char *text, int max) {
    char *end;
    errno = 0;
    long n = strtol(text, &end, 10);
    if (errno || !*text || *end || n < 0 || n > max) return -1;
    return (int)n;
}

int role_id(const char *name) {
    for (int i = ORDERS; i <= MAP_VIEW; ++i)
        if (i != WEATHER && !strcmp(role_names[i], name)) return i;
    return -1;
}

int open_udp(const char *ip, int port, int server) {
    struct sockaddr_in address = {0};
    address.sin_family = AF_INET;
    address.sin_port = htons((unsigned short)port);
    if (inet_pton(AF_INET, ip, &address.sin_addr) != 1) {
        fprintf(stderr, "Invalid IPv4 address: %s\n", ip);
        return -1;
    }
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) {
        perror("socket");
        return -1;
    }
    struct sockaddr *addr = (struct sockaddr *)&address;
    int result = server ? bind(fd, addr, sizeof(address))
                        : connect(fd, addr, sizeof(address));
    if (result < 0) {
        perror(server ? "bind" : "connect");
        close(fd);
        return -1;
    }
    if (server && fcntl(fd, F_SETFL, O_NONBLOCK) < 0) {
        perror("fcntl");
        close(fd);
        return -1;
    }
    struct sigaction action = {0};
    action.sa_handler = on_signal;
    sigemptyset(&action.sa_mask);
    sigaction(SIGINT, &action, NULL);
    sigaction(SIGTERM, &action, NULL);
    setvbuf(stdout, NULL, _IOLBF, 0);
    return fd;
}
