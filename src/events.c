#include "events.h"

#include <stdarg.h>
#include <stdio.h>

void event_print(const EventLog *log, Role role, const char *format, ...) {
    if (!log) return;
    char message[512];
    va_list args;
    va_start(args, format);
    vsnprintf(message, sizeof(message), format, args);
    va_end(args);
    if (log->send) log->send(log->context, role, message);
    else puts(message);
}
