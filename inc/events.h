#ifndef EVENTS_H
#define EVENTS_H

typedef enum {
    ORDERS, DISPATCHER, DRONES, STATIONS, WEATHER, OBSERVER, MAP_VIEW
} Role;

typedef struct {
    void (*send)(void *context, Role role, const char *message);
    void *context;
} EventLog;

void event_print(const EventLog *log, Role role, const char *format, ...);

#endif
