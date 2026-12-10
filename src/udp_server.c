#include "scenario.h"
#include "udp_view.h"

#include <arpa/inet.h>
#include <errno.h>
#include <limits.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define MAX_CLIENTS 64

typedef struct {
    int fd;
    int quiet;
    Client clients[MAX_CLIENTS];
    Scenario scenario;
    Simulation sim;
} Server;

static void send_event(void *context, Role role, const char *message) {
    Server *server = context;
    if (!server->quiet && role == WEATHER) puts(message);
    for (int i = 0; i < MAX_CLIENTS; ++i) {
        Client *c = &server->clients[i];
        if (!c->last_seen) continue;
        if (c->role == OBSERVER || c->role == role ||
            (role == WEATHER && c->role == DRONES))
            reply(c, "EVENT %s %s", role_names[role], message);
    }
}

static void disconnect_client(Server *server, Client *c, const char *reason) {
    if (!server->quiet)
        printf("%s %s:%d %s\n", role_names[c->role], inet_ntoa(c->address.sin_addr),
               ntohs(c->address.sin_port), reason);
    c->last_seen = 0;
}

static Client *find_client(Server *server, struct sockaddr_in address) {
    for (int i = 0; i < MAX_CLIENTS; ++i) {
        Client *c = &server->clients[i];
        if (c->last_seen && c->address.sin_port == address.sin_port &&
            c->address.sin_addr.s_addr == address.sin_addr.s_addr) return c;
    }
    return NULL;
}

static void register_client(Server *server, Client *c, Client from, const char *name) {
    int role = role_id(name);
    if (role < 0) {
        reply(&from, "ERROR unknown role");
        return;
    }
    const Map *map = &server->scenario.map;
    if (role == MAP_VIEW && map->row * (map->colomn + 1) > MAP_SIZE) {
        reply(&from, "ERROR map too large, use observer without --map");
        return;
    }
    if (!c) {
        for (int i = 0; i < MAX_CLIENTS; ++i)
            if (!server->clients[i].last_seen) { c = &server->clients[i]; break; }
    }
    if (!c) {
        reply(&from, "ERROR server full");
        return;
    }
    *c = from;
    c->role = (Role)role;
    c->last_seen = milliseconds();
    if (!server->quiet)
        printf("%s %s:%d connected at tick %d\n", name, inet_ntoa(c->address.sin_addr),
               ntohs(c->address.sin_port), server->sim.current_time);
    reply(c, "WELCOME %s tick=%d", name, server->sim.current_time);
    send_state(c, &server->sim, 1);
}

static void new_order(Server *server, Client *c, char *args) {
    int v[5];
    char *arg = strtok(args, " ");
    for (int i = 0; i < 5; ++i) {
        if (!arg || (v[i] = read_number(arg, INT_MAX)) < 0) {
            reply(c, "ERROR invalid order");
            return;
        }
        arg = strtok(NULL, " ");
    }
    if (arg) { reply(c, "ERROR invalid order"); return; }
    Simulation *sim = &server->sim;
    for (int i = 0; i < sim->order_count; ++i) {
        Order *o = &sim->orders[i];
        if (o->id != v[0]) continue;
        if (o->destination.x == v[1] && o->destination.y == v[2] &&
            o->weight == v[3] && o->deadline == v[4])
            reply(c, "ACCEPTED id=%d", o->id);
        else reply(c, "ERROR order ID already used");
        return;
    }
    Order order = create_order(v[0], make_point(v[1], v[2]), v[3], sim->current_time, v[4]);
    if (!scenario_add_order(&server->scenario, order)) {
        reply(c, "ERROR invalid position, deadline or order limit");
        return;
    }
    sim->orders = server->scenario.orders;
    sim->order_count = server->scenario.order_count;
    reply(c, "ACCEPTED id=%d", order.id);
}

static int receive_one(Server *server, int wait_ms, int finishing) {
    struct pollfd sock = {.fd = server->fd, .events = POLLIN};
    int ready = poll(&sock, 1, wait_ms);
    if (ready == 0 || (ready < 0 && errno == EINTR)) return 1;
    if (ready < 0) { perror("poll"); return 0; }
    Client from = {.fd = server->fd};
    socklen_t len = sizeof(from.address);
    char text[128];
    ssize_t n = recvfrom(server->fd, text, sizeof(text), 0,
                         (struct sockaddr *)&from.address, &len);
    if (n < 0) {
        if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) return 1;
        perror("recvfrom");
        return 0;
    }
    if (!n || n >= (ssize_t)sizeof(text) || memchr(text, 0, (size_t)n)) return 1;
    while (n && (text[n-1] == '\n' || text[n-1] == '\r')) --n;
    text[n] = 0;
    Client *c = find_client(server, from.address);
    if (finishing) {
        if (c && (!strcmp(text, "ACK") || !strcmp(text, "BYE")))
            disconnect_client(server, c, "finished");
    } else if (!strncmp(text, "ROLE ", 5)) {
        register_client(server, c, from, text + 5);
    } else if (!strcmp(text, "BYE")) {
        if (c) disconnect_client(server, c, "disconnected");
    } else if (!c) {
        reply(&from, "REJOIN");
    } else if (!strcmp(text, "PING")) {
        c->last_seen = milliseconds();
        reply(c, "PONG");
    } else if (c->role == ORDERS && !strncmp(text, "ADD ", 4)) {
        c->last_seen = milliseconds();
        new_order(server, c, text + 4);
    } else {
        reply(c, "ERROR invalid command");
    }
    return 1;
}

