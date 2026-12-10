#include "udp_view.h"

#include <stdarg.h>
#include <stdio.h>
#include <sys/socket.h>

void reply(const Client *client, const char *format, ...) {
    char text[PACKET_SIZE + 1];
    va_list args;
    va_start(args, format);
    int n = vsnprintf(text, sizeof(text), format, args);
    va_end(args);
    if (n <= 0 || n > PACKET_SIZE) return;
    sendto(client->fd, text, (size_t)n, 0,
           (const struct sockaddr *)&client->address, sizeof(client->address));
}

static void send_map(const Client *client, const Simulation *sim, Statistics stats) {
    const Map *map = sim->dispatcher.map;
    int width = map->colomn + 1;
    char field[MAP_SIZE + 1];
    if (map->row * width > MAP_SIZE) return;
    for (int i = 0; i < map->row; ++i) {
        for (int j = 0; j < map->colomn; ++j)
            field[i * width + j] = ".#CW"[map->field[i][j]];
        field[i * width + map->colomn] = '\n';
    }
    field[map->row * width] = 0;
    for (int i = 0; i < sim->order_count; ++i) {
        const Order *o = &sim->orders[i];
        if (o->created_at > sim->current_time || o->status == ORDER_FAILED ||
            o->status == ORDER_DELIVERED) continue;
        int pos = o->destination.x * width + o->destination.y;
        if (field[pos] == '.') field[pos] = 'o';
    }
    for (int i = 0; i < sim->dispatcher.plane_count; ++i) {
        Point p = sim->dispatcher.planes[i].position;
        int pos = p.x * width + p.y;
        field[pos] = field[pos] == 'D' || field[pos] == '*' ? '*' : 'D';
    }
    reply(client, "MAP tick=%d  weather=%s  delivered=%d/%d  failed=%d  distance=%lld\n\n"
          "%s\nW warehouse   C station   # obstacle   o order   D drone   * several drones",
          sim->current_time, weather_name(&sim->weather), stats.delivered,
          sim->order_count, stats.failed, sim->total_distance, field);
}

void send_state(const Client *client, const Simulation *sim, int detailed) {
    static const char *planes[] = {
        "IDLE", "DELIVERING", "RETURNING", "CHARGING", "WAITING"
    };
    static const char *orders[] = {
        "PENDING", "ASSIGNED", "IN_DELIVERY", "DELIVERED", "FAILED"
    };
    Role role = client->role;
    if (role == MAP_VIEW) {
        send_map(client, sim, simulation_statistics(sim));
        return;
    }
    if (role == OBSERVER) {
        Statistics stats = simulation_statistics(sim);
        reply(client, "STATE tick=%d total=%d delivered=%d failed=%d distance=%lld weather=%s",
              sim->current_time, sim->order_count, stats.delivered, stats.failed,
              sim->total_distance, weather_name(&sim->weather));
    }
    if (!detailed) return;
    if (role == OBSERVER || role == DRONES) {
        for (int i = 0; i < sim->dispatcher.plane_count; ++i) {
            const Plane *p = &sim->dispatcher.planes[i];
            reply(client, "DRONE id=%d position=(%d,%d) energy=%d/%d status=%s",
                  p->id, p->position.x, p->position.y, p->energy, p->max_energy,
                  planes[p->status]);
        }
    }
    if (role == OBSERVER || role == ORDERS || role == DISPATCHER) {
        for (int i = 0; i < sim->order_count; ++i) {
            const Order *o = &sim->orders[i];
            if (role == DISPATCHER && o->plane_id < 0) continue;
            reply(client, "ORDER id=%d destination=(%d,%d) status=%s plane=%d arrival=%d deadline=%d",
                  o->id, o->destination.x, o->destination.y, orders[o->status],
                  o->plane_id, o->created_at, o->deadline);
        }
    }
    if (role == OBSERVER || role == STATIONS) {
        for (int i = 0; i < sim->dispatcher.station_count; ++i) {
            const Station *s = &sim->dispatcher.stations[i];
            reply(client, "STATION id=%d position=(%d,%d) charging=%d/%d",
                  s->id, s->position.x, s->position.y, s->charging_count, s->capacity);
        }
    }
}

void send_finish(const Client *client, const Simulation *sim, int interrupted) {
    if (client->role == OBSERVER || client->role == MAP_VIEW) {
        Statistics stats = simulation_statistics(sim);
        reply(client, "FINISHED tick=%d delivered=%d failed=%d distance=%lld interrupted=%d",
              sim->current_time, stats.delivered, stats.failed, sim->total_distance, interrupted);
    } else {
        reply(client, "FINISHED tick=%d interrupted=%d", sim->current_time, interrupted);
    }
}
