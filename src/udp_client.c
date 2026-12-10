#include "udp.h"

#include <errno.h>
#include <limits.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static void usage(const char *program) {
#ifdef OBSERVER_APP
    fprintf(stderr, "Usage: %s --host IPv4 --port PORT [--map]\n", program);
#else
    fprintf(stderr, "Usage: %s --host IPv4 --port PORT "
            "--role orders|dispatcher|drones|stations [--add ID ROW COL WEIGHT DEADLINE]\n",
            program);
#endif
}

static void send_request(int fd, const char *message) {
    if (send(fd, message, strlen(message), 0) < 0 &&
        errno != EINTR && errno != ECONNREFUSED)
        perror("send");
}

static int listen_server(int fd, int role, const char *order) {
    char hello[64], message[PACKET_SIZE + 1];
    snprintf(hello, sizeof(hello), "ROLE %s", role_names[role]);
    long long last_reply = milliseconds(), next_send = 0;
    int registered = 0;
    struct pollfd sock = {.fd = fd, .events = POLLIN};
    while (!stopped) {
        long long now = milliseconds();
        if (now - last_reply >= TIMEOUT_MS + HEARTBEAT_MS) {
            fprintf(stderr, "Server timeout\n");
            return 1;
        }
        if (now >= next_send) {
            send_request(fd, !registered ? hello : order ? order : "PING");
            next_send = now + (registered && !order ? HEARTBEAT_MS : 200);
        }
        int ready = poll(&sock, 1, (int)(next_send - now));
        if (ready == 0 || (ready < 0 && errno == EINTR)) continue;
        if (ready < 0) {
            perror("poll");
            return 1;
        }
        ssize_t n = recv(fd, message, sizeof(message), 0);
        if (n < 0) {
            if (errno == EINTR || errno == ECONNREFUSED) continue;
            perror("recv");
            return 1;
        }
        if (!n || n > PACKET_SIZE || memchr(message, 0, (size_t)n)) continue;
        message[n] = 0;
        last_reply = milliseconds();
        if (!strcmp(message, "PONG")) continue;
        if (!strcmp(message, "REJOIN")) {
            registered = 0;
            next_send = 0;
            continue;
        }
        if (!strncmp(message, "ERROR ", 6)) {
            fprintf(stderr, "%s\n", message);
            send_request(fd, "BYE");
            return 1;
        }
        if (!strncmp(message, "WELCOME ", 8)) {
            registered = 1;
            if (order) next_send = 0;
        }
        if (!strncmp(message, "ACCEPTED ", 9)) order = NULL;
        if (!strncmp(message, "FINISHED ", 9)) {
            send_request(fd, "ACK");
            puts(message);
            if (order) fprintf(stderr, "Order was not confirmed\n");
            return order != NULL;
        }
        if (!strncmp(message, "MAP ", 4) && isatty(STDOUT_FILENO))
            printf("\033[2J\033[H");
        puts(message);
    }
    send_request(fd, "BYE");
    return 0;
}

int main(int argc, char **argv) {
    const char *host = NULL;
    int port = 0;
    char order[128] = {0};
#ifdef OBSERVER_APP
    int role = OBSERVER;
#else
    int role = -1;
#endif
    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--help")) { usage(argv[0]); return 0; }
        if (!strcmp(argv[i], "--host") && i + 1 < argc) host = argv[++i];
        else if (!strcmp(argv[i], "--port") && i + 1 < argc)
            port = read_number(argv[++i], 65535);
#ifdef OBSERVER_APP
        else if (!strcmp(argv[i], "--map")) role = MAP_VIEW;
#else
        else if (!strcmp(argv[i], "--role") && i + 1 < argc) {
            role = role_id(argv[++i]);
            if (role < 0 || role > STATIONS) { usage(argv[0]); return 1; }
        } else if (!strcmp(argv[i], "--add") && i + 5 < argc && !*order) {
            int v[5];
            for (int j = 0; j < 5; ++j) {
                v[j] = read_number(argv[++i], INT_MAX);
                if (v[j] < 0) { usage(argv[0]); return 1; }
            }
            snprintf(order, sizeof(order), "ADD %d %d %d %d %d",
                     v[0], v[1], v[2], v[3], v[4]);
        }
#endif
        else { usage(argv[0]); return 1; }
    }
    if (!host || port < 1 || role < 0 || (*order && role != ORDERS)) {
        usage(argv[0]);
        return 1;
    }
    int fd = open_udp(host, port, 0);
    if (fd < 0) return 1;
    int result = listen_server(fd, role, *order ? order : NULL);
    close(fd);
    return result;
}