static void finish_clients(Server *server, int interrupted) {
    for (int i = 0; i < MAX_CLIENTS; ++i) {
        Client *c = &server->clients[i];
        if (c->last_seen) send_state(c, &server->sim, 1);
    }
    for (int attempt = 0; attempt < 5; ++attempt) {
        long long end = milliseconds() + 120;
        for (int i = 0; i < MAX_CLIENTS; ++i) {
            Client *c = &server->clients[i];
            if (c->last_seen) send_finish(c, &server->sim, interrupted);
        }
        for (;;) {
            int active = 0;
            for (int i = 0; i < MAX_CLIENTS; ++i)
                if (server->clients[i].last_seen) ++active;
            if (!active) return;
            int left = (int)(end - milliseconds());
            if (left <= 0) break;
            if (!receive_one(server, left, 1)) return;
        }
    }
}

static int run_server(Server *server, int startup, int delay) {
    Simulation *sim = &server->sim;
    long long next_tick = milliseconds() + startup;
    while (!stopped) {
        long long now = milliseconds();
        for (int i = 0; i < MAX_CLIENTS; ++i) {
            Client *c = &server->clients[i];
            if (c->last_seen && now - c->last_seen >= TIMEOUT_MS)
                disconnect_client(server, c, "timeout");
        }
        if (now < next_tick) {
            int wait = (int)(next_tick - now);
            if (!receive_one(server, wait > 100 ? 100 : wait, 0)) return 0;
            continue;
        }
        if (simulation_done(sim)) break;
        if (!simulation_tick(sim)) return 0;
        if (simulation_done(sim)) break;
        for (int i = 0; i < MAX_CLIENTS; ++i) {
            Client *c = &server->clients[i];
            if (c->last_seen && (c->role == OBSERVER || c->role == MAP_VIEW))
                send_state(c, sim, 0);
        }
        next_tick = milliseconds() + delay;
    }
    if (!stopped) simulation_finish_time_limit(sim);
    return 1;
}

static void usage(const char *program) {
    fprintf(stderr, "Usage: %s --bind IPv4 --port PORT [--scenario FILE] [--delay MS] "
            "[--startup-ms MS] [--max-time T] [--weather-interval T] [--quiet]\n",
            program);
}

int main(int argc, char **argv) {
    Server server = {0};
    const char *ip = NULL, *file = "scenarios/demo.txt";
    int port = 0, delay = 200, startup = 1500;
    int max_time = -1, weather = -1;
    for (int i = 1; i < argc; ++i) {
        const char *option = argv[i];
        if (!strcmp(option, "--help")) { usage(argv[0]); return 0; }
        if (!strcmp(option, "--quiet")) { server.quiet = 1; continue; }
        if (++i == argc) { usage(argv[0]); return 1; }
        const char *arg = argv[i];
        if (!strcmp(option, "--bind")) ip = arg;
        else if (!strcmp(option, "--scenario")) file = arg;
        else if (!strcmp(option, "--port") && (port = read_number(arg, 65535)) > 0) {}
        else if (!strcmp(option, "--delay") && (delay = read_number(arg, 60000)) > 0) {}
        else if (!strcmp(option, "--startup-ms") && (startup = read_number(arg, 60000)) >= 0) {}
        else if (!strcmp(option, "--max-time") && (max_time = read_number(arg, INT_MAX)) >= 0) {}
        else if (!strcmp(option, "--weather-interval") && (weather = read_number(arg, INT_MAX)) >= 0) {}
        else { usage(argv[0]); return 1; }
    }
    if (!ip || !port) { usage(argv[0]); return 1; }
    char error[256];
    Scenario *s = &server.scenario;
    if (!scenario_load(s, file, error, sizeof(error))) {
        fprintf(stderr, "Scenario error: %s\n", error);
        return 1;
    }
    server.fd = open_udp(ip, port, 1);
    if (server.fd < 0) { scenario_destroy(s); return 1; }
    Dispatcher dispatcher = create_dispatcher(&s->map, s->warehouse, s->planes,
                                              s->plane_count, s->stations, s->station_count);
    server.sim = create_simulation(dispatcher, s->orders, s->order_count,
                                   max_time < 0 ? s->max_time : max_time);
    server.sim.weather = create_weather(weather < 0 ? s->weather_interval : weather);
    server.sim.threaded = 0;
    server.sim.log = (EventLog){send_event, &server};
    int ok = server.sim.deliveries != NULL;
    if (ok) {
        printf("UDP server listening on %s:%d, scenario=%s\n", ip, port, file);
        ok = run_server(&server, startup, delay);
        finish_clients(&server, stopped || !ok);
        simulation_print_statistics(&server.sim);
    } else fprintf(stderr, "Not enough memory for routes\n");
    close(server.fd);
    destroy_simulation(&server.sim);
    scenario_destroy(s);
    return !ok;
}
